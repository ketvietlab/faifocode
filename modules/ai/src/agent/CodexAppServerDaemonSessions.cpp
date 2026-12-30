#include "BrowserAgentInstructions.h"
#include "SessionCatalogReader.h"
#include "agent/CodexAppServer.h"

#include "agent/DaemonTranscriptProjection.h"
#include <algorithm>

#include "CodexBrowserTools.h"
#include "CodexLaunchReloader.h"
#include "CodexServerRequests.h"
#include "DaemonClient.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QTimer>

#include <utility>

// Daemon mode: calls, the session list and restoring attached conversations.

namespace faifocode {

void CodexAppServer::answerDaemonDecision(const QString& id, qint64 generation,
                                          const QJsonObject& identity, ResponseCallback callback) {
    const auto session = daemonSessions_.constFind(id);
    if (!daemon_ || !daemon_->isReady() || !daemon_->hasFeature("session.decision_reply/1") ||
        session == daemonSessions_.cend() || session->generation != generation) {
        callback({}, QStringLiteral("Decision reply unavailable. Reconnect or use the composer."));
        return;
    }
    requestDaemon("session.decision.answer", identity, id, generation, std::move(callback));
}
namespace {

constexpr int legacyRestoreReplayBatchSize = 16;
constexpr int restoreReplayBatchSize = 128;

QString normalizedLocalPath(const QString& path) {
    if (path.isEmpty()) {
        return {};
    }
    const QFileInfo info(path);
    const QString canonical = info.canonicalFilePath();
    return QDir::cleanPath(canonical.isEmpty() ? info.absoluteFilePath() : canonical);
}

} // namespace

void CodexAppServer::setupDaemonTransport(remote::DaemonClient* machineDaemon) {
    daemonMode_ = true;
    if (machineDaemon != nullptr) {
        // Another machine's client: its route set it up and owns it (ADR 0144).
        daemon_ = machineDaemon;
        connect(machineDaemon, &QObject::destroyed, this, [this] { setReady(false); });
    } else {
        daemon_ = new remote::DaemonClient(this);
        daemon_->setActivityGroupsEnabled(true);
    }
    executable_ = daemon_->isAvailable() ? QStringLiteral("faifoengine") : QString{};
    connect(daemon_, &remote::DaemonClient::readyChanged, this, [this](const bool ready) {
        setReady(ready);
        if (ready) {
            refreshDaemonSessions();
        } else {
            daemonSessionListInFlight_ = false;
            ++daemonSessionListEpoch_;
            ++daemonDiscoveryEpoch_;
            daemonDiscoveryInFlight_ = false;
            daemonDiscoveryCursors_.clear();
            restoringDaemonSessions_.clear();
            daemonRestoreQueue_.clear();
            activeDaemonRestoreSession_.clear();
            setRestoring(false);
        }
    });
    connect(daemon_, &remote::DaemonClient::eventReceived, this,
            &CodexAppServer::consumeDaemonEvent);
    connect(daemon_, &remote::DaemonClient::noticeReceived, this,
            [this](const QString& type, const QJsonObject& payload) {
                if (type != QStringLiteral("session.compact_support"))
                    return;
                const QString sessionId = payload.value("session_id").toString();
                const auto found = daemonSessions_.constFind(sessionId);
                if (found == daemonSessions_.cend() ||
                    found->generation != payload.value("session_generation").toInteger())
                    return;
                emit notificationReceived(QStringLiteral("daemon/compactSupport"),
                                          {{"threadId", sessionId},
                                           {"provider", payload.value("provider")},
                                           {"supported", payload.value("supported")}});
            });
    connect(daemon_, &remote::DaemonClient::disconnected, this, [](const QString&) {});
    if (machineDaemon != nullptr && daemon_->isReady())
        QMetaObject::invokeMethod(
            this,
            [this] {
                if (daemon_ != nullptr && daemon_->isReady()) {
                    setReady(true);
                    refreshDaemonSessions();
                }
            },
            Qt::QueuedConnection);
}

CodexAppServer::~CodexAppServer() {
    daemonCalls_.invalidate();
    // A pending reply's owner (an AgentSessionManager that was destroyed first) is already gone,
    // so a failure callback now would call into freed memory; nobody is left to tell.
    pending_.clear();
    queued_.clear();
    stop();
}

void CodexAppServer::requestDaemon(const QString& type, const QJsonObject& payload,
                                   const QString& sessionId, const qint64 generation,
                                   ResponseCallback callback, const QString& messageId) {
    if (callback)
        callback = daemonCalls_.wrap(std::move(callback));
    daemon_->call(type, payload, sessionId, generation, std::move(callback), messageId);
}

void CodexAppServer::prioritizeDaemonRestore(const QString& worktreePath,
                                             const QString& sessionId) {
    daemonRestorePriorityPath_ = normalizedLocalPath(worktreePath);
    daemonRestorePrioritySession_ = sessionId;
    reorderDaemonRestoreQueue();
    restoreNextDaemonSession();
}

bool CodexAppServer::isDaemonSessionRestoring(const QString& sessionId) const {
    return daemon_ != nullptr && !sessionId.isEmpty() &&
           (daemonSessionListInFlight_ || restoringDaemonSessions_.contains(sessionId));
}

void CodexAppServer::executionWorktreeCommand(const QString& id, const QString& type,
                                              const QJsonObject& payload,
                                              ResponseCallback callback) {
    const auto found = daemonSessions_.constFind(id);
    if (!daemon_ || found == daemonSessions_.cend()) {
        callback({}, "Conversation is not attached to FaifoEngine.");
        return;
    }
    requestDaemon(
        type, payload, id, found->generation,
        // A setup is about a worktree and never moves the conversation.
        [this, id, moves = !type.startsWith("session.setup."),
         callback = std::move(callback)](const QJsonObject& result, const QString& error) {
            auto it = daemonSessions_.find(id);
            if (moves && error.isEmpty() && it != daemonSessions_.end() &&
                result.contains("context_revision")) {
                if (result.value("context_revision").toInteger() < it->contextRevision) {
                    callback({}, "The conversation context changed. Refresh the picker.");
                    return;
                }
                it->contextRevision = result.value("context_revision").toInteger();
                it->cwd = result.value("worktree_path").toString(it->cwd);
                emit executionContextChanged(
                    id, result.value("current_branch").toString(QFileInfo(it->cwd).fileName()),
                    it->cwd, it->contextRevision);
            }
            callback(result, error);
        });
}

void CodexAppServer::daemonCall(const QString& method, const QJsonObject& params,
                                ResponseCallback callback) {
    if (!isAvailable()) {
        callback({}, QStringLiteral("FaifoEngine executable was not found."));
        return;
    }
    if (method.startsWith(QStringLiteral("daemon/storage"))) {
        // daemon/storage<Area>/<operation> → storage.<area>.<operation> (ADRs 0042, 0046, 0108).
        static const QHash<QString, QStringList> operations{
            {QStringLiteral("Retention"), {QStringLiteral("read"), QStringLiteral("apply")}},
            {QStringLiteral("Size"), {QStringLiteral("read"), QStringLiteral("apply")}},
            {QStringLiteral("Options"), {QStringLiteral("read"), QStringLiteral("apply")}},
            {QStringLiteral("Compaction"), {QStringLiteral("start"), QStringLiteral("read")}},
            {QStringLiteral("Breakdown"), {QStringLiteral("read")}},
            {QStringLiteral("Export"), {QStringLiteral("start"), QStringLiteral("read")}}};
        const QString area = method.section('/', 1, 1).mid(7); // after "storage"
        const QString operation = method.section('/', -1);
        const QString capability = QStringLiteral("storage.%1.%2").arg(area.toLower(), operation);
        if (method.count('/') != 2 || !operations.value(area).contains(operation) ||
            !daemon_->isReady() || !daemon_->hasCapability(capability)) {
            callback({}, QStringLiteral("Connect to an updated FaifoEngine on this computer, then "
                                        "reload storage settings."));
            return;
        }
        requestDaemon(capability, params, {}, -1, std::move(callback));
        return;
    }
    if (method.startsWith(QStringLiteral("daemon/agentOptions/"))) {
        // daemon/agentOptions/<read|apply> → agent.options.<operation> (ADR 0139).
        const QString operation = method.section('/', -1);
        const QString capability = QStringLiteral("agent.options.") + operation;
        if (method.count('/') != 2 ||
            (operation != QStringLiteral("read") && operation != QStringLiteral("apply")) ||
            !daemon_->isReady() || !daemon_->hasCapability(capability)) {
            callback({},
                     QStringLiteral("Connect to an updated FaifoEngine on this computer to change "
                                    "idle compaction."));
            return;
        }
        requestDaemon(capability, params, {}, -1, std::move(callback));
        return;
    }
    if (method == QStringLiteral("model/list")) {
        requestDaemon(QStringLiteral("provider.models"),
                      {{QStringLiteral("cursor"), params.value(QStringLiteral("cursor"))}}, {}, -1,
                      std::move(callback));
        return;
    }
    if (method == QStringLiteral("account/rateLimits/read")) {
        requestDaemon(QStringLiteral("provider.rate_limits"), {}, {}, -1, std::move(callback));
        return;
    }
    if (method.startsWith(QStringLiteral("provider/claudeCredentials/"))) {
        if (!daemon_->isReady() ||
            !daemon_->hasFeature(QStringLiteral("provider.claude.credentials/1"))) {
            callback({}, QStringLiteral("Connect to an updated FaifoEngine on this computer to "
                                        "configure Claude API keys."));
            return;
        }
        const QString operation = method.mid(QStringLiteral("provider/claudeCredentials/").size());
        requestDaemon(QStringLiteral("provider.claude.credentials.") + operation, params, {}, -1,
                      std::move(callback));
        return;
    }
    if (method == QStringLiteral("provider/runtimeStatus")) {
        // Daemons before protocol minor 1 do not report provider runtimes.
        if (daemon_->isReady() && !daemon_->hasFeature(QStringLiteral("provider.runtime_status"))) {
            callback({}, QStringLiteral("FaifoEngine does not support %1 yet.").arg(method));
            return;
        }
        requestDaemon(QStringLiteral("provider.runtime_status"), params, {}, -1,
                      std::move(callback));
        return;
    }
    if (method == QStringLiteral("thread/start")) {
        // A first message with images already has its conversation (session.prepare).
        QString sessionId = params.value(QStringLiteral("preparedSessionId")).toString();
        if (sessionId.isEmpty())
            sessionId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        DaemonSession session;
        session.cwd = params.value(QStringLiteral("cwd")).toString();
        session.options = params;
        // Images can take until the user reads another conversation: that one stays the live one,
        // and this one loads its window when it is opened.
        const bool background = params.value(QStringLiteral("background")).toBool();
        session.windowReady = !background;
        daemonSessions_.insert(sessionId, session);
        if (!background)
            daemonRestorePrioritySession_ = sessionId;
        callback({{QStringLiteral("thread"), QJsonObject{{QStringLiteral("id"), sessionId},
                                                         {QStringLiteral("turns"), QJsonArray{}}}}},
                 {});
        return;
    }
    if (method == QStringLiteral("thread/resume")) {
        const QString sessionId = params.value(QStringLiteral("threadId")).toString();
        auto& session = daemonSessions_[sessionId];
        if (session.cwd.isEmpty())
            session.cwd = params.value(QStringLiteral("cwd")).toString();
        session.options = params;
        callback({{QStringLiteral("thread"), QJsonObject{{QStringLiteral("id"), sessionId},
                                                         {QStringLiteral("turns"), QJsonArray{}}}}},
                 {});
        return;
    }
    if (method == QStringLiteral("thread/turns/list")) {
        callback({{QStringLiteral("data"), QJsonArray{}}}, {});
        return;
    }
    if (method == QStringLiteral("thread/read")) {
        callback({{QStringLiteral("thread"),
                   QJsonObject{{QStringLiteral("id"), params.value(QStringLiteral("threadId"))},
                               {QStringLiteral("turns"), QJsonArray{}}}}},
                 {});
        return;
    }
    if (method == QStringLiteral("thread/name/set")) {
        const QString sessionId = params.value(QStringLiteral("threadId")).toString();
        auto found = daemonSessions_.find(sessionId);
        if (found == daemonSessions_.end()) {
            callback({}, QStringLiteral("Unknown FaifoEngine session."));
            return;
        }
        requestDaemon(QStringLiteral("session.rename"),
                      {{QStringLiteral("title"), params.value(QStringLiteral("name"))}}, sessionId,
                      found->generation, std::move(callback));
        return;
    }
    if (method == QStringLiteral("thread/delete")) {
        const QString sessionId = params.value(QStringLiteral("threadId")).toString();
        const auto found = daemonSessions_.constFind(sessionId);
        const bool known = found != daemonSessions_.cend();
        // A saved conversation from before FaifoEngine, or from another journal, is in no catalog.
        // Only the daemon can tell that from a catalog still on its way, so it is asked without a
        // generation: it answers `session_not_found` for the first, which leaves nothing to
        // delete there, and refuses the second.
        const qint64 generation = known ? found->generation : -1;
        requestDaemon(QStringLiteral("session.delete"), {}, sessionId, generation,
                      [this, sessionId, known, callback = std::move(callback)](
                          const QJsonObject& result, const QString& error) mutable {
                          if (!known && result.value(QStringLiteral("error_code")).toString() ==
                                            QStringLiteral("session_not_found")) {
                              callback({}, {});
                              return;
                          }
                          if (error.isEmpty())
                              daemonSessions_.remove(sessionId);
                          callback(result, error);
                      });
        return;
    }
    if (method == QStringLiteral("thread/fork")) {
        const QString sessionId = params.value(QStringLiteral("threadId")).toString();
        auto found = daemonSessions_.find(sessionId);
        if (found == daemonSessions_.end()) {
            callback({}, QStringLiteral("Unknown FaifoEngine session."));
            return;
        }
        if (daemon_->isReady() && !daemon_->hasFeature(QStringLiteral("session.fork"))) {
            callback({}, QStringLiteral("FaifoEngine does not support %1 yet.").arg(method));
            return;
        }
        // The client names the fork so a retried request cannot fork twice.
        const QString forkId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        requestDaemon(
            QStringLiteral("session.fork"), {{QStringLiteral("fork_session_id"), forkId}},
            sessionId, found->generation,
            [this, sessionId, callback = std::move(callback)](const QJsonObject& result,
                                                              const QString& error) {
                if (!error.isEmpty()) {
                    callback({}, error);
                    return;
                }
                const QString forkId = result.value(QStringLiteral("session_id")).toString();
                DaemonSession fork;
                if (const auto source = daemonSessions_.constFind(sessionId);
                    source != daemonSessions_.cend())
                    fork.options = source->options;
                fork.options.insert(QStringLiteral("provider"),
                                    result.value(QStringLiteral("adapter")));
                fork.cwd =
                    normalizedLocalPath(result.value(QStringLiteral("worktree_path")).toString());
                fork.generation = result.value(QStringLiteral("session_generation")).toInteger(1);
                // The copied transcript is read through the transcript window when it is
                // shown.
                fork.cursor = result.value(QStringLiteral("last_event_cursor")).toInteger();
                fork.windowReady = !daemonHasTranscriptWindow_;
                daemonSessions_.insert(forkId, fork);
                emit daemonSessionDiscovered(result);
                callback({{QStringLiteral("thread"),
                           QJsonObject{{QStringLiteral("id"), forkId},
                                       {QStringLiteral("forkedFromId"), sessionId}}}},
                         {});
            });
        return;
    }
    if (method == QStringLiteral("turn/start")) {
        const QString sessionId = params.value(QStringLiteral("threadId")).toString();
        auto found = daemonSessions_.find(sessionId);
        if (found == daemonSessions_.end() || found->cwd.isEmpty()) {
            callback({}, QStringLiteral("FaifoEngine session has no worktree."));
            return;
        }
        QString prompt;
        for (const QJsonValue& value : params.value(QStringLiteral("input")).toArray()) {
            const QJsonObject input = value.toObject();
            if (input.value(QStringLiteral("type")).toString() == QStringLiteral("text")) {
                prompt = input.value(QStringLiteral("text")).toString();
                break;
            }
        }
        const auto option = [&params, &found](const QString& key) {
            const QString value = params.value(key).toString();
            return value.isEmpty() ? found->options.value(key).toString() : value;
        };
        const QString sandboxType = params.value(QStringLiteral("sandboxPolicy"))
                                        .toObject()
                                        .value(QStringLiteral("type"))
                                        .toString();
        const QString provider = params.value(QStringLiteral("provider"))
                                     .toString(found->options.value(QStringLiteral("provider"))
                                                   .toString(QStringLiteral("codex")));
        // A prepared conversation was given its options then, and its first turn takes them.
        const QJsonObject options =
            params.value(QStringLiteral("preparedSession")).toBool()
                ? QJsonObject{}
                : daemonTurnOptions(option(QStringLiteral("model")),
                                    option(QStringLiteral("effort")), sandboxType, provider);
        const auto retry = params.value("retryStart").toObject();
        const auto generation =
            retry.isEmpty() ? found->generation : retry.value("generation").toInteger();
        auto payload = retry.isEmpty()
                           ? QJsonObject{{"worktree_path", found->cwd},
                                         {"expected_context_revision", found->contextRevision},
                                         {"prompt", prompt},
                                         {"display_text", params.value("displayText")},
                                         {"client_message_id", params.value("clientMessageId")},
                                         {"input", params.value("input")},
                                         {"options", options}}
                           : retry.value("payload").toObject();
        const auto capturedInput = params.value("input").toArray();
        if (!retry.isEmpty()) {
            const auto retryAdapter = retry.value("adapter").toString();
            if (retryAdapter.isEmpty()) {
                callback({}, QStringLiteral("This FaifoEngine cannot safely retry the message. "
                                            "Discard it and submit it again."));
                return;
            }
            auto retryOptions = payload.value("options").toObject();
            retryOptions.remove("permission");
            payload.insert("options", retryOptions);
            payload.insert("desktop_retry", true);
            payload.insert("desktop_retry_adapter", retryAdapter);
            // Preserve explicit read-only intent as a restriction, never as authority.
            if (params.value("sandboxPolicy").toObject().value("type") == "readOnly")
                payload.insert("desktop_retry_read_only", true);
            payload.insert("input", capturedInput);
        } else {
            QJsonArray input;
            for (const auto& item : capturedInput) {
                auto block = item.toObject();
                block.remove("desktop_image_sha256");
                input.append(block);
            }
            payload.insert("input", input);
        }
        if (const auto staged = params.value(QStringLiteral("attachmentIds")).toArray();
            !staged.isEmpty())
            payload.insert(QStringLiteral("attachment_ids"), staged);
        const auto commandId = payload.value("client_message_id").toString();
        found->turnStartInFlight = true;
        requestDaemon(
            QStringLiteral("session.start_turn"), payload, sessionId, generation,
            [this, sessionId, generation, payload, retry,
             callback = std::move(callback)](const QJsonObject& result, const QString& error) {
                auto found = daemonSessions_.find(sessionId);
                if (found != daemonSessions_.end()) {
                    found->turnStartInFlight = false;
                    if (!error.isEmpty())
                        found->interruptRequested = false;
                    else if (std::exchange(found->interruptRequested, false))
                        requestDaemon(QStringLiteral("session.interrupt"), {}, sessionId,
                                      found->generation, [](const QJsonObject&, const QString&) {});
                }
                if (!error.isEmpty()) {
                    auto refusal = result;
                    if (result.value("error_code") == "provider_preparation_pending")
                        refusal.insert(
                            "retryStart",
                            QJsonObject{{"generation", generation},
                                        {"payload", payload},
                                        {"adapter", result.value("desktop_retry_adapter")}});
                    callback(refusal, error);
                    return;
                }
                if (!retry.isEmpty() && !result.value("accepted").toBool()) {
                    callback({}, QStringLiteral("FaifoEngine did not accept the message."));
                    return;
                }
                if (found == daemonSessions_.end()) {
                    callback({}, QStringLiteral("FaifoEngine session disappeared."));
                    return;
                }
                found->generation =
                    result.value(QStringLiteral("session_generation")).toInteger(found->generation);
                found->cursor = qMax(found->cursor,
                                     result.value(QStringLiteral("last_event_cursor")).toInteger());
                if (const QString number = result.value(QStringLiteral("number")).toString();
                    !number.isEmpty())
                    emit notificationReceived(QStringLiteral("daemon/conversationNumber"),
                                              {{QStringLiteral("threadId"), sessionId},
                                               {QStringLiteral("number"), number}});
                // The daemon has only queued the turn. Report the real id (possibly empty) so a
                // Stop pressed now stays pending until turn.started instead of interrupting a
                // fabricated turn that the daemon rejects.
                callback(
                    {{QStringLiteral("turn"), QJsonObject{{QStringLiteral("id"), found->turnId}}}},
                    {});
            },
            commandId);
        return;
    }
    if (method == QStringLiteral("thread/compact/start") ||
        method == QStringLiteral("thread/handover/start")) {
        daemonCompact(params, std::move(callback),
                      method == QStringLiteral("thread/handover/start"));
        return;
    }
    if (method == QStringLiteral("turn/steer")) {
        const QString sessionId = params.value(QStringLiteral("threadId")).toString();
        auto found = daemonSessions_.find(sessionId);
        if (found == daemonSessions_.end()) {
            callback({}, QStringLiteral("Unknown FaifoEngine session."));
            return;
        }
        QString prompt;
        const QJsonArray input = params.value(QStringLiteral("input")).toArray();
        if (!input.isEmpty()) {
            prompt = input.first().toObject().value(QStringLiteral("text")).toString();
        }
        // The whole input goes along: the daemon hands its images to the provider.
        QJsonObject payload{
            {QStringLiteral("prompt"), prompt},
            {QStringLiteral("display_text"), params.value(QStringLiteral("displayText"))},
            {QStringLiteral("input"), input},
            {"expected_context_revision", found->contextRevision},
            {QStringLiteral("expected_turn_id"), params.value(QStringLiteral("expectedTurnId"))}};
        if (const auto staged = params.value(QStringLiteral("attachmentIds")).toArray();
            !staged.isEmpty())
            payload.insert(QStringLiteral("attachment_ids"), staged);
        requestDaemon(QStringLiteral("session.steer"), payload, sessionId, found->generation,
                      std::move(callback));
        return;
    }
    if (method == QStringLiteral("turn/interrupt")) {
        const QString sessionId = params.value(QStringLiteral("threadId")).toString();
        auto found = daemonSessions_.find(sessionId);
        if (found == daemonSessions_.end()) {
            callback({}, QStringLiteral("Unknown FaifoEngine session."));
            return;
        }
        if (found->turnStartInFlight) {
            found->interruptRequested = true;
            callback({{QStringLiteral("accepted"), true}}, {});
            return;
        }
        requestDaemon(QStringLiteral("session.interrupt"), {}, sessionId, found->generation,
                      std::move(callback));
        return;
    }
    if (method == "agentMessages/read" || method == "agentMessages/release") {
        const QString sessionId = params.value("threadId").toString();
        const auto found = daemonSessions_.constFind(sessionId);
        const QString operation = method.endsWith("/release")
                                      ? QStringLiteral("session.agent_messages.release")
                                      : QStringLiteral("session.agent_messages.read");
        if (found == daemonSessions_.cend() || !daemon_->hasCapability(operation)) {
            callback({},
                     QStringLiteral("Update FaifoEngine to receive held messages from Desktop."));
            return;
        }
        requestDaemon(operation, {{"message_ids", params.value("messageIds")}}, sessionId,
                      found->generation, std::move(callback));
        return;
    }
    if (method == "workReport/read") {
        // ADR 0106: the conversation's current ledger for the Report tab.
        const QString sessionId = params.value("threadId").toString();
        const auto found = daemonSessions_.constFind(sessionId);
        const QString operation = QStringLiteral("session.work_report.read");
        if (found == daemonSessions_.cend() || !daemon_->hasCapability(operation)) {
            callback({}, QStringLiteral("Update FaifoEngine to see the work report."));
            return;
        }
        requestDaemon(operation, {}, sessionId, found->generation, std::move(callback));
        return;
    }
    if (method.startsWith(QStringLiteral("task/"))) {
        callDaemonBackgroundTask(method, params, std::move(callback));
        return;
    }
    callback({}, QStringLiteral("FaifoEngine does not support %1 yet.").arg(method));
}

qint64 CodexAppServer::daemonSessionCursor(const QString& sessionId, qint64 generation) const {
    const auto found = daemonSessions_.constFind(sessionId);
    return found != daemonSessions_.cend() && found->generation == generation ? found->cursor : 0;
}

void CodexAppServer::forgetDaemonSession(const QString& sessionId) {
    daemonSessions_.remove(sessionId);
    if (daemonRestorePrioritySession_ == sessionId)
        daemonRestorePrioritySession_.clear();
}

void CodexAppServer::markDaemonSessionSeen(const QString& sessionId, const qint64 cursor,
                                           ResponseCallback callback) {
    if (!daemon_ || sessionId.isEmpty()) {
        callback({}, QStringLiteral("FaifoEngine session marking is unavailable."));
        return;
    }
    auto found = daemonSessions_.find(sessionId);
    if (found == daemonSessions_.end()) {
        callback({}, QStringLiteral("Unknown FaifoEngine session."));
        return;
    }
    QJsonObject payload;
    if (cursor >= 0)
        payload.insert(QStringLiteral("cursor"), cursor);
    requestDaemon(QStringLiteral("session.mark_seen"), payload, sessionId, found->generation,
                  std::move(callback));
}

void CodexAppServer::setDaemonSessionArchived(const QString& sessionId, const bool archived,
                                              ResponseCallback callback) {
    if (!hasArchiveSupport() || sessionId.isEmpty()) {
        callback({}, QStringLiteral("FaifoEngine archiving is unavailable."));
        return;
    }
    const auto found = daemonSessions_.constFind(sessionId);
    if (found == daemonSessions_.cend()) {
        callback({}, QStringLiteral("Unknown FaifoEngine session."));
        return;
    }
    requestDaemon(QStringLiteral("session.set_archived"), {{QStringLiteral("archived"), archived}},
                  sessionId, found->generation, std::move(callback));
}

void CodexAppServer::markDaemonSessionDone(const QString& sessionId, ResponseCallback callback) {
    const auto found = daemonSessions_.constFind(sessionId);
    if (!daemon_ || !daemon_->hasFeature(QStringLiteral("session.awaiting_reply/1")) ||
        found == daemonSessions_.cend()) {
        callback({},
                 QStringLiteral("This FaifoEngine does not track conversations waiting for you."));
        return;
    }
    requestDaemon(QStringLiteral("session.mark_done"), {}, sessionId, found->generation,
                  std::move(callback));
}

void CodexAppServer::applyDaemonTombstones(const QJsonArray& tombstones) {
    for (const auto& value : tombstones) {
        const auto deleted = value.toObject();
        const auto id = deleted.value("session_id").toString();
        const auto generation = deleted.value("session_generation").toInteger();
        const auto found = daemonSessions_.constFind(id);
        if (found != daemonSessions_.cend() && found->generation == generation)
            daemonSessions_.remove(id);
        emit daemonSessionDeleted(id, generation);
    }
}

void CodexAppServer::readDaemonSessionCatalogPage(const quint64 epoch, ResponseCallback callback) {
    remote::readSessionCatalog(
        daemon_, this, [this, epoch] { return epoch == daemonSessionListEpoch_; },
        [this](const QJsonArray& rows, bool) { applyDaemonTombstones(rows); }, std::move(callback));
}

void CodexAppServer::refreshDaemonSessions() {
    daemonSessionListInFlight_ = true;
    restoringDaemonSessions_.clear();
    daemonRestoreQueue_.clear();
    activeDaemonRestoreSession_.clear();
    setRestoring(true);
    readDaemonSessionCatalogPage(++daemonSessionListEpoch_, [this](const QJsonObject& result,
                                                                   const QString& error) {
        daemonSessionListInFlight_ = false;
        QTimer::singleShot(0, this, &CodexAppServer::discoverDaemonSessions);
        if (!error.isEmpty()) {
            setRestoring(false);
            return;
        }
        daemonHasByteBoundedReplay_ =
            result.value(QStringLiteral("replay_page_max_bytes")).toInteger() > 0;
        daemonHasTranscriptWindow_ = result.value("transcript_window_version").toInt() == 1;
        daemonHasTranscriptAfterCursor_ =
            result.value("transcript_window_after_cursor").toBool(false);
        daemonTranscriptWindowMaxTurns_ =
            std::clamp(result.value("transcript_window_max_turns").toInt(3), 1, 20);
        daemonHasLargeEvents_ = result.value("transcript_large_event_version").toInt() == 1;
        QStringList sessionIds;
        applyDaemonTombstones(result.value("deleted_sessions").toArray());
        for (const QJsonValue& value : result.value(QStringLiteral("sessions")).toArray()) {
            const QJsonObject stored = value.toObject();
            const QString sessionId = stored.value(QStringLiteral("session_id")).toString();
            if (sessionId.isEmpty()) {
                continue;
            }
            sessionIds.append(sessionId);
            if (!daemonHasTranscriptWindow_)
                restoringDaemonSessions_.insert(sessionId);
            auto& session = daemonSessions_[sessionId];
            const auto nextGeneration = stored.value("session_generation").toInteger(1);
            if (session.generation != nextGeneration) {
                session.windowCursor = 0;
                session.deferredCursor = 0;
                for (auto it = daemonApprovals_.begin(); it != daemonApprovals_.end();) {
                    if (it->sessionId == sessionId)
                        it = daemonApprovals_.erase(it);
                    else
                        ++it;
                }
            }
            session.cwd =
                normalizedLocalPath(stored.value(QStringLiteral("worktree_path")).toString());
            session.contextRevision = stored.value("context_revision").toInteger(1);
            const auto effective = stored.value("effective").toObject();
            if (!effective.isEmpty()) {
                session.options.insert("model", effective.value("model"));
                session.options.insert("effort", effective.value("effort"));
            }
            session.generation = stored.value(QStringLiteral("session_generation")).toInteger(1);
            if (daemonHasTranscriptWindow_) {
                session.windowReady = false;
                session.cursor = stored.value("last_event_cursor").toInteger();
            }
            emit daemonSessionDiscovered(stored);
            emit notificationReceived(
                QStringLiteral("thread/backgroundTasks/updated"),
                {{QStringLiteral("threadId"), sessionId},
                 {QStringLiteral("tasks"), stored.value(QStringLiteral("background_tasks"))},
                 {QStringLiteral("summary"),
                  stored.value(QStringLiteral("background_task_summary"))}});
            if (!daemonHasTranscriptWindow_)
                emit daemonSessionRestoreStarted(sessionId);
        }
        if (daemonHasTranscriptWindow_) {
            setRestoring(false);
            return;
        }
        daemonRestoreQueue_ = sessionIds;
        reorderDaemonRestoreQueue();
        restoreNextDaemonSession();
        if (restoringDaemonSessions_.isEmpty()) {
            setRestoring(false);
        }
    });
}

void CodexAppServer::reorderDaemonRestoreQueue() {
    if (daemonRestoreQueue_.size() < 2) {
        return;
    }
    QStringList exact;
    QStringList sameWorktree;
    QStringList background;
    for (const QString& sessionId : std::exchange(daemonRestoreQueue_, {})) {
        if (!daemonRestorePrioritySession_.isEmpty() &&
            sessionId == daemonRestorePrioritySession_) {
            exact.append(sessionId);
        } else if (!daemonRestorePriorityPath_.isEmpty() &&
                   daemonSessions_.value(sessionId).cwd == daemonRestorePriorityPath_) {
            sameWorktree.append(sessionId);
        } else {
            background.append(sessionId);
        }
    }
    daemonRestoreQueue_ = exact + sameWorktree + background;
}

void CodexAppServer::restoreNextDaemonSession() {
    if (daemonSessionListInFlight_ || !activeDaemonRestoreSession_.isEmpty()) {
        return;
    }
    while (!daemonRestoreQueue_.isEmpty()) {
        const QString sessionId = daemonRestoreQueue_.takeFirst();
        if (!restoringDaemonSessions_.contains(sessionId) || !daemonSessions_.contains(sessionId)) {
            restoringDaemonSessions_.remove(sessionId);
            continue;
        }
        activeDaemonRestoreSession_ = sessionId;
        attachDaemonSession(sessionId);
        return;
    }
    if (restoringDaemonSessions_.isEmpty()) {
        setRestoring(false);
    }
}

void CodexAppServer::attachDaemonSession(const QString& sessionId) {
    if (restoringDaemonSessions_.contains(sessionId) && activeDaemonRestoreSession_ != sessionId) {
        return;
    }
    auto found = daemonSessions_.find(sessionId);
    if (found == daemonSessions_.end() || found->replayRequestInFlight) {
        return;
    }
    if (!found->replaying) {
        found->replaying = true;
        found->replayCursor = found->cursor;
    }
    found->replayRequestInFlight = true;
    const qint64 after = found->replayCursor;
    requestDaemon(
        QStringLiteral("session.attach"),
        {{QStringLiteral("after_cursor"), after},
         {QStringLiteral("compact_completed"), true},
         {QStringLiteral("limit"),
          daemonHasByteBoundedReplay_ ? restoreReplayBatchSize : legacyRestoreReplayBatchSize}},
        sessionId, found->generation,
        [this, sessionId](const QJsonObject& result, const QString& error) {
            auto found = daemonSessions_.find(sessionId);
            if (found == daemonSessions_.end()) {
                finishDaemonReplay(sessionId);
                return;
            }
            found->replayRequestInFlight = false;
            if (!error.isEmpty()) {
                const bool pruned = result.value(QStringLiteral("error_code")).toString() ==
                                        QStringLiteral("cursor_expired") ||
                                    result.value(QStringLiteral("events_pruned")).toBool();
                if (pruned) {
                    // Retention removed events after our cursor. Replaying from it would leave a
                    // silent hole, so drop the stale cursor and any events held behind it; the
                    // session manager reloads the transcript from scratch.
                    const qint64 earliest =
                        result.value(QStringLiteral("earliest_available_cursor")).toInteger(1);
                    found->cursor = qMax<qint64>(0, earliest - 1);
                    found->replayCursor = found->cursor;
                    found->deferredEvents.clear();
                    found->deferredBytes = 0;
                    found->windowReady = false;
                }
                finishDaemonReplay(sessionId);
                emit daemonReplayFailed(sessionId, error, pruned);
                return;
            }
            const QJsonArray events = result.value(QStringLiteral("events")).toArray();
            qint64 pageCursor = found->replayCursor;
            for (const QJsonValue& value : events) {
                const QJsonObject event = value.toObject();
                pageCursor =
                    qMax(pageCursor, event.value(QStringLiteral("cursor")).toInteger(pageCursor));
                dispatchDaemonEvent(
                    {{QStringLiteral("session_id"), event.value(QStringLiteral("session_id"))},
                     {QStringLiteral("session_generation"),
                      event.value(QStringLiteral("session_generation"))},
                     {QStringLiteral("cursor"), event.value(QStringLiteral("cursor"))},
                     {QStringLiteral("payload"),
                      QJsonObject{
                          {QStringLiteral("event_type"), event.value(QStringLiteral("event_type"))},
                          {QStringLiteral("data"), event.value(QStringLiteral("payload"))}}}});
            }
            found = daemonSessions_.find(sessionId);
            if (found == daemonSessions_.end()) {
                finishDaemonReplay(sessionId);
                return;
            }
            // An active daemon from an older product build does not return the
            // compact-replay cursor. Fall back to the final event in its page
            // so upgrade deferral cannot leave Desktop in an attach loop.
            found->replayCursor =
                qMax(found->replayCursor,
                     result.value(QStringLiteral("next_event_cursor")).toInteger(pageCursor));
            found->cursor = qMax(found->cursor, found->replayCursor);
            if (found->replayCursor <
                result.value(QStringLiteral("last_event_cursor")).toInteger()) {
                QTimer::singleShot(0, this, [this, sessionId] { attachDaemonSession(sessionId); });
            } else {
                finishDaemonReplay(sessionId);
            }
        });
}

} // namespace faifocode
