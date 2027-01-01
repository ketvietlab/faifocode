// ADR 0139: an eligible resting conversation compacts its native context shortly
// before the provider's prompt cache expires. The policy is runtime/IdleCompaction; this file
// times it, checks the conversation when it is due and starts the compaction as a turn.
#include "protocol/DaemonProtocol.h"
#include "runtime/IdleCompaction.h"
#include "runtime/ManagedTaskBridge.h"
#include "runtime/SessionHost.h"
#include "teams/TeamContextReset.h"

#include <QUuid>

#include <algorithm>

namespace faifocode::daemon {
namespace {

// The longest the timer sleeps, so a clock that jumped (a resumed computer) is noticed.
constexpr qint64 maximumTimerMs = 10LL * 60 * 1000;

// Each completed turn supplies at most one candidate and one terminal skip message.
void logPostTurnCompactionSkip(const char* reason) {
    qInfo("post_turn_compaction_skipped reason=%s", reason);
}

QString unfinishedReviewTask(const teams::Team* team, const StoredSession& session) {
    if (!team || session.threadId.isEmpty())
        return {};
    return teams::context_reset::unfinishedReviewTask(*team, session.id, session.threadId);
}

} // namespace

void SessionHost::markCompactionSeen(Session& session) {
    if (std::exchange(session.compactionFromSeen, false) &&
        journal_->markSessionSeen(session.stored.id, session.stored.generation,
                                  session.stored.lastCursor))
        session.stored.lastSeenCursor = session.stored.lastCursor;
}

void SessionHost::scheduleIdleCompaction(Session& session) {
    const QString source = std::exchange(session.compactionSource, {});
    // A manual compaction the provider did not confirm, or that never ran, leaves the thread
    // as it was, so what was due before it still is.
    const bool unconfirmedManual = source == "manual" && !session.nativeCompactedThisTurn;
    const bool explicitCompaction =
        unconfirmedManual ? session.lastTurnCompacted : !source.isEmpty();
    if (!source.isEmpty())
        markCompactionSeen(session);
    const auto options = journal_->agentOptions();
    const auto* team = teams_ ? teams_->teamOf(session.stored.id) : nullptr;
    const QString role = team ? team->member(session.stored.id)->role : QString{};
    session.idleCompactionReviewTask = unfinishedReviewTask(team, session.stored);
    session.lastTurnCompacted =
        explicitCompaction ||
        (session.nativeCompactedThisTurn &&
         (role == "leader" || (role == "reviewer" && !session.idleCompactionReviewTask.isEmpty())));
    const auto due = idle_compaction::dueAt(
        {.provider = session.stored.adapter,
         .role = role,
         .cacheTtl = session.cacheTtl,
         .lastTurnEnded = session.lastTurnEnded,
         .lastTurnCompacted = session.lastTurnCompacted,
         .enabled = options && options->idleCompaction,
         .unfinishedReviewTask = !session.idleCompactionReviewTask.isEmpty()});
    session.idleCompactionDue = due.value_or(QDateTime{});
    armIdleCompactionTimer();
}

std::function<void()> SessionHost::postTurnCompaction(Session& session,
                                                      const QJsonObject& completion) {
    const auto& stored = session.stored;
    const auto* team = teams_ ? teams_->teamOf(stored.id) : nullptr;
    if (!team)
        return {};
    const QString role = team->member(stored.id)->role;
    const QString task = unfinishedReviewTask(team, stored);
    if (!idle_compaction::shouldCompactAfterTurn(stored.adapter, role, !task.isEmpty(),
                                                 session.turnContextTokens,
                                                 team->compactTokens(role)))
        return {};

    const QString status = completion.value("status").toString();
    const char* reason = nullptr;
    if (!session.compactionSource.isEmpty() || session.nativeCompactedThisTurn)
        reason = "already_compacted";
    else if ((!status.isEmpty() && status != "completed" && status != "ready") ||
             completion.value("reason") == "user")
        reason = "turn_unsuccessful";
    else if (stored.threadId.isEmpty() ||
             stored.contextRevision != session.submittedContextRevision)
        reason = "context_changed";
    else if (stored.state != "ready" || stored.awaitingReply)
        reason = "session_unavailable";
    if (reason) {
        logPostTurnCompactionSkip(reason);
        return {};
    }

    session.postTurnCompactionCursor = stored.lastCursor;
    session.postTurnContextTokens = session.turnContextTokens;
    return [this, completed = stored, teamId = team->id, role, task] {
        dispatchPostTurnCompaction(completed, teamId, role, task);
    };
}

void SessionHost::dispatchPostTurnCompaction(const StoredSession& completed, const qint64 teamId,
                                             const QString& role, const QString& task,
                                             const QJsonObject* checkoutResult) {
    auto it = sessions_.find(completed.id);
    if (it == sessions_.end() || it->stored.generation != completed.generation ||
        it->postTurnCompactionCursor != completed.lastCursor) {
        logPostTurnCompactionSkip("candidate_cancelled");
        return;
    }
    const auto skip = [&](const char* reason) {
        // Checkout preparation can publish an event before returning a refusal.
        auto candidate = sessions_.find(completed.id);
        if (candidate != sessions_.end() && candidate->stored.generation == completed.generation &&
            candidate->postTurnCompactionCursor == completed.lastCursor)
            candidate->postTurnCompactionCursor = 0;
        logPostTurnCompactionSkip(reason);
    };
    const auto& current = it->stored;
    if (current.currentTurnSequence != completed.currentTurnSequence ||
        current.threadId != completed.threadId || current.adapter != completed.adapter ||
        current.contextRevision != completed.contextRevision || !it->handoffFrom.isEmpty() ||
        !it->contextResetNote.isEmpty() || it->contextWorktreePending ||
        (teams_ && teams::handover::underWay(teams_->handoverState(current.id))))
        return skip("context_changed");
    if (it->startingTurn || it->interruptPending || current.state != "ready" ||
        current.awaitingReply || !current.archivedAt.isEmpty() || !it->deferredJournal.isEmpty())
        return skip("session_unavailable");
    if (hasLiveBackgroundTasks(*it))
        return skip("background_work");
    const auto* team = teams_->teamOf(current.id);
    if (!team || team->id != teamId || team->member(current.id)->role != role ||
        unfinishedReviewTask(team, current) != task || teams_->pendingSwitch(current.id) ||
        !team->member(current.id)->pendingPolicy.isEmpty())
        return skip("team_scope_changed");
    // The user may have raised the limit, or chosen Native, since the turn ended.
    if (!idle_compaction::shouldCompactAfterTurn(current.adapter, role, !task.isEmpty(),
                                                 it->postTurnContextTokens,
                                                 team->compactTokens(role)))
        return skip("limit_changed");
    if (compactionHasPendingMessage(current))
        return skip("agent_message_pending");
    if (managedTasks_ && managedTasks_->ownsJobsOrPendingWake({current.id, current.generation, {}}))
        return skip("managed_work_or_wake");

    if (checkoutResult && !checkoutResult->isEmpty())
        return skip("leader_checkout_blocked");
    if (!checkoutResult && leaderIntegrationTeam(current.id)) {
        const auto result = prepareLeaderIntegrationCheckout(*it);
        if (result.value("error_code") == "team_checkout_preparing") {
            leaderCheckoutWaiters_[completed.id].append(
                {[this, completed, teamId, role, task](const QJsonObject& outcome) {
                     // Checkout readiness also releases waiting messages. Let them take the
                     // session before checking the original turn's fences one more time.
                     QTimer::singleShot(0, this, [this, completed, teamId, role, task, outcome] {
                         dispatchPostTurnCompaction(completed, teamId, role, task, &outcome);
                     });
                 },
                 {}});
            return;
        }
        if (!result.isEmpty())
            return skip("leader_checkout_blocked");
    }

    it->postTurnCompactionCursor = 0;
    it->idleCompactionDue = {};
    (void)startCompaction(*it, QStringLiteral("post_turn"));
    armIdleCompactionTimer();
}

void SessionHost::noteNativeCompaction(Session& session, const QString& turnId, bool legacy) {
    // It may be told after its turn completed, or while the next one runs, and may have dropped
    // the worktree notice either way: the next turn carries the whole notice again.
    session.toldContextKey.clear();
    session.turnContextKey.clear();
    if (turnId.isEmpty())
        return;
    if (session.stored.adapter == QStringLiteral("codex") &&
        (turnId == session.stored.turnId || turnId == session.completedTurnId)) {
        if (session.prefixCompactionTurn != turnId) {
            session.prefixCompactionTurn = turnId;
            session.prefixCompactionReports = 0;
        }
        // Legacy and modern reports represent one compaction when both arrive.
        const bool paired =
            legacy ? session.prefixCompactionReports < 0 : session.prefixCompactionReports > 0;
        session.prefixCompactionReports += legacy ? 1 : -1;
        if (!paired) {
            const auto target = repositoryPrefixTarget(session);
            if (const auto evidence = repositoryPrefixEvidence(target, {});
                evidence && evidence->window.thread == target.thread &&
                evidence->window.adapter == QStringLiteral("codex"))
                repositoryPrefixDelivery_.compacted(evidence->window);
        }
    }
    if (turnId == session.stored.turnId) {
        session.nativeCompactedThisTurn = true;
    } else if (turnId == session.completedTurnId && session.postTurnCompactionCursor > 0) {
        session.postTurnCompactionCursor = 0;
        session.idleCompactionDue = {};
    }
}

void SessionHost::armIdleCompactionTimer() {
    connect(&idleCompactionTimer_, &QTimer::timeout, this, &SessionHost::runDueIdleCompactions,
            Qt::UniqueConnection);
    QDateTime next;
    for (const Session& session : std::as_const(sessions_))
        if (session.idleCompactionDue.isValid() &&
            (!next.isValid() || session.idleCompactionDue < next))
            next = session.idleCompactionDue;
    if (!next.isValid()) {
        idleCompactionTimer_.stop();
        return;
    }
    idleCompactionTimer_.setSingleShot(true);
    idleCompactionTimer_.start(
        static_cast<int>(std::clamp<qint64>(clock_().msecsTo(next), 0, maximumTimerMs)));
}

void SessionHost::runDueIdleCompactions() {
    const QDateTime now = clock_();
    QStringList due;
    for (auto it = sessions_.cbegin(); it != sessions_.cend(); ++it)
        if (it->idleCompactionDue.isValid() && it->idleCompactionDue <= now)
            due.append(it.key());
    for (const QString& id : std::as_const(due)) {
        // A compaction started for another conversation can rehash sessions_.
        auto it = sessions_.find(id);
        if (it == sessions_.end() || !it->idleCompactionDue.isValid())
            continue;
        const QDateTime at = std::exchange(it->idleCompactionDue, QDateTime{});
        const QString task = std::exchange(it->idleCompactionReviewTask, {});
        const auto* team = teams_ ? teams_->teamOf(id) : nullptr;
        const QString currentTask = unfinishedReviewTask(team, it->stored);
        const QString role = team ? team->member(id)->role : QString{};
        if (task != currentTask || !idle_compaction::eligibleRole(role, !currentTask.isEmpty()))
            continue;
        const auto options = journal_->agentOptions();
        // A stopped Claude turn rests like a finished one.
        const bool rests = it->stored.state == QStringLiteral("ready") ||
                           (it->stored.adapter == QStringLiteral("claude") &&
                            it->stored.state == QStringLiteral("interrupted"));
        const bool idle = !it->startingTurn && rests && it->stored.archivedAt.isEmpty() &&
                          !hasLiveBackgroundTasks(*it) && it->postTurnCompactionCursor == 0 &&
                          it->handoffFrom.isEmpty() && it->contextResetNote.isEmpty() && options &&
                          options->idleCompaction;
        const QString refused =
            idle_compaction::refusal({.due = at,
                                      .now = now,
                                      .contextTokens = it->contextTokens,
                                      .idle = idle,
                                      .hasThread = !it->stored.threadId.isEmpty()});
        if (!refused.isEmpty()) {
            qInfo("Not compacting %s while idle: %s", qUtf8Printable(id), qUtf8Printable(refused));
            continue;
        }
        (void)startCompaction(*it, QStringLiteral("idle"));
    }
    armIdleCompactionTimer();
}

bool SessionHost::startCompaction(Session& session, const QString& source) {
    const QString sessionId = session.stored.id;
    // Claude runs its /compact command; Codex is asked for thread/compact/start instead.
    const QJsonObject result = requestCompaction(
        session, source, QUuid::createUuid().toString(QUuid::WithoutBraces),
        source == "post_turn"
            ? QStringLiteral("Compacting the context after the turn")
            : QStringLiteral("Compacting the context before the prompt cache expires"));
    if (result.value(QStringLiteral("ok")).toBool())
        return true;
    if (source == "post_turn")
        qInfo("post_turn_compaction_skipped reason=start_refused code=%s",
              qUtf8Printable(result.value("error_code").toString()));
    else
        qInfo("Not compacting %s (%s): %s", qUtf8Printable(sessionId), qUtf8Printable(source),
              qUtf8Printable(result.value(QStringLiteral("error_message")).toString()));
    return false;
}

QJsonObject SessionHost::requestCompaction(Session& session, const QString& source,
                                           const QString& messageId, const QString& text) {
    const QString sessionId = session.stored.id;
    session.compactionFromSeen = session.stored.lastSeenCursor >= session.stored.lastCursor;
    const QJsonObject request{
        {QStringLiteral("protocol_version"), protocol::currentVersion},
        {QStringLiteral("message_id"), messageId},
        {QStringLiteral("message_type"), QStringLiteral("session.start_turn")},
        {QStringLiteral("sent_at"), protocol::timestamp()},
        {QStringLiteral("session_id"), sessionId},
        {QStringLiteral("session_generation"), session.stored.generation},
        {QStringLiteral("payload"),
         QJsonObject{
             {QStringLiteral("prompt"), QStringLiteral("/compact")},
             {QStringLiteral("display_text"), text},
             {QStringLiteral("expected_context_revision"), session.stored.contextRevision}}}};
    const QJsonObject result = startTurn(request, true, {{QStringLiteral("compaction"), source}});
    if (auto it = sessions_.find(sessionId);
        it != sessions_.end() && !result.value(QStringLiteral("ok")).toBool())
        it->compactionFromSeen = false;
    return result;
}

QJsonObject SessionHost::agentOptions(const QString& type, const QJsonObject& payload) {
    const auto fail = [](const QString& code, const QString& text) {
        return QJsonObject{{"ok", false}, {"error_code", code}, {"error_message", text}};
    };
    auto current = journal_->agentOptions();
    if (!current)
        return fail("journal_error", journal_->errorString());
    if (type == QStringLiteral("agent.options.apply")) {
        const QJsonObject options = payload.value(QStringLiteral("options")).toObject();
        const QJsonValue expected = payload.value(QStringLiteral("expected_revision"));
        // A client that does not know the handover limit leaves it as it is.
        const bool limited = options.contains(QStringLiteral("handover_tokens"));
        const qint64 limit = limited
                                 ? options.value(QStringLiteral("handover_tokens")).toInteger(-1)
                                 : current->handoverTokens;
        if (payload.size() != 2 || options.size() != (limited ? 2 : 1) ||
            !options.value(QStringLiteral("idle_compaction")).isBool() || !expected.isDouble() ||
            (limit != 0 && (limit < 50000 || limit > 1000000)) || expected.toDouble(-1) < 0 ||
            expected.toDouble() >= 9007199254740991.0 ||
            expected.toDouble() != static_cast<double>(expected.toInteger(-1)))
            return fail("invalid_options", "Supply the agent options and their expected revision.");
        if (expected.toInteger() != current->revision)
            return fail("options_conflict", "Agent options changed; reload before saving.");
        const LocalJournal::AgentOptions proposed{
            .idleCompaction = options.value(QStringLiteral("idle_compaction")).toBool(),
            .handoverTokens = limit};
        if (!journal_->setAgentOptions(proposed, current->revision))
            return fail("journal_error", journal_->errorString());
        current = proposed;
        current->revision = expected.toInteger() + 1;
        // Turned off: nothing waits. Turned on: each conversation schedules at its next turn end.
        if (!current->idleCompaction) {
            for (Session& session : sessions_)
                session.idleCompactionDue = {};
            armIdleCompactionTimer();
        }
    } else if (type != QStringLiteral("agent.options.read") || !payload.isEmpty()) {
        return fail("invalid_request", "Unsupported agent options operation or parameters.");
    }
    return {{"ok", true},
            {"revision", current->revision},
            {"options", QJsonObject{{"idle_compaction", current->idleCompaction},
                                    {"handover_tokens", current->handoverTokens}}}};
}

} // namespace faifocode::daemon
