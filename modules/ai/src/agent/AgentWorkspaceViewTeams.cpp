// #467, #468: what the Agent Workspace asks of the conversation's team.
#include "agent/AgentWorkspaceView.h"

namespace faifocode {

void AgentWorkspaceView::requestTeamTask(const QString& teamName, const QString& taskId) {
    if (localActionRefused())
        return;
    QString teamId;
    for (const QVariant& value : conversations_) {
        const QVariantMap conversation = value.toMap();
        if (conversation.value(QStringLiteral("active")).toBool())
            teamId = teamRoles_.value(conversation.value(QStringLiteral("sessionId")).toString())
                         .toMap()
                         .value(QStringLiteral("team_id"))
                         .toString();
    }
    for (auto it = teamRoles_.cbegin(); teamId.isEmpty() && it != teamRoles_.cend(); ++it)
        if (it.value().toMap().value(QStringLiteral("team_name")).toString() == teamName)
            teamId = it.value().toMap().value(QStringLiteral("team_id")).toString();
    if (!teamId.isEmpty() && !taskId.isEmpty())
        emit teamTaskRequested(teamId, taskId);
}

void AgentWorkspaceView::readTeamHandover(const int round) {
    for (const QVariant& value : std::as_const(conversations_)) {
        const QVariantMap conversation = value.toMap();
        if (!conversation.value(QStringLiteral("active")).toBool())
            continue;
        const QString teamId =
            teamRoles_.value(conversation.value(QStringLiteral("sessionId")).toString())
                .toMap()
                .value(QStringLiteral("team_id"))
                .toString();
        if (!teamId.isEmpty())
            emit teamHandoverRequested(teamId, round);
    }
}

void AgentWorkspaceView::requestOwnerPlanning(const QString& action, const QString& teamId,
                                              const QString& roundId, const qint64 revision,
                                              const QString& taskId) {
    if (!localActionRefused())
        emit ownerPlanningRequested(action, teamId, roundId, revision, taskId);
}

void AgentWorkspaceView::requestLeaderUpdates(const QString& teamId) {
    if (!localActionRefused())
        emit leaderUpdatesRequested(teamId);
}

} // namespace faifocode
