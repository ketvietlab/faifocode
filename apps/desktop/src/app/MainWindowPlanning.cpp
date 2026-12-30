// SPDX-License-Identifier: MPL-2.0
#include "app/MainWindow.h"
#include "app/WorkbenchHost.h"

#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoTextArea.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDirectory.h"

#include <QPointer>
#include <QStatusBar>
#include <QTextEdit>
#include <QUuid>

namespace faifocode {

void MainWindow::actOnOwnerPlanning(const QString& action, const QString& teamId,
                                    const QString& roundId, const qint64 revision,
                                    const QString& taskId) {
    if (!teams_ || !teams_->isAvailable() || !teams_->planningSupported() || !agentWorkspace_ ||
        !agentManager_)
        return;
    const auto activePath = agentWorkspace_->activePath();
    const auto conversation = agentManager_->activeConversationId(activePath);
    const auto sessionId = conversationSessionId(activePath, conversation);
    const auto team = teams_->team(teamId);
    if (!team || sessionId.isEmpty() ||
        TeamDirectory::member(*team, sessionId).value("role") != "leader")
        return;
    const auto round = team->value("planning_round").toObject();
    if (round.value("id") != roundId || round.value("revision").toInteger(-1) != revision ||
        round.value("commit").toString().isEmpty()) {
        statusBar()->showMessage(tr("The plan changed. Use the current revision in chat."), 5000);
        return;
    }
    QJsonObject payload{
        {"team_id", teamId}, {"round_id", roundId}, {"expected_revision", revision}};
    const QPointer<MainWindow> alive(this);
    if (action == "open") {
        teams_->commands()->send(
            TeamCommands::key(teamId, "planning-open"), "agentPlanningOpen",
            "team.planning.artifact.get", payload,
            [alive, activePath, conversation, revision](const QJsonObject& result,
                                                        const QString& error) {
                if (!alive || alive->agentWorkspace_->activePath() != activePath ||
                    alive->agentManager_->activeConversationId(activePath) != conversation)
                    return;
                if (!error.isEmpty()) {
                    alive->statusBar()->showMessage(error, 7000);
                    return;
                }
                alive->ask([alive, result, revision] {
                    auto* dialog = new faifo::Dialog(alive->tr("Plan · Revision %1").arg(revision),
                                                     alive->host_->dialogParent());
                    dialog->setObjectName("agentPlanningPreview");
                    dialog->setCardWidth(690);
                    auto* preview = new faifo::TextArea;
                    preview->editor()->setReadOnly(true);
                    preview->editor()->setPlainText(result.value("markdown").toString());
                    dialog->setBody(preview);
                    auto* close =
                        dialog->addButton(alive->tr("Close"), faifo::ButtonVariant::Secondary);
                    connect(close, &faifo::Button::clicked, dialog, &faifo::Dialog::reject);
                    connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
                    dialog->open();
                });
            });
        return;
    }
    const auto state = round.value("state").toString();
    const bool locked = round.value("scope_locked").toBool();
    QString operation;
    if (action == "finalize" && locked &&
        (state == "approved" || state == "merge_failed" ||
         (state == "merging" && round.value("merge_recovery_available").toBool())) &&
        round.value("merge_block").toObject().value("host_state") != "merged") {
        operation = "team.planning.merge";
    } else if (state == "waiting_owner" && !locked && action == "lock") {
        operation = "team.planning.scope";
        payload.insert("approved", true);
    } else if (state == "waiting_owner" && !locked && (action == "keep" || action == "apply") &&
               round.value("impacts").toObject().value(taskId) == "pending") {
        operation = "team.planning.impact";
        payload.insert("task_id", taskId);
        payload.insert("decision", action);
    } else {
        return;
    }
    payload.insert("request_id", QUuid::createUuid().toString(QUuid::WithoutBraces));
    teams_->commands()->send(TeamCommands::key(teamId, "planning-action"), "agentPlanningActions",
                             operation, payload, [alive](const QJsonObject&, const QString& error) {
                                 if (alive && !error.isEmpty())
                                     alive->statusBar()->showMessage(error, 7000);
                             });
}

} // namespace faifocode
