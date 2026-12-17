// T-1: a member woken by its team starts a fresh native context at a task boundary or past
// the team's turn threshold, or when the provider's cache has gone cold, so its context does
// not grow with every wake. ADR 0142: the context it leaves for another task is kept, and a
// return to that task resumes it while the same rules would not have ended it. A reviewer
// keeps one context per task it reviews, which only a change of provider ends.
#include "teams/TeamContextReset.h"
#include "teams/TeamCoordinator.h"
#include "teams/TeamRules.h"

namespace faifocode::daemon::teams {

std::optional<TeamCoordinator::ContextResetPlan>
TeamCoordinator::planContextReset(const QString& sessionId, const QString& taskHint,
                                  const QString& thread, const qint64 turnSequence,
                                  const context_reset::ThreadActivity& activity,
                                  const QString& adapter) {
    Team* team = mutableTeamOf(sessionId);
    const Member* member = team ? team->member(sessionId) : nullptr;
    // The leader is never reset and keeps no context mark (ADR 0114 §11 as amended).
    if (!member || member->role == role::leader)
        return std::nullopt;
    const QString task = context_reset::memberTask(*team, *member, taskHint);
    std::optional<ContextMark> mark;
    if (const auto it = team->contexts.constFind(sessionId); it != team->contexts.cend())
        mark = *it;
    const std::optional<ContextMark> was = mark;
    const QString reason =
        context_reset::decide(*team, *member, mark, task, thread, turnSequence, activity);
    if (!reason.isEmpty()) {
        ContextResetPlan plan{
            .reason = reason,
            .task = task,
            .briefing = context_reset::briefing(*team, *member, task),
            .resume = std::nullopt,
            .next = {.task = task, .thread = {}, .since = turnSequence, .parked = mark->parked}};
        QHash<QString, ParkedContext>& parked = plan.next.parked;
        // ADR 0142: the context left for another task is kept for a return to it.
        if (reason == context_reset::taskChanged && !mark->task.isEmpty() && !thread.isEmpty() &&
            !adapter.isEmpty())
            parked.insert(mark->task, {.adapter = adapter,
                                       .thread = thread,
                                       .turns = turnSequence - mark->since,
                                       .lastTurnEnded = activity.lastTurnEnded,
                                       .contextTokens = activity.contextTokens});
        context_reset::keepParked(*team, *member, parked);
        if (const auto kept = parked.constFind(task); kept != parked.cend()) {
            if (reason == context_reset::taskChanged &&
                context_reset::resumable(*team, *member, *kept, adapter, activity.now)) {
                plan.reason = context_reset::taskReturned;
                plan.briefing = context_reset::resumeNote(*team, *member, task);
                plan.resume = *kept;
                plan.next.thread = kept->thread;
                plan.next.since = turnSequence - kept->turns;
            }
            // Resumed, or past resuming: either way the task's context is the current one.
            parked.remove(task);
        }
        return plan;
    }
    if (mark && mark != was) {
        const Team before = *team;
        team->contexts.insert(sessionId, *mark);
        if (commit(*team, before, QStringLiteral("daemon"), {}))
            qWarning("Unable to store the context of a member of team %lld.",
                     static_cast<long long>(before.id));
    }
    return std::nullopt;
}

void TeamCoordinator::noteContextReset(const QString& sessionId, const ContextResetPlan& plan) {
    Team* team = mutableTeamOf(sessionId);
    const Member* member = team ? team->member(sessionId) : nullptr;
    if (!member || member->role == role::leader)
        return;
    const Team before = *team;
    team->contexts.insert(sessionId, plan.next);
    if (commit(*team, before, QStringLiteral("daemon"), {}))
        qWarning("Unable to store the fresh context of a member of team %lld.",
                 static_cast<long long>(before.id));
}

void TeamCoordinator::noteHandoffContext(const QString& sessionId, const QString& taskHint,
                                         const qint64 turnSequence) {
    Team* team = mutableTeamOf(sessionId);
    const Member* member = team ? team->member(sessionId) : nullptr;
    if (!member || member->role == role::leader)
        return;
    ContextMark next{.task = context_reset::memberTask(*team, *member, taskHint),
                     .thread = {},
                     .since = turnSequence};
    // Contexts parked for other tasks stay: their provider decides whether one resumes.
    if (const auto it = team->contexts.constFind(sessionId); it != team->contexts.cend())
        next.parked = it->parked;
    if (const auto it = team->contexts.constFind(sessionId);
        it != team->contexts.cend() && *it == next)
        return;
    const Team before = *team;
    team->contexts.insert(sessionId, next);
    if (commit(*team, before, QStringLiteral("daemon"), {}))
        qWarning("Unable to store the context of a member of team %lld.",
                 static_cast<long long>(before.id));
}

bool TeamCoordinator::managesContext(const QString& sessionId) const {
    const Team* team = teamOf(sessionId);
    const Member* member = team ? team->member(sessionId) : nullptr;
    return member && member->role != role::leader;
}

std::optional<TeamError> TeamCoordinator::changeContextReset(Team& team, const QJsonObject& changes,
                                                             QList<Update>& updates) {
    QString mode = team.contextReset;
    int turns = team.contextResetTurns;
    int tokens = team.contextResetTokens;
    int idleMinutes = team.contextResetIdleMinutes;
    if (changes.contains(QStringLiteral("context_reset")))
        if (auto invalid =
                rules::validContextReset(changes.value(QStringLiteral("context_reset")), &mode))
            return invalid;
    if (changes.contains(QStringLiteral("context_reset_turns")))
        if (auto invalid = rules::validContextResetTurns(
                changes.value(QStringLiteral("context_reset_turns")), &turns))
            return invalid;
    if (changes.contains(QStringLiteral("context_reset_idle_minutes")))
        if (auto invalid = rules::validContextResetIdleMinutes(
                changes.value(QStringLiteral("context_reset_idle_minutes")), &idleMinutes))
            return invalid;
    if (changes.contains(QStringLiteral("context_reset_tokens"))) {
        tokens = changes.value(QStringLiteral("context_reset_tokens")).toInt(-1);
        if (tokens < 0 || tokens > context_reset::maximumContextTokens)
            return TeamError{
                QStringLiteral("invalid_payload"),
                QStringLiteral("Context reset tokens must be a whole number from 0 to %1.")
                    .arg(context_reset::maximumContextTokens)};
    }
    if (mode == team.contextReset && turns == team.contextResetTurns &&
        idleMinutes == team.contextResetIdleMinutes && tokens == team.contextResetTokens)
        return std::nullopt;
    updates.append(
        {.kind = QStringLiteral("context_reset"),
         .text = (turns > 0
                      ? QStringLiteral("Context reset: %1, threshold %2 turns").arg(mode).arg(turns)
                      : QStringLiteral("Context reset: %1, no turn threshold").arg(mode)) +
                 (idleMinutes > 0 ? QStringLiteral(", cold cache after %1 minutes").arg(idleMinutes)
                                  : QStringLiteral(", no cold cache reset")) +
                 (tokens > 0 ? QStringLiteral(", size threshold %1 tokens.").arg(tokens)
                             : QStringLiteral(", no size threshold.")),
         .taskId = {},
         .actionable = false,
         .data = {{QStringLiteral("from"), team.contextReset},
                  {QStringLiteral("to"), mode},
                  {QStringLiteral("turns_from"), team.contextResetTurns},
                  {QStringLiteral("turns_to"), turns},
                  {QStringLiteral("idle_minutes_from"), team.contextResetIdleMinutes},
                  {QStringLiteral("idle_minutes_to"), idleMinutes},
                  {QStringLiteral("tokens_from"), team.contextResetTokens},
                  {QStringLiteral("tokens_to"), tokens}}});
    team.contextReset = mode;
    team.contextResetTurns = turns;
    team.contextResetTokens = tokens;
    team.contextResetIdleMinutes = idleMinutes;
    return std::nullopt;
}

} // namespace faifocode::daemon::teams
