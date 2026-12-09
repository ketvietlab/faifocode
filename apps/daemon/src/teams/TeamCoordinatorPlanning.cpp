#include "teams/TeamCoordinator.h"

namespace faifocode::daemon::teams {

// Planning is the user's: the leader proposes the plan in its conversation, and the user
// decides when it is agreed. Only the user turns it on or off.
std::optional<TeamError> TeamCoordinator::changePlanning(Team& team, const QJsonObject& changes,
                                                         const QString& actor,
                                                         QList<Update>& updates) const {
    if (!changes.contains(QStringLiteral("planning")))
        return std::nullopt;
    const bool planning = changes.value(QStringLiteral("planning")).toBool();
    if (planning == team.planning)
        return std::nullopt;
    if (actorRole(team, actor) != QStringLiteral("user"))
        return TeamError{QStringLiteral("forbidden"),
                         QStringLiteral("Only the user starts or ends planning.")};
    team.planning = planning;
    updates.append(
        {.kind = planning ? QStringLiteral("planning_started") : QStringLiteral("planning_ended"),
         .text = planning
                     ? say(team.language, QT_TRANSLATE_NOOP("Team", "Planning with the leader."))
                     : say(team.language, QT_TRANSLATE_NOOP("Team", "Planning ended."))});
    return std::nullopt;
}

// The plan is agreed: the leader turns it into tasks now.
void TeamCoordinator::planningEnded(const qint64 teamId) {
    const Team* team = this->team(teamId);
    const Member* leader = team ? team->memberWithRole(role::leader) : nullptr;
    if (!leader || !team->leaderStarted)
        return;
    wake(*team, {.teamId = teamId,
                 .teamName = team->name,
                 .toSession = leader->sessionId,
                 .kind = QStringLiteral("team"),
                 .body = QStringLiteral(
                     "The user ended planning. Create the tasks you agreed on, one per "
                     "deliverable with its steps, criteria and lane (team_task_create), then "
                     "assign them (team_task_assign).")});
}

} // namespace faifocode::daemon::teams
