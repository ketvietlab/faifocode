// ADR 0139: an eligible resting conversation compacts its native context shortly
// before the provider's prompt cache expires. The policy is runtime/IdleCompaction; this file
// times it, checks the conversation when it is due and starts the compaction as a turn.
#include "protocol/DaemonProtocol.h"
#include "runtime/IdleCompaction.h"
#include "runtime/SessionHost.h"

#include <QUuid>

#include <algorithm>

namespace faifocode::daemon {
namespace {

// The longest the timer sleeps, so a clock that jumped (a resumed computer) is noticed.
constexpr qint64 maximumTimerMs = 10LL * 60 * 1000;

QString unfinishedReviewTask(const teams::Team* team, const StoredSession& session) {
    if (!team || team->member(session.id)->role != teams::role::reviewer ||
        session.threadId.isEmpty())
        return {};
    const auto context = team->contexts.constFind(session.id);
    if (context == team->contexts.cend() ||
        (!context->thread.isEmpty() && context->thread != session.threadId))
        return {};
    const auto* task = team->task(context->task);
    return task && task->state != teams::state::done ? task->id : QString{};
}

} // namespace

void SessionHost::scheduleIdleCompaction(Session& session) {
    // The end of a compaction schedules none: the context it left is small, or the provider
    // reported nothing about it, and a second compaction of the same history saves nothing.
    session.lastTurnCompacted = std::exchange(session.compactingIdle, false);
    if (session.lastTurnCompacted && std::exchange(session.compactionFromSeen, false) &&
        journal_->markSessionSeen(session.stored.id, session.stored.generation,
                                  session.stored.lastCursor))
        session.stored.lastSeenCursor = session.stored.lastCursor;
    const auto options = journal_->agentOptions();
    const auto* team = teams_ ? teams_->teamOf(session.stored.id) : nullptr;
    session.idleCompactionReviewTask = unfinishedReviewTask(team, session.stored);
    const auto due = idle_compaction::dueAt(
        {.provider = session.stored.adapter,
         .role = team ? team->member(session.stored.id)->role : QString{},
         .cacheTtl = session.cacheTtl,
         .lastTurnEnded = session.lastTurnEnded,
         .lastTurnCompacted = session.lastTurnCompacted,
         .enabled = options && options->idleCompaction,
         .unfinishedReviewTask = !session.idleCompactionReviewTask.isEmpty()});
    session.idleCompactionDue = due.value_or(QDateTime{});
    armIdleCompactionTimer();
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
        const bool idle = !it->startingTurn && it->stored.state == QStringLiteral("ready") &&
                          it->stored.archivedAt.isEmpty() && !hasLiveBackgroundTasks(*it) &&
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
        (void)startIdleCompaction(*it);
    }
    armIdleCompactionTimer();
}

bool SessionHost::startIdleCompaction(Session& session) {
    const QString sessionId = session.stored.id;
    session.compactionFromSeen = session.stored.lastSeenCursor >= session.stored.lastCursor;
    const QJsonObject request{
        {QStringLiteral("protocol_version"), protocol::currentVersion},
        {QStringLiteral("message_id"), QUuid::createUuid().toString(QUuid::WithoutBraces)},
        {QStringLiteral("message_type"), QStringLiteral("session.start_turn")},
        {QStringLiteral("sent_at"), protocol::timestamp()},
        {QStringLiteral("session_id"), sessionId},
        {QStringLiteral("session_generation"), session.stored.generation},
        // Claude runs its /compact command; Codex is asked for thread/compact/start instead.
        {QStringLiteral("payload"),
         QJsonObject{
             {QStringLiteral("prompt"), QStringLiteral("/compact")},
             {QStringLiteral("display_text"),
              QStringLiteral("Compacting the context before the prompt cache expires")},
             {QStringLiteral("expected_context_revision"), session.stored.contextRevision}}}};
    const QJsonObject result =
        startTurn(request, true, {{QStringLiteral("compaction"), QStringLiteral("idle")}});
    if (result.value(QStringLiteral("ok")).toBool())
        return true;
    qInfo("Not compacting %s while idle: %s", qUtf8Printable(sessionId),
          qUtf8Printable(result.value(QStringLiteral("error_message")).toString()));
    if (auto it = sessions_.find(sessionId); it != sessions_.end())
        it->compactingIdle = false;
    return false;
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
        if (payload.size() != 2 || options.size() != 1 ||
            !options.value(QStringLiteral("idle_compaction")).isBool() || !expected.isDouble() ||
            expected.toDouble(-1) < 0 || expected.toDouble() >= 9007199254740991.0 ||
            expected.toDouble() != static_cast<double>(expected.toInteger(-1)))
            return fail("invalid_options", "Supply the agent options and their expected revision.");
        if (expected.toInteger() != current->revision)
            return fail("options_conflict", "Agent options changed; reload before saving.");
        const LocalJournal::AgentOptions proposed{
            .idleCompaction = options.value(QStringLiteral("idle_compaction")).toBool()};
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
            {"options", QJsonObject{{"idle_compaction", current->idleCompaction}}}};
}

} // namespace faifocode::daemon
