// T-1: how a conversation leaves its native thread. A provider handoff and a team's context
// reset of the same provider take the same path: the transcript is written, the old thread is
// kept for scoped deletion, and the next turn starts a fresh thread pointed at the transcript.
// ADR 0142: a team member returning to a task instead resumes the thread it left for it.
#include "runtime/ProviderHandoff.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"

#include <QJsonDocument>

namespace faifocode::daemon {

bool SessionHost::journalContextTransition(Session& session, const QString& type,
                                           const QJsonObject& payload, QString* error) {
    if (!session.deferredJournal.isEmpty()) {
        *error = QStringLiteral("The local journal has events awaiting recovery.");
        return false;
    }
    // The caller rolls back the native-thread selection on failure. A deferred replay
    // would commit an event for a transition that no longer exists.
    return flushDelta(session, error) && journalEvent(session, type, payload, error);
}

std::optional<SessionHost::FreshContextUndo>
SessionHost::startFreshContext(Session& session, const QString& adapter, QString* transcript,
                               QString* error, bool boundedBriefingOnly) {
    const QString sessionId = session.stored.id;
    FreshContextUndo undo{.adapter = session.stored.adapter,
                          .threadId = session.stored.threadId,
                          .providerThreads = session.stored.providerThreads,
                          .attachedToProvider = session.attachedToProvider,
                          .lastTurnEnded = session.lastTurnEnded,
                          .contextTokens = session.contextTokens};
    QJsonObject threads = QJsonDocument::fromJson(session.stored.providerThreads.toUtf8()).object();
    provider_handoff::rememberThread(threads, undo.adapter, undo.threadId);
    if (!boundedBriefingOnly) {
        const auto written = writeContextTranscript(session, error);
        if (!written)
            return std::nullopt;
        *transcript = *written;
    }
    if (!undo.threadId.isEmpty())
        sessionsByThread_.remove(undo.threadId);
    session.stored.adapter = adapter;
    session.stored.threadId.clear();
    session.stored.providerThreads =
        QString::fromUtf8(QJsonDocument(threads).toJson(QJsonDocument::Compact));
    session.attachedToProvider = false;
    session.postTurnCompactionCursor = 0;
    // The fresh thread has no history yet: nothing is cold about it.
    session.lastTurnEnded = {};
    session.contextTokens = -1;
    session.threadActivityRestored = true;
    return undo;
}

std::optional<QString> SessionHost::writeContextTranscript(const Session& session, QString* error) {
    const QString sessionId = session.stored.id;
    if (const auto restricted = checkRepositoryTransfer(session.stored); !restricted.isEmpty()) {
        if (error)
            *error = restricted;
        return std::nullopt;
    }
    const QJsonArray events =
        provider_handoff::journalEvents(*journal_, sessionId, session.stored.generation);
    // A team refresh closed all there was: the new thread is told of no transcript.
    if (events.isEmpty())
        return QString{};
    const QString path = provider_handoff::writeTranscript(
        handoffDirectory(sessionId),
        provider_handoff::renderTranscript(
            events, [this](const QJsonObject& image) { return mediaStore_.path(image); }),
        error);
    if (path.isEmpty())
        return std::nullopt;
    return path;
}

SessionHost::FreshContextUndo SessionHost::resumeContext(Session& session, const QString& thread,
                                                         const QDateTime& lastTurnEnded,
                                                         const qint64 contextTokens) {
    FreshContextUndo undo{.adapter = session.stored.adapter,
                          .threadId = session.stored.threadId,
                          .providerThreads = session.stored.providerThreads,
                          .attachedToProvider = session.attachedToProvider,
                          .lastTurnEnded = session.lastTurnEnded,
                          .contextTokens = session.contextTokens};
    // Both threads stay listed for scoped deletion: the one left now, and the one resumed,
    // which a fresh context or an earlier switch retired.
    QJsonObject threads = QJsonDocument::fromJson(session.stored.providerThreads.toUtf8()).object();
    provider_handoff::rememberThread(threads, undo.adapter, undo.threadId);
    if (!undo.threadId.isEmpty())
        sessionsByThread_.remove(undo.threadId);
    session.stored.threadId = thread;
    session.stored.providerThreads =
        QString::fromUtf8(QJsonDocument(threads).toJson(QJsonDocument::Compact));
    sessionsByThread_.insert(thread, session.stored.id);
    session.attachedToProvider = false;
    session.postTurnCompactionCursor = 0;
    session.lastTurnEnded = lastTurnEnded;
    session.contextTokens = contextTokens;
    session.threadActivityRestored = true;
    return undo;
}

void SessionHost::undoFreshContext(Session& session, const FreshContextUndo& undo) {
    session.stored.adapter = undo.adapter;
    session.stored.threadId = undo.threadId;
    session.stored.providerThreads = undo.providerThreads;
    session.attachedToProvider = undo.attachedToProvider;
    session.lastTurnEnded = undo.lastTurnEnded;
    session.contextTokens = undo.contextTokens;
    if (!undo.threadId.isEmpty())
        sessionsByThread_.insert(undo.threadId, session.stored.id);
}

QString SessionHost::takeTeamWakeTask(const QString& sessionId, const QJsonObject& agentOrigin) {
    QString task;
    for (const QJsonValue& entry : agentOrigin.value(QStringLiteral("agent_messages")).toArray()) {
        const auto id = entry.toObject().value(QStringLiteral("message_id")).toString();
        const auto hint = teamWakeTasks_.constFind(id);
        if (hint == teamWakeTasks_.cend() || hint->sessionId != sessionId) {
            if (const auto pending = teams_->planningAssignmentTask(sessionId, id);
                !pending.isEmpty())
                task = pending;
            continue;
        }
        task = hint->taskId;
        teamWakeTasks_.erase(hint);
    }
    // A message a user's turn took, or one that failed or expired, is not waiting any more.
    teamWakeTasks_.removeIf([&](const auto& entry) {
        if (entry.value().sessionId != sessionId)
            return false;
        const auto message = journal_->agentMessage(entry.key());
        return !message || (message->state != QStringLiteral("queued") &&
                            message->state != QStringLiteral("held") &&
                            message->state != QStringLiteral("releasing"));
    });
    return task;
}

void SessionHost::forgetTeamWakeTasks(const QJsonObject& agentOrigin) {
    for (const QJsonValue& entry : agentOrigin.value(QStringLiteral("agent_messages")).toArray())
        teamWakeTasks_.remove(entry.toObject().value(QStringLiteral("message_id")).toString());
}

void SessionHost::restoreThreadActivity(Session& session) {
    if (session.threadActivityRestored)
        return;
    session.threadActivityRestored = true;
    // What this daemon saw itself is newer than anything the journal can add.
    if (session.lastTurnEnded.isValid() && session.contextTokens >= 0)
        return;
    const auto stored = journal_->threadActivity(session.stored.id, session.stored.generation);
    if (!session.lastTurnEnded.isValid())
        session.lastTurnEnded = QDateTime::fromString(stored.lastTurnEndedAt, Qt::ISODateWithMs);
    if (session.contextTokens < 0)
        session.contextTokens = stored.contextTokens;
}

QString SessionHost::resetTeamContext(Session& session, const QString& hint) {
    const QString sessionId = session.stored.id;
    if (!teams_)
        return {};
    restoreThreadActivity(session);
    const auto plan = teams_->planContextReset(sessionId, hint, session.stored.threadId,
                                               session.stored.currentTurnSequence,
                                               {.lastTurnEnded = session.lastTurnEnded,
                                                .contextTokens = session.contextTokens,
                                                .now = clock_()},
                                               session.stored.adapter);
    if (!plan)
        return {};
    QString failure;
    const auto transferRefusal = checkRepositoryTransfer(session.stored);
    if (plan->resume) {
        auto target = repositoryPrefixTarget(session);
        target.thread = plan->resume->thread;
        if (const auto refusal = repositoryPrefixDelivery_.checkHistory(
                target, repositoryPrefixEvidence(target, {}));
            !refusal.isEmpty())
            return refusal;
        const auto undo = resumeContext(session, plan->resume->thread, plan->resume->lastTurnEnded,
                                        plan->resume->contextTokens);
        if (!journalContextTransition(session, QStringLiteral("session.context_resumed"),
                                      {{QStringLiteral("reason"), plan->reason},
                                       {QStringLiteral("provider"), session.stored.adapter},
                                       {QStringLiteral("task_id"), plan->task}},
                                      &failure)) {
            sessionsByThread_.remove(plan->resume->thread);
            undoFreshContext(session, undo);
            qWarning("Keeping the context of %s: %s", qUtf8Printable(sessionId),
                     qUtf8Printable(failure));
            return transferRefusal;
        }
        session.contextResetNote = plan->briefing;
        teams_->noteContextReset(sessionId, *plan);
        return {};
    }
    // The coordinator's fresh-task briefing is sufficient without a journal pointer.
    // Other resets require continuity and are refused when that history is restricted.
    const bool briefingOnly = !transferRefusal.isEmpty() && !plan->briefing.isEmpty();
    if (!briefingOnly && !transferRefusal.isEmpty())
        return transferRefusal;
    QString transcript;
    const auto undo =
        startFreshContext(session, session.stored.adapter, &transcript, &failure, briefingOnly);
    if (!undo) {
        qWarning("Keeping the context of %s: %s", qUtf8Printable(sessionId),
                 qUtf8Printable(failure));
        return transferRefusal;
    }
    if (!journalContextTransition(session, QStringLiteral("session.context_reset"),
                                  {{QStringLiteral("reason"), plan->reason},
                                   {QStringLiteral("provider"), session.stored.adapter},
                                   {QStringLiteral("task_id"), plan->task}},
                                  &failure)) {
        undoFreshContext(session, *undo);
        qWarning("Keeping the context of %s: %s", qUtf8Printable(sessionId),
                 qUtf8Printable(failure));
        return transferRefusal;
    }
    session.contextResetNote = provider_handoff::contextResetNote(transcript) + plan->briefing;
    teams_->noteContextReset(sessionId, *plan);
    return {};
}

bool SessionHost::resumesInAnotherWorktree(const QString& adapter) {
    return adapter == QStringLiteral("codex") || adapter == QStringLiteral("claude");
}

void SessionHost::startContextInWorktree(Session& session) {
    if (session.stored.threadId.isEmpty())
        return;
    const QString sessionId = session.stored.id;
    QString transcript;
    QString failure;
    const auto undo = startFreshContext(session, session.stored.adapter, &transcript, &failure);
    if (!undo) {
        qWarning("Keeping the context of %s: %s", qUtf8Printable(sessionId),
                 qUtf8Printable(failure));
        return;
    }
    // Stored at once: a restart before the next turn must not load the thread left behind.
    if (!journalContextTransition(session, QStringLiteral("session.context_reset"),
                                  {{QStringLiteral("reason"), QStringLiteral("worktree_changed")},
                                   {QStringLiteral("provider"), session.stored.adapter}},
                                  &failure) ||
        !journal_->upsertSession(session.stored)) {
        undoFreshContext(session, *undo);
        qWarning("Keeping the context of %s: %s", qUtf8Printable(sessionId),
                 qUtf8Printable(failure));
        return;
    }
    session.contextResetNote = provider_handoff::contextResetNote(transcript);
}

} // namespace faifocode::daemon
