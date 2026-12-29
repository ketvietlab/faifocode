// T-1: a member woken by its team starts a fresh native context at a task boundary or past
// the team's turn threshold, or when the provider's cache has gone cold, so its context does
// not grow with every wake. ADR 0142: the context it leaves for another task is kept, and a
// return to that task resumes it while the same rules would not have ended it. A reviewer
// keeps one context per task it reviews, which only a change of provider ends.
#include "teams/TeamContextReset.h"
#include "teams/TeamCoordinator.h"
#include "teams/TeamRules.h"

#include <QLocale>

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

void TeamCoordinator::noteHandoffContext(const QString& sessionId, const qint64 turnSequence) {
    Team* team = mutableTeamOf(sessionId);
    const Member* member = team ? team->member(sessionId) : nullptr;
    if (!member || member->role == role::leader)
        return;
    // No task yet: the handoff may be the turn that assigns one while the member is still on
    // another. The next team turn names it (context_reset::decide).
    ContextMark next{.since = turnSequence};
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

void TeamCoordinator::noteProviderChange(const QString& sessionId) {
    Team* team = mutableTeamOf(sessionId);
    if (!team)
        return;
    const Team before = *team;
    if (commit(*team, before, QStringLiteral("daemon"), {}))
        qWarning("Unable to note the new provider of a member of team %lld.",
                 static_cast<long long>(before.id));
}

bool TeamCoordinator::managesContext(const QString& sessionId) const {
    const Team* team = teamOf(sessionId);
    const Member* member = team ? team->member(sessionId) : nullptr;
    return member && member->role != role::leader;
}

std::optional<TeamError> TeamCoordinator::changeContextReset(Team& team, const QJsonObject& changes,
                                                             QList<Update>& updates) {
    const Team before = team;
    if (changes.contains(QStringLiteral("context_reset")))
        if (auto invalid = rules::validContextReset(changes.value(QStringLiteral("context_reset")),
                                                    &team.contextReset))
            return invalid;
    if (auto invalid = rules::readContextLimits(changes, team))
        return invalid;
    QStringList said;
    QJsonObject data;
    const auto note = [&](const QString& what, const QString& key, const auto from, const auto to,
                          const auto& name) {
        data.insert(key.isEmpty() ? QStringLiteral("from") : key + QStringLiteral("_from"), from);
        data.insert(key.isEmpty() ? QStringLiteral("to") : key + QStringLiteral("_to"), to);
        if (from != to)
            said << QStringLiteral("%1 %2 → %3").arg(what, name(from), name(to));
    };
    const auto tokens = [](const int value) {
        return value == 0
                   ? QStringLiteral("Native")
                   : QStringLiteral("%1 tokens").arg(QLocale(QLocale::English).toString(value));
    };
    const auto counted = [](const QString& unit) {
        return [unit](const int value) {
            return value == 0 ? QStringLiteral("off") : QStringLiteral("%1 ").arg(value) + unit;
        };
    };
    note(QStringLiteral("reset rule"), {}, before.contextReset, team.contextReset,
         [](const QString& mode) { return mode; });
    note(QStringLiteral("leader"), QStringLiteral("leader_tokens"), before.leaderCompactTokens,
         team.leaderCompactTokens, tokens);
    // Said only when it changes: 0 is off, not the conversation's own limit.
    if (before.leaderHandoverTokens != team.leaderHandoverTokens)
        note(QStringLiteral("leader handover"), QStringLiteral("leader_handover_tokens"),
             before.leaderHandoverTokens, team.leaderHandoverTokens,
             [&](const int value) { return value == 0 ? QStringLiteral("off") : tokens(value); });
    note(QStringLiteral("developers"), QStringLiteral("tokens"), before.contextResetTokens,
         team.contextResetTokens, tokens);
    note(QStringLiteral("reviewers"), QStringLiteral("reviewer_tokens"),
         before.reviewerCompactTokens, team.reviewerCompactTokens, tokens);
    note(QStringLiteral("developers' turns"), QStringLiteral("turns"), before.contextResetTurns,
         team.contextResetTurns, counted(QStringLiteral("turns")));
    note(QStringLiteral("developers' rest"), QStringLiteral("idle_minutes"),
         before.contextResetIdleMinutes, team.contextResetIdleMinutes,
         counted(QStringLiteral("minutes")));
    if (!said.isEmpty())
        updates.append({.kind = QStringLiteral("context_reset"),
                        .text = QStringLiteral("Context limits: %1.").arg(said.join(u"; ")),
                        .taskId = {},
                        .actionable = false,
                        .data = data});
    return std::nullopt;
}

} // namespace faifocode::daemon::teams
