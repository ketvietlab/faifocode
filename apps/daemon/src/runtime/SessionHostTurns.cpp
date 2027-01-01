#include "runtime/SessionHost.h"

#include "browser/BrowserTabHost.h"

#include "agents/ReviewerPolicy.h"
#include "agents/WorkReport.h"
#include "providers/ClaudeAdapter.h"
#include "providers/CodexAdapter.h"
#include "providers/CursorAdapter.h"
#include "runtime/ApprovalBroker.h"
#include "runtime/CompactWindowPolicy.h"
#include "runtime/ManagedTaskBridge.h"
#include "teams/LeaderHandover.h"
#include "teams/TeamCoordinator.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace faifocode::daemon {
namespace {

// ADR 0067: a review of another conversation's turn is read-only whatever the reviewer's mode.
bool reviewGuard(const QJsonObject& options) {
    return options.value(QStringLiteral("review_guard")).toBool();
}

// faifocode#295: a Codex, Cursor or Antigravity reviewer reviews with its own Full access, never
// with less; the broker checks the reviewed branch after the turn instead of guarding each tool
// call.
bool fullAccessReview(const QJsonObject& options) {
    return reviewGuard(options) &&
           reviewer::supported(options.value(QStringLiteral("provider")).toString(),
                               options.value(QStringLiteral("execution_policy")).toString()) &&
           reviewer::checksBranch(options.value(QStringLiteral("provider")).toString());
}

QString sandboxName(const QJsonObject& options) {
    if (reviewGuard(options) && !fullAccessReview(options))
        return QStringLiteral("read-only");
    if (options.value(QStringLiteral("execution_policy")).toString() == QStringLiteral("full"))
        return QStringLiteral("danger-full-access");
    if (options.value("execution_policy").toString() == "read-only")
        return QStringLiteral("read-only");
    const QString permission = options.value(QStringLiteral("permission")).toString();
    return permission == QStringLiteral("read-only") ||
                   permission == QStringLiteral("danger-full-access")
               ? permission
               : QStringLiteral("workspace-write");
}

QString approvalPolicy(const QJsonObject& options) {
    // Defence in depth: reviews reach only Claude, or Codex, Cursor or Antigravity with Full
    // access.
    if (reviewGuard(options) || options.value(QStringLiteral("planning_guard")).toBool())
        return QStringLiteral("never");
    return options.value(QStringLiteral("execution_policy")).toString() == QStringLiteral("full")
               ? QStringLiteral("never")
               : QStringLiteral("on-request");
}

QString sandboxType(const QJsonObject& options) {
    const QString permission = sandboxName(options);
    return permission == QStringLiteral("read-only")            ? QStringLiteral("readOnly")
           : permission == QStringLiteral("danger-full-access") ? QStringLiteral("dangerFullAccess")
                                                                : QStringLiteral("workspaceWrite");
}

} // namespace

// ADR 0140: the folders of the team task a turn works on, when it may write to its worktree and
// to nothing else. A read-only turn gets none, and one with full access needs none.
QStringList SessionHost::turnPlaces(const Session& session, const QJsonObject& options) const {
    if (!teams_ || sandboxType(options) != QStringLiteral("workspaceWrite"))
        return {};
    return teams_->writablePlaces(session.stored.id, session.submittedExecutionDirectory);
}

// Every text item of the turn, in order; attachments arrive as further items.
QString SessionHost::promptText(const QJsonArray& input) {
    QStringList parts;
    for (const QJsonValue& value : input) {
        const QJsonObject item = value.toObject();
        if (item.value(QStringLiteral("type")).toString() == QStringLiteral("text")) {
            const QString text = item.value(QStringLiteral("text")).toString();
            if (!text.isEmpty())
                parts.append(text);
        }
    }
    return parts.join(QStringLiteral("\n\n"));
}

QJsonArray SessionHost::imagePaths(const QJsonArray& input) {
    QJsonArray paths;
    for (const QJsonValue& value : input) {
        const QJsonObject item = value.toObject();
        if (item.value(QStringLiteral("type")).toString() == QStringLiteral("localImage"))
            paths.append(item.value(QStringLiteral("path")).toString());
    }
    return paths;
}

// ADR 0027: Codex receives the agent tools as per-thread config beside the compact window, with
// its routing in developerInstructions (the browser policy is appended after it).
void SessionHost::addCodexAgentTools(Session& session, QJsonObject& params, QJsonObject config) {
    const QString teamRole =
        teamMembership(session.stored.id).value(QStringLiteral("role")).toString();
    if (!teamRole.isEmpty())
        params.insert(QStringLiteral("teamRole"), teamRole);
    addBrowserTabChannel(params, session.stored.id, session.stored.generation);
    if (const auto launch = agentLaunch(session.stored.id, session.stored.generation)) {
        if (!launch->transportEpoch.isEmpty()) {
            params.insert("managedSessionId", session.stored.id);
            params.insert("managedTransportEpoch", launch->transportEpoch);
        }
        const QJsonObject agentConfig = agent_tools::codexConfig(*launch);
        for (auto entry = agentConfig.constBegin(); entry != agentConfig.constEnd(); ++entry)
            config.insert(entry.key(), entry.value());
        if (const QString instructions = agentInstructions(session); !instructions.isEmpty())
            params.insert(QStringLiteral("developerInstructions"), instructions);
    }
    if (!config.isEmpty())
        params.insert(QStringLiteral("config"), config);
}

ProviderAdapter::DispatchGuard SessionHost::turnDispatchGuard(const Session& session,
                                                              const QString& directory,
                                                              const RetryScope& retry) {
    if (session.compactionSource == QStringLiteral("manual"))
        return manualCompactionGuard(session);
    return retry ? retry->check : decisionDispatchGuard(session, directory);
}

void SessionHost::prepareTurn(const QString& sessionId, const qint64 generation,
                              const QJsonArray& originalInput, const QJsonObject& options,
                              const RetryScope& retry) {
    auto it = sessions_.find(sessionId);
    if (it == sessions_.end() || it->stored.generation != generation) {
        return;
    }
    // The turn is accepted, so its checkout stays as it is; one that Git is moving is over first.
    if (waitForCheckoutMove(executionDirectory(*it), [this, sessionId, generation, originalInput,
                                                      options, retry,
                                                      turn = it->stored.currentTurnSequence] {
            const auto current = sessions_.constFind(sessionId);
            // Stopped, or its provider ended, meanwhile.
            if (current != sessions_.cend() && current->startingTurn &&
                current->stored.currentTurnSequence == turn)
                prepareTurn(sessionId, generation, originalInput, options, retry);
        }))
        return;
    if (!checkRetryScopeAfterSetup(*it, retry))
        return;
    if (it->decisionLaunchPending && executionDirectory(*it) != it->stored.worktreePath) {
        failTurnStart(*it,
                      QStringLiteral("The decision's original checkout is no longer available."));
        return;
    }
    if (const auto history = checkRepositoryHistory(*it, options); !history.isEmpty()) {
        failTurnStart(*it, history);
        return;
    }
    const qint64 decisionTurn = it->decisionLaunchPending ? it->stored.currentTurnSequence : 0;
    // Before the provider has the turn. One stopped while it started stays stopped.
    if (!it->stopRequested)
        browserTabs_->turnStarting(sessionId);
    noteProviderRuntime(sessionId, generation);
    prepareManagedTaskOrigin(*it, options);
    const qint64 compactWindow = options.value(QStringLiteral("compactWindow")).toInteger();
    QJsonArray input = originalInput;
    // Read at dispatch so that queued, reset, switched-provider and recovered turns all
    // use the same source. A cleared revision supersedes rules in retained conversation history.
    if (const auto* team = teams_ ? teams_->teamOf(sessionId) : nullptr;
        team && team->sharedRulesRevision > 0 && it->compactionSource.isEmpty()) {
        const auto current =
            QJsonDocument(QJsonObject{{QStringLiteral("version"), team->sharedRulesRevision},
                                      {QStringLiteral("rules"), team->sharedRules}});
        input.append(QJsonObject{
            {"type", "text"},
            {"text", QStringLiteral("FaifoCode shared Team rules for this turn. This version "
                                    "supersedes all earlier Team rules; an empty value clears "
                                    "them. Follow them within existing permissions, approved "
                                    "criteria and review requirements.\n") +
                         QString::fromUtf8(current.toJson(QJsonDocument::Compact))}});
    }
    if (it->stored.threadId.isEmpty() && !agentSocket_.isEmpty() && !agentExecutable_.isEmpty()) {
        const QString number = journal_->conversationNumber(sessionId, generation);
        if (!number.isEmpty())
            input.append(QJsonObject{
                {"type", "text"},
                {"text", agent_messaging::conversationContext(number, teamContextFor(sessionId))}});
    }
    if (it->stored.adapter == QStringLiteral("claude")) {
        beginClaudeTurn(sessionId, generation, input, options, retry);
        return;
    }
    if (it->stored.adapter == QStringLiteral("cursor") ||
        it->stored.adapter == QStringLiteral("copilot") ||
        it->stored.adapter == QStringLiteral("antigravity") ||
        it->stored.adapter == QStringLiteral("grok")) {
        beginAcpTurn(sessionId, generation, input, options, retry);
        return;
    }
    if (it->stored.threadId.isEmpty()) {
        QJsonObject params{{QStringLiteral("cwd"), it->submittedExecutionDirectory},
                           {QStringLiteral("sandbox"), sandboxName(options)},
                           {QStringLiteral("approvalPolicy"), approvalPolicy(options)},
                           {QStringLiteral("approvalsReviewer"), QStringLiteral("user")},
                           {QStringLiteral("ephemeral"), false}};
        const QString model = options.value(QStringLiteral("model")).toString();
        if (!model.isEmpty()) {
            params.insert(QStringLiteral("model"), model);
        }
        addCodexAgentTools(*it, params, context_harness::codexCompactConfig(compactWindow));
        adapter_->call(
            QStringLiteral("thread/start"), params,
            whileAlive([this, sessionId, generation, input, options, compactWindow, decisionTurn,
                        retry, epoch = params.value("managedTransportEpoch").toString()](
                           const QJsonObject& result, const QString& providerError) {
                auto current = sessions_.find(sessionId);
                if (current == sessions_.end() || current->stored.generation != generation) {
                    return;
                }
                if (decisionTurn && (!current->decisionLaunchPending ||
                                     current->stored.currentTurnSequence != decisionTurn))
                    return;
                if (!isManagedTaskEpoch(*current, epoch))
                    return;
                if (!checkRetryScopeAfterSetup(*current, retry))
                    return;
                if (!providerError.isEmpty()) {
                    failTurnStart(*current, providerError);
                    return;
                }
                if (!acknowledgeManagedTaskOrigin(*current, epoch, result))
                    return;
                current->stored.threadId = result.value(QStringLiteral("thread"))
                                               .toObject()
                                               .value(QStringLiteral("id"))
                                               .toString();
                if (current->stored.threadId.isEmpty()) {
                    failTurnStart(*current, QStringLiteral("Codex returned no thread id."));
                    return;
                }
                current->attachedToProvider = true;
                current->providerCompactWindow = compactWindow;
                sessionsByThread_.insert(current->stored.threadId, sessionId);
                journal_->upsertSession(current->stored);
                syncProviderTitle(*current);
                beginTurn(sessionId, generation, input, options, retry);
            }),
            retry ? retry->check : ProviderAdapter::DispatchGuard{});
        return;
    }
    if (it->attachedToProvider && it->providerCompactWindow == compactWindow &&
        it->mutationOrigin.bootstrap().transportEpoch.isEmpty()) {
        beginTurn(sessionId, generation, input, options, retry);
        return;
    }
    QJsonObject params{{QStringLiteral("threadId"), it->stored.threadId},
                       {QStringLiteral("cwd"), it->submittedExecutionDirectory},
                       {QStringLiteral("sandbox"), sandboxName(options)},
                       {QStringLiteral("approvalPolicy"), approvalPolicy(options)},
                       {QStringLiteral("approvalsReviewer"), QStringLiteral("user")},
                       {QStringLiteral("excludeTurns"), true}};
    addCodexAgentTools(*it, params, context_harness::codexCompactConfig(compactWindow));
    adapter_->call(
        QStringLiteral("thread/resume"), params,
        whileAlive([this, sessionId, generation, input, options, compactWindow, decisionTurn, retry,
                    epoch = params.value("managedTransportEpoch").toString()](
                       const QJsonObject& result, const QString& providerError) {
            auto current = sessions_.find(sessionId);
            if (current == sessions_.end() || current->stored.generation != generation) {
                return;
            }
            if (decisionTurn && (!current->decisionLaunchPending ||
                                 current->stored.currentTurnSequence != decisionTurn))
                return;
            if (!isManagedTaskEpoch(*current, epoch))
                return;
            if (!checkRetryScopeAfterSetup(*current, retry))
                return;
            if (!providerError.isEmpty()) {
                failTurnStart(*current, providerError);
                return;
            }
            if (!acknowledgeManagedTaskOrigin(*current, epoch, result))
                return;
            current->attachedToProvider = true;
            current->providerCompactWindow = compactWindow;
            syncProviderTitle(*current);
            beginTurn(sessionId, generation, input, options, retry);
        }),
        [this, self = QPointer<SessionHost>(this), sessionId, generation, params, retry] {
            if (!self)
                return QStringLiteral("The session host has closed.");
            if (retry) {
                if (const auto error = retry->check(); !error.isEmpty())
                    return error;
            }
            const auto current = sessions_.constFind(sessionId);
            if (current == sessions_.cend() || current->stored.generation != generation ||
                current->stored.threadId != params.value("threadId").toString())
                return QStringLiteral("The session's execution context changed.");
            return checkRepositoryHistory(*current, params);
        });
}

void SessionHost::beginClaudeTurn(const QString& sessionId, const qint64 generation,
                                  const QJsonArray& input, const QJsonObject& options,
                                  const RetryScope& retry) {
    auto it = sessions_.find(sessionId);
    ProviderAdapter* const claude = provider(QStringLiteral("claude"));
    if (it == sessions_.end() || it->stored.generation != generation || claude == nullptr) {
        return;
    }
    const QString prompt = promptText(input);
    if (prompt.isEmpty()) {
        failTurnStart(*it, QStringLiteral("Claude turn has no prompt."));
        return;
    }
    QJsonObject params{{QStringLiteral("sessionId"), sessionId},
                       {QStringLiteral("cwd"), it->submittedExecutionDirectory},
                       {QStringLiteral("prompt"), prompt},
                       // Full access chosen for the conversation (from the desktop or a phone)
                       // reaches the agent as its prompt-free mode, not only Codex's sandbox.
                       {QStringLiteral("permission"), sandboxName(options)},
                       {QStringLiteral("images"), imagePaths(input)}};
    if (retry)
        params.insert("desktopRetry", true);
    if (reviewGuard(options) || options.value(QStringLiteral("planning_guard")).toBool()) {
        params.insert(QStringLiteral("reviewGuard"), true);
        // ADR 0114 §2: a team's review round verifies; anything else stays read-only.
        const QString scratch = reviewScratchDirectory(sessionId);
        if (reviewGuard(options) &&
            options.value(QStringLiteral("review_profile")).toString() ==
                QStringLiteral("verify") &&
            QDir().mkpath(scratch)) {
            params.insert(QStringLiteral("reviewProfile"), QStringLiteral("verify"));
            params.insert(QStringLiteral("scratchDirectory"),
                          QFileInfo(scratch).canonicalFilePath());
        } else {
            params.insert(QStringLiteral("reviewProfile"), QStringLiteral("read"));
        }
    }
    params.insert(QStringLiteral("freshContext"), it->stored.threadId.isEmpty());
    // ADR 0139: the prompt is Claude Code's /compact; its result has no answer to wait for.
    if (options.contains(QStringLiteral("compaction")))
        params.insert(QStringLiteral("compact"), true);
    // The handoff transcript lives outside the worktree; Claude may read it without asking.
    QStringList directories;
    if (const QString handoff = handoffDirectory(sessionId); QFileInfo(handoff).isDir())
        directories.append(handoff);
    // Where it may edit the worktree without asking, it may edit the task's own folders too.
    if (!params.contains(QStringLiteral("reviewGuard")))
        directories += turnPlaces(*it, options);
    if (!directories.isEmpty())
        params.insert(QStringLiteral("readableDirectories"),
                      QJsonArray::fromStringList(directories));
    for (const QString& key : {QStringLiteral("model"), QStringLiteral("effort")}) {
        const QString value = options.value(key).toString();
        if (!value.isEmpty())
            params.insert(key, value);
    }
    if (const auto window = options.value(QStringLiteral("compactWindow")).toInteger(); window > 0)
        params.insert(QStringLiteral("compactWindow"), window);
    if (!it->stored.threadId.isEmpty())
        params.insert(QStringLiteral("resume"), it->stored.threadId);
    const QString teamRole = teamMembership(sessionId).value(QStringLiteral("role")).toString();
    addBrowserTabChannel(params, sessionId, generation);
    if (const auto launch = agentLaunch(sessionId, generation)) {
        params.insert(QStringLiteral("agentMcpServer"),
                      agent_tools::claudeServer(*launch, !teamRole.isEmpty()));
        params.insert(QStringLiteral("managedTransportEpoch"), launch->transportEpoch);
        params.insert(QStringLiteral("agentInstructions"), agentInstructions(*it));
    }
    if (!teamRole.isEmpty())
        params.insert(QStringLiteral("teamRole"), teamRole);
    claude->call(QStringLiteral("turn/start"), params,
                 whileAlive([this, sessionId, generation,
                             epoch = params.value("managedTransportEpoch").toString(),
                             turn = it->stored.currentTurnSequence](const QJsonObject& result,
                                                                    const QString& providerError) {
                     auto current = sessions_.find(sessionId);
                     if (current == sessions_.end() || current->stored.generation != generation ||
                         current->stored.currentTurnSequence != turn ||
                         current->stored.state == QStringLiteral("interrupted")) {
                         return;
                     }
                     if (!isManagedTaskEpoch(*current, epoch))
                         return;
                     current->startingTurn = false;
                     if (!providerError.isEmpty()) {
                         failTurnStart(*current, providerError);
                         return;
                     }
                     if (!acknowledgeManagedTaskOrigin(*current, epoch, result))
                         return;
                     // The provider has the turn, and with it the handoff note.
                     noteTurnContextAccepted(*current);
                     const QString threadId = result.value(QStringLiteral("thread"))
                                                  .toObject()
                                                  .value(QStringLiteral("id"))
                                                  .toString();
                     if (!threadId.isEmpty()) {
                         if (!current->stored.threadId.isEmpty())
                             sessionsByThread_.remove(current->stored.threadId);
                         current->stored.threadId = threadId;
                         sessionsByThread_.insert(threadId, sessionId);
                     }
                     current->attachedToProvider = true;
                     if (current->stored.state != QStringLiteral("starting"))
                         return;
                     current->stored.turnId = result.value(QStringLiteral("turn"))
                                                  .toObject()
                                                  .value(QStringLiteral("id"))
                                                  .toString();
                     current->stored.state = QStringLiteral("running");
                     journal_->upsertSession(current->stored);
                 }),
                 turnDispatchGuard(*it, params.value("cwd").toString(), retry));
}

void SessionHost::beginAcpTurn(const QString& sessionId, const qint64 generation,
                               const QJsonArray& input, const QJsonObject& options,
                               const RetryScope& retry) {
    auto it = sessions_.find(sessionId);
    ProviderAdapter* const target = it == sessions_.end() ? nullptr : provider(it->stored.adapter);
    if (it == sessions_.end() || it->stored.generation != generation || target == nullptr)
        return;
    const QString prompt = promptText(input);
    if (prompt.isEmpty()) {
        failTurnStart(*it, QStringLiteral("%1 turn has no prompt.")
                               .arg(it->stored.adapter == QStringLiteral("copilot")
                                        ? QStringLiteral("GitHub Copilot")
                                    : it->stored.adapter == QStringLiteral("antigravity")
                                        ? QStringLiteral("Google Antigravity")
                                    : it->stored.adapter == QStringLiteral("grok")
                                        ? QStringLiteral("Grok Build")
                                        : QStringLiteral("Cursor")));
        return;
    }
    QJsonObject params{{QStringLiteral("sessionId"), sessionId},
                       {QStringLiteral("cwd"), it->submittedExecutionDirectory},
                       {QStringLiteral("prompt"), prompt},
                       // Full access chosen for the conversation (from the desktop or a phone)
                       // reaches the agent as its prompt-free mode, not only Codex's sandbox.
                       {QStringLiteral("permission"), sandboxName(options)},
                       {QStringLiteral("images"), imagePaths(input)}};
    if (retry)
        params.insert("desktopRetry", true);
    for (const QString& key : {QStringLiteral("model"), QStringLiteral("effort")}) {
        const QString value = options.value(key).toString();
        if (!value.isEmpty())
            params.insert(key, value);
    }
    if (!it->stored.threadId.isEmpty())
        params.insert(QStringLiteral("resume"), it->stored.threadId);
    if (options.contains(QStringLiteral("compaction")))
        params.insert(QStringLiteral("compact"), true);
    addBrowserTabChannel(params, sessionId, generation);
    if (const auto launch = agentLaunch(sessionId, generation)) {
        params.insert(QStringLiteral("agentMcpServer"), agent_tools::acpServer(*launch));
        params.insert(QStringLiteral("managedTransportEpoch"), launch->transportEpoch);
        params.insert(QStringLiteral("agentInstructions"), agentInstructions(*it));
    }
    const QString teamRole = teamMembership(sessionId).value(QStringLiteral("role")).toString();
    if (!teamRole.isEmpty())
        params.insert(QStringLiteral("teamRole"), teamRole);
    target->call(QStringLiteral("turn/start"), params,
                 whileAlive([this, sessionId, generation,
                             epoch = params.value("managedTransportEpoch").toString(),
                             turn = it->stored.currentTurnSequence](const QJsonObject& result,
                                                                    const QString& providerError) {
                     auto current = sessions_.find(sessionId);
                     if (current == sessions_.end() || current->stored.generation != generation ||
                         current->stored.currentTurnSequence != turn ||
                         current->stored.state == QStringLiteral("interrupted"))
                         return;
                     if (!isManagedTaskEpoch(*current, epoch))
                         return; // A late callback cannot acknowledge or fail a replacement turn.
                     current->startingTurn = false;
                     if (!providerError.isEmpty()) {
                         failTurnStart(*current, providerError);
                         return;
                     }
                     if (!acknowledgeManagedTaskOrigin(*current, epoch, result))
                         return;
                     // The provider has the turn, and with it the handoff note.
                     noteTurnContextAccepted(*current);
                     const QString threadId = result.value(QStringLiteral("thread"))
                                                  .toObject()
                                                  .value(QStringLiteral("id"))
                                                  .toString();
                     if (!threadId.isEmpty()) {
                         if (!current->stored.threadId.isEmpty())
                             sessionsByThread_.remove(current->stored.threadId);
                         current->stored.threadId = threadId;
                         sessionsByThread_.insert(threadId, sessionId);
                     }
                     current->attachedToProvider = true;
                     if (current->stored.state != QStringLiteral("starting"))
                         return;
                     current->stored.turnId = result.value(QStringLiteral("turn"))
                                                  .toObject()
                                                  .value(QStringLiteral("id"))
                                                  .toString();
                     current->stored.state = QStringLiteral("running");
                     journal_->upsertSession(current->stored);
                 }),
                 turnDispatchGuard(*it, params.value("cwd").toString(), retry));
}

void SessionHost::beginTurn(const QString& sessionId, const qint64 generation,
                            const QJsonArray& input, const QJsonObject& options,
                            const RetryScope& retry) {
    auto it = sessions_.find(sessionId);
    if (it == sessions_.end() || it->stored.generation != generation) {
        return;
    }
    // ADR 0139: Codex compacts the loaded thread as a turn of its own, which its turn/started
    // and turn/completed notifications report like any other.
    if (options.contains(QStringLiteral("compaction"))) {
        adapter_->call(
            QStringLiteral("thread/compact/start"),
            {{QStringLiteral("threadId"), it->stored.threadId}},
            whileAlive([this, sessionId, generation, turn = it->stored.currentTurnSequence](
                           const QJsonObject&, const QString& failure) {
                auto current = sessions_.find(sessionId);
                if (current == sessions_.end() || current->stored.generation != generation ||
                    current->stored.currentTurnSequence != turn ||
                    current->compactionSource.isEmpty())
                    return;
                if (!failure.isEmpty())
                    failTurnStart(*current, failure);
            }),
            [this, self = QPointer<SessionHost>(this), sessionId, generation,
             thread = it->stored.threadId,
             guard = turnDispatchGuard(*it, it->submittedExecutionDirectory, retry)] {
                if (!self)
                    return QStringLiteral("The session host has closed.");
                if (guard) {
                    if (const auto error = guard(); !error.isEmpty())
                        return error;
                }
                const auto current = sessions_.constFind(sessionId);
                if (current == sessions_.cend() || current->stored.generation != generation ||
                    current->stored.threadId != thread)
                    return QStringLiteral("The session's execution context changed.");
                return checkRepositoryHistory(*current, {});
            });
        return;
    }
    QJsonObject sandbox{{QStringLiteral("type"), sandboxType(options)}};
    if (const QStringList places = turnPlaces(*it, options); !places.isEmpty())
        sandbox.insert(QStringLiteral("writableRoots"), QJsonArray::fromStringList(places));
    QJsonObject params{{QStringLiteral("threadId"), it->stored.threadId},
                       {QStringLiteral("cwd"), it->submittedExecutionDirectory},
                       {QStringLiteral("approvalPolicy"), approvalPolicy(options)},
                       {QStringLiteral("sandboxPolicy"), sandbox},
                       {QStringLiteral("input"), input}};
    for (const QString& key : {QStringLiteral("model"), QStringLiteral("effort")}) {
        const QString value = options.value(key).toString();
        if (!value.isEmpty()) {
            params.insert(key, value);
        }
    }
    const auto target = repositoryPrefixTarget(*it);
    const bool writingHandover =
        it->handoverTurn > 0 ||
        (teams_ && teams_->handoverState(sessionId) == teams::handover::writing);
    const auto evidence = writingHandover ? std::nullopt : repositoryPrefixEvidence(target, params);
    const auto prepared = evidence && evidence->budget && evidence->count
                              ? repositoryPrefixDelivery_.prepare(target, evidence)
                              : std::nullopt;
    const auto recall = pendingPrivateRecall_.take(sessionId);
    if (recall.turn == target.turn)
        privateRecallReports_.insert(sessionId,
                                     {recall, {}, QStringLiteral("unverified_adapter"), 0, {}});
    const auto sent = std::make_shared<QVector<prefix_memory::Candidate>>();
    const auto sentWindow = std::make_shared<std::optional<prefix_memory::Window>>();
    adapter_->startTurn(
        params,
        whileAlive([this, sessionId, generation, turn = target.turn, sent,
                    sentWindow](const QJsonObject& result, const QString& providerError) {
            if (providerError.isEmpty() && *sentWindow)
                for (const auto& candidate : *sent)
                    repositoryPrefixDelivery_.accepted(**sentWindow, candidate);
            auto report = privateRecallReports_.find(sessionId);
            if (report != privateRecallReports_.end() && report->request.turn == turn &&
                report->request.generation == generation) {
                if (providerError.isEmpty() && report->charge > 0)
                    report->outcome = QStringLiteral("accepted");
                else if (!providerError.isEmpty() && report->charge == 0)
                    report->outcome = QStringLiteral("dispatch_refused");
            }
            auto current = sessions_.find(sessionId);
            if (current == sessions_.end() || current->stored.generation != generation ||
                current->stored.currentTurnSequence != turn ||
                current->stored.state == QStringLiteral("interrupted")) {
                return;
            }
            current->startingTurn = false;
            if (!providerError.isEmpty()) {
                const bool privateInput = !current->privateHistoryThread.isEmpty() &&
                                          current->stored.threadId == current->privateHistoryThread;
                failTurnStart(*current, privateInput
                                            ? QStringLiteral("The private turn could not start.")
                                            : providerError);
                return;
            }
            // The provider has the turn, and with it the handoff note.
            noteTurnContextAccepted(*current);
            // turn/completed or a provider exit can arrive before this reply. Only a
            // turn that is still starting may become running; otherwise the session
            // would stay busy forever.
            if (current->stored.state != QStringLiteral("starting"))
                return;
            current->stored.turnId = result.value(QStringLiteral("turn"))
                                         .toObject()
                                         .value(QStringLiteral("id"))
                                         .toString();
            current->stored.state = QStringLiteral("running");
            journal_->upsertSession(current->stored);
        }),
        turnDispatchGuard(*it, params.value("cwd").toString(), retry),
        [this, self = QPointer<SessionHost>(this), target, generation, prepared, recall,
         executionPolicy = it->stored.executionPolicy, sent,
         sentWindow](const QJsonObject& wire, QJsonArray& dispatchInput, bool& privateOutput) {
            if (!self)
                return QStringLiteral("The session host has closed.");
            const auto live = sessions_.constFind(target.conversation);
            if (live == sessions_.cend() || live->stored.generation != generation ||
                live->stored.currentTurnSequence != target.turn ||
                live->stored.threadId != target.thread ||
                (!live->stored.adapter.isEmpty() && live->stored.adapter != "codex"))
                return QStringLiteral("The session's execution context changed.");
            auto current = repositoryPrefixTarget(*live);
            if (wire.value("cwd").toString() != current.checkout)
                current.checkout.clear();
            const auto currentEvidence = repositoryPrefixEvidence(current, wire);
            const bool privateReuse = verifyPrivateRecallHistory(recall, current, currentEvidence);
            const auto history =
                repositoryPrefixDelivery_.checkHistory(current, currentEvidence, privateReuse);
            if (!history.isEmpty())
                return history;
            privateOutput = privateReuse;
            const bool recallDue = recall.turn == target.turn && currentEvidence &&
                                   currentEvidence->verifiedPrivateHistory &&
                                   currentEvidence->budget && currentEvidence->count;
            if (!prepared && !recallDue)
                return QString{};
            if (current.checkout != target.checkout || current.context != target.context ||
                current.role != target.role || live->stored.executionPolicy != executionPolicy ||
                live->stopRequested)
                return QStringLiteral("The session's execution context changed.");
            if (!currentEvidence)
                return QStringLiteral("Message not sent: repository facts could not be verified.");
            std::optional<prefix_memory::RepositoryPrefixDelivery::RecallBlock> block;
            auto deliveredRecall = recall;
            if (recallDue) {
                auto report = privateRecallReports_.find(current.conversation);
                if (report != privateRecallReports_.end())
                    report->outcome = QStringLiteral("selection_unavailable");
                const auto selected =
                    resolvePrivateRecall(recall, current, *currentEvidence, recall.excerpt);
                if (selected) {
                    QStringList text;
                    deliveredRecall.versions.clear();
                    const auto exposures = privateRecallExposures_.value(current.thread);
                    for (const auto& item : *selected) {
                        const bool repeated = std::any_of(
                            exposures.cbegin(), exposures.cend(), [&](const auto& exposure) {
                                return exposure.request.excerpt == recall.excerpt &&
                                       exposure.request.versions.contains(item.receipt.version);
                            });
                        const bool alreadyInInput = std::any_of(
                            dispatchInput.cbegin(), dispatchInput.cend(), [&](const auto& input) {
                                return input.toObject().value("text").toString().contains(
                                    item.text);
                            });
                        const bool alreadyInPrefix =
                            prepared && prepared->facts.rendered.bytes.contains(item.text.toUtf8());
                        if (repeated || alreadyInInput || alreadyInPrefix ||
                            text.contains(item.text))
                            continue;
                        text.append(item.text);
                        deliveredRecall.versions.append(item.receipt.version);
                    }
                    if (report != privateRecallReports_.end())
                        report->outcome = text.isEmpty() ? QStringLiteral("duplicate")
                                                         : QStringLiteral("budget_unavailable");
                    if (!text.isEmpty())
                        block.emplace(prefix_memory::RepositoryPrefixDelivery::RecallBlock{
                            text.join(u'\n'), [&] {
                                return (!privateReuse || verifyPrivateRecallHistory(
                                                             recall, current, currentEvidence)) &&
                                       resolvePrivateRecall(deliveredRecall, current,
                                                            *currentEvidence)
                                           .has_value();
                            }});
                }
            }
            *sentWindow = currentEvidence->window;
            const auto result = repositoryPrefixDelivery_.append(
                current, prepared, *currentEvidence, block, dispatchInput, *sent);
            if (result.isEmpty() && privateReuse &&
                !verifyPrivateRecallHistory(recall, current, currentEvidence))
                return QStringLiteral("Private memory in this history could not be verified.");
            if (result.isEmpty())
                for (const auto& candidate : *sent) {
                    if (candidate.kind != prefix_memory::Kind::ExplicitRecall)
                        continue;
                    privateOutput = true;
                    sessions_[current.conversation].privateHistoryThread = current.thread;
                    auto& exposures = privateRecallExposures_[current.thread];
                    exposures.append({deliveredRecall, currentEvidence->window});
                    if (exposures.size() > 32)
                        privateRecallExposures_.remove(current.thread);
                    auto report = privateRecallReports_.find(current.conversation);
                    if (report != privateRecallReports_.end()) {
                        report->request = deliveredRecall;
                        report->window = currentEvidence->window;
                        report->charge = candidate.tokens;
                        report->outcome = QStringLiteral("unknown");
                    }
                }
            return result;
        });
}

void SessionHost::abandonTurnApprovals(const QString& sessionId) {
    // The provider stops waiting for a turn's approvals and questions when the turn ends. An
    // answer given afterwards would go to a request it has forgotten, so they expire before the
    // completion is published and a late answer is refused.
    forgetProviderRoutes(
        approvals_->abandonPending([&sessionId](const QString& id) { return id == sessionId; }));
}

void SessionHost::failTurnStart(Session& session, const QString& message) {
    discardPendingPrivateRecall(session.stored);
    if (std::exchange(session.decisionLaunchPending, false))
        (void)journal_->claimDecisionLaunch(session.stored);
    session.mutationOrigin.revoke();
    session.startingTurn = false;
    // A Stop pressed while this turn was starting belongs to it; kept, it would interrupt the
    // next turn as soon as it starts and keep the worktree switch unavailable until then.
    session.interruptPending = false;
    releaseTurnAttachments(session);
    // ADR 0139: a compaction nobody asked for leaves the conversation as it was.
    const bool compaction = !session.compactionSource.isEmpty();
    const bool manual = session.compactionSource == QStringLiteral("manual");
    session.stored.state = compaction ? QStringLiteral("ready") : QStringLiteral("failed");
    journal_->upsertSession(session.stored);
    // The user stopped the compaction before the provider had it: stopped, not failed.
    if (manual && session.stopRequested) {
        appendEvent(session, QStringLiteral("turn.completed"),
                    turnCompletion(session, QStringLiteral("interrupted")));
        return;
    }
    const QString source = std::exchange(session.compactionSource, {});
    session.lastTurnCompacted = session.lastTurnCompacted || (compaction && !manual);
    // The turn never ran and no turn.completed follows: said on the event, with the turn,
    // so the broker ends the requests that turn carried (ADR 0114 §8).
    QJsonObject failure{{QStringLiteral("message"), message},
                        {QStringLiteral("turn_start_failed"), true},
                        {QStringLiteral("turn_sequence"), session.stored.currentTurnSequence}};
    if (compaction)
        failure.insert(QStringLiteral("compaction"), source);
    appendEvent(session, QStringLiteral("runtime.error"), failure);
}

void SessionHost::providerStopped(const QString& adapterName, const QString& reason) {
    const auto isolated = [this](const Session& session) {
        if (session.stored.adapter == "codex")
            return adapter_ != nullptr && adapter_->ownsIsolatedThread(session.stored.threadId);
        const auto* acp = qobject_cast<AcpAdapter*>(provider(session.stored.adapter));
        return acp && acp->ownsIsolatedSession(session.stored.id);
    };
    // Pending approvals carry the exited process's request ids, which the next process reuses.
    // Only that provider's approvals go: another provider's process is still waiting on its own.
    approvals_->abandonPending([this, &adapterName, &isolated](const QString& sessionId) {
        const auto it = sessions_.constFind(sessionId);
        return it == sessions_.cend() || (it->stored.adapter == adapterName && !isolated(*it));
    });
    for (auto it = pendingProviderByRequest_.begin(); it != pendingProviderByRequest_.end();) {
        if (it.value() == adapterName &&
            (adapter_ == nullptr || !adapter_->ownsIsolatedRequest(it.key())))
            it = pendingProviderByRequest_.erase(it);
        else
            ++it;
    }
    for (Session& session : sessions_) {
        if (session.stored.adapter != adapterName || isolated(session))
            continue;
        // Turn ids are per provider process; the next process may reuse them.
        session.postTurnCompactionCursor = 0;
        session.completedTurnId.clear();
        session.failedTurnId.clear();
        session.completedItems.clear();
        session.completedItemOrder.clear();
        session.fileChanges.clear();
        endBackgroundTasks(session, QStringLiteral("worker_restart"));
        if (!session.attachedToProvider && !session.startingTurn &&
            session.stored.turnId.isEmpty()) {
            continue;
        }
        session.attachedToProvider = false;
        session.startingTurn = false;
        discardPendingPrivateRecall(session.stored);
        session.interruptPending = false;
        // The provider thread and its turn are gone: clear the turn and release its attachments,
        // as turn/completed would, so interrupts and attachment quotas do not stay stuck.
        session.stored.turnId.clear();
        session.stored.state = session.compactionSource.isEmpty() ? "offline" : "ready";
        releaseTurnAttachments(session);
        journal_->upsertSession(session.stored);
        appendEvent(session, QStringLiteral("runtime.stopped"),
                    {{QStringLiteral("message"), reason}});
    }
}

void SessionHost::providerReloaded(const QString& provider, const QString& reason,
                                   const QString& startingSession) {
    Q_UNUSED(reason)
    // A planned reload (Codex's browser settings or updated CLI, an updated Claude sidecar)
    // only happens while no turn, call or approval is outstanding. Sessions keep their state and
    // journal: nothing failed, the thread is simply resumed in the new process on the next turn.
    for (Session& session : sessions_) {
        // The turn that asked for the reload is not running yet: the new process gets it.
        if (session.stored.adapter != provider || session.stored.id == startingSession)
            continue;
        if (session.stored.state == QStringLiteral("running") || session.startingTurn) {
            // Not idle after all (fail-safe): treat as a provider stop for this session.
            providerStopped(provider, provider == QStringLiteral("claude")
                                          ? QStringLiteral("The Claude sidecar restarted.")
                                          : QStringLiteral("Codex app-server restarted."));
            return;
        }
    }
    for (Session& session : sessions_) {
        if (session.stored.adapter == provider) {
            session.attachedToProvider = false;
            session.postTurnCompactionCursor = 0;
            session.completedTurnId.clear();
            session.failedTurnId.clear();
            session.completedItems.clear();
            session.completedItemOrder.clear();
            session.fileChanges.clear();
        }
    }
}

ProviderAdapter::Callback SessionHost::interruptReply(Session& session) {
    ++session.openInterrupts;
    return whileAlive([this, sessionId = session.stored.id, generation = session.stored.generation,
                       stop = session.stopId](const QJsonObject&, const QString& providerError) {
        const auto it = sessions_.find(sessionId);
        if (providerError.isEmpty() || it == sessions_.end() || it->stored.generation != generation)
            return;
        // The turn keeps running when an interrupt fails, so it takes a steer again. Another
        // interrupt may still end it, and a late answer says nothing about a later turn's Stop.
        if (it->stopRequested && it->stopId == stop) {
            --it->openInterrupts;
            endRefusedStop(*it);
        }
        appendEvent(*it, QStringLiteral("turn.interrupt_failed"),
                    {{QStringLiteral("message"), providerError}});
    });
}

void SessionHost::endRefusedStop(Session& session) {
    // A Stop kept for turn.started has not been asked of the provider yet: it may still end it.
    if (session.openInterrupts > 0 || session.interruptPending)
        return;
    session.stopRequested = false;
    session.stoppedBy.clear();
}

void SessionHost::sendKeptStop(Session& session) {
    if (!session.interruptPending)
        return;
    // Cursor emits turn.started immediately before it writes session/prompt. Queue the
    // interrupt so ACP receives cancel after that prompt rather than before it exists.
    QTimer::singleShot(
        0, this,
        [this, sessionId = session.stored.id, generation = session.stored.generation,
         turn = session.stored.currentTurnSequence] {
            const auto it = sessions_.find(sessionId);
            // The end of the turn drops the Stop kept for it.
            if (it == sessions_.end() || it->stored.generation != generation ||
                it->stored.currentTurnSequence != turn ||
                !std::exchange(it->interruptPending, false))
                return;
            const QJsonObject sent = interrupt({{QStringLiteral("session_id"), sessionId},
                                                {QStringLiteral("session_generation"), generation},
                                                {QStringLiteral("stopped_by"), it->stoppedBy}});
            if (sent.value(QStringLiteral("ok")).toBool())
                return;
            endRefusedStop(*it);
            appendEvent(*it, QStringLiteral("turn.interrupt_failed"),
                        {{QStringLiteral("message"), sent.value(QStringLiteral("error_message"))}});
        });
}

QJsonObject SessionHost::turnCompletion(Session& session, const QString& status) {
    discardPendingPrivateRecall(session.stored);
    if (managedTasks_)
        managedTasks_->releaseStartReplies({session.stored.id, session.stored.generation, {}});
    session.interruptPending = false;
    QJsonObject completed{{QStringLiteral("status"), status}};
    // Only an interrupted end is the Stop's; a turn that finished first keeps its own status.
    const QString stoppedBy = std::exchange(session.stoppedBy, QString{});
    if (std::exchange(session.stopRequested, false) &&
        (status == QStringLiteral("interrupted") || status == QStringLiteral("stopped"))) {
        // The leader's stop is a normal end for the team: not the user's Stop (ADR 0114 §11).
        const bool byLeader = stoppedBy == QStringLiteral("leader");
        completed.insert(QStringLiteral("reason"),
                         byLeader ? QStringLiteral("leader") : QStringLiteral("user"));
        if (byLeader)
            completed.insert(QStringLiteral("stopped_by"), QStringLiteral("leader"));
    }
    // ADR 0139: the end of a compaction says so, so it raises no notification, and it leaves
    // the reply the conversation waits for, and its work report, as they were.
    if (!session.compactionSource.isEmpty()) {
        completed.insert(QStringLiteral("compaction"), session.compactionSource);
        // The command ending is not proof that the context shrank; the provider's marker is.
        if (session.compactionSource == QStringLiteral("manual"))
            completed.insert(QStringLiteral("compacted"), session.nativeCompactedThisTurn);
        session.lastAnswerText.clear();
        session.decisionRequested = false;
        session.turnDecision = {};
        session.turnQuestion.clear();
        return completed;
    }
    // Only the actual end row publishes pending data. A page containing this row is
    // self-contained, and an older turn's ledger can never become this turn's report.
    const QJsonObject report = journal_->workReport(session.stored.id, session.stored.generation);
    if (!report.isEmpty() &&
        report.value(QStringLiteral("turn")).toInteger() == session.stored.currentTurnSequence)
        completed.insert(QStringLiteral("work_report"), work_report::currentRequest(report));
    // #125: a finished turn whose answer asks the user to decide ends as Waiting for you.
    const bool finished = status.isEmpty() || status == QStringLiteral("completed") ||
                          status == QStringLiteral("ready");
    const bool awaiting = finished && endsWaitingForUser(session);
    setAwaitingReply(session, awaiting);
    if (awaiting)
        completed.insert(QStringLiteral("awaiting_reply"), true);
    if (awaiting && !session.turnDecision.isEmpty() &&
        session.turnDecision.value("turn_sequence").toInteger() ==
            session.stored.currentTurnSequence)
        completed.insert(QStringLiteral("decision_request"), session.turnDecision);
    else if (awaiting && !session.turnQuestion.isEmpty())
        completed.insert(QStringLiteral("question_summary"), session.turnQuestion);
    session.lastAnswerText.clear();
    session.decisionRequested = false;
    session.turnDecision = {};
    session.turnQuestion.clear();
    return completed;
}

} // namespace faifocode::daemon
