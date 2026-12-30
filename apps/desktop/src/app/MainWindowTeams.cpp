// ADR 0114 (#464): teams in the sidebar. The daemon owns each team; the window shows its
// folder, offers its menus and sends what the user chose back as team requests.
#include "DaemonClient.h"
#include "FaifoDialog.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "app/AgentWorktreeDialog.h"
#include "app/MainWindow.h"
#include "app/WorkbenchHost.h"
#include "git/GitChangesPanel.h"
#include "teams/TeamCommands.h"
#include "teams/TeamContextLimits.h"
#include "teams/TeamDialogs.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamLeaderUpdates.h"
#include "teams/TeamMenus.h"
#include "teams/TeamModels.h"
#include "teams/TeamPage.h"
#include "teams/TeamProviderDialog.h"
#include "teams/TeamSettingsMenu.h"
#include "terminal/TerminalPanel.h"
#include "workspace/ActivityBar.h"
#include "workspace/ExplorerPanel.h"

#include <QAction>
#include <QCursor>
#include <QJsonArray>
#include <QMenu>
#include <QPointer>
#include <QSplitter>
#include <QStatusBar>

#include <algorithm>

namespace faifocode {

void MainWindow::setupTeams() {
    teams_ = new TeamDirectory(this);
    // ADR 0144: the teams of the daemon this window belongs to, never another machine's.
    if (machine_.isRemote())
        teams_->setMachine(machine_.id, machine_.name);
    const QPointer<remote::DaemonClient> daemon(windowDaemon());
    if (!daemon)
        return;
    // A machine's connection outlives its window (ADR 0144), so an answer that arrives after the
    // window closed is dropped: whoever asked is gone.
    const QPointer<MainWindow> window(this);
    teams_->setTransport([window, daemon](const QString& type, const QJsonObject& payload,
                                          TeamDirectory::Reply reply) {
        // The client would keep the request and send it once the machine is back, long after the
        // user was told that its teams are read-only.
        if (!daemon || !window || (window->machine_.isRemote() && !daemon->isReady())) {
            if (reply && window)
                reply({}, tr("%1 is not connected.").arg(window->machine_.name));
            return;
        }
        daemon->call(
            type, payload, {}, -1,
            [window, reply = std::move(reply)](const QJsonObject& result, const QString& error) {
                if (window && reply)
                    reply(result, error);
            });
    });
    // The daemon reports its disconnect while the window is torn down; the list may be gone.
    const QPointer<SidebarRepositoryList> list(sidebarList());
    const auto update = [this, daemon, list] {
        if (!list || !daemon)
            return;
        // A daemon that went away keeps its teams, stale, so the sidebar does not scatter a
        // team's members as loose conversations while it reconnects (ADR 0115).
        if (!daemon->isReady()) {
            teams_->setDisconnected();
        } else {
            teams_->setPlanningSupported(daemon->hasFeature(QStringLiteral("teams.planning/1")));
            teams_->setPlanDocumentSupported(daemon->hasFeature("teams.plan_document/1"));
            teams_->setPlanPullRequestSupported(daemon->hasFeature("teams.planning_pr/1"));
            teams_->setPlanningSddSupported(daemon->hasFeature("teams.planning_sdd/1"));
            teams_->setSddFollowUpSupported(daemon->hasFeature("teams.sdd_follow_up/1"));
            teams_->setPlanningSddV2Supported(daemon->hasFeature("teams.planning_sdd/2"));
            teams_->setPlanningViewSupported(daemon->hasFeature("teams.planning_view/1"));
            teams_->setRefreshSupported(daemon->hasFeature(QStringLiteral("teams.refresh/1")));
            teams_->setRefreshDraftSupported(
                daemon->hasFeature(QStringLiteral("teams.refresh_handover/1")));
            teams_->setRefreshWorktreesSupported(
                daemon->hasFeature(QStringLiteral("teams.refresh_worktrees/1")));
            teams_->setLeaderHandoverSupported(
                daemon->hasFeature(QStringLiteral("teams.leader_handover/1")));
            teams_->setConversationDeletionSupported(
                daemon->hasFeature(QStringLiteral("teams.delete_conversations/1")));
            teams_->setWorktreeChoiceSupported(
                daemon->hasFeature(QStringLiteral("teams.delete_worktrees/1")));
            teams_->setCleanupAvailable(daemon->hasFeature(QStringLiteral("teams.cleanup/1")));
            teams_->setContextLimitsSupported(
                daemon->hasFeature(QStringLiteral("teams.context_limits/1")));
            teams_->setHandoverLimitSupported(
                daemon->hasFeature(QStringLiteral("teams.leader_handover_limit/1")));
            teams_->setLeaderAfterPlanningSupported(
                daemon->hasFeature(QStringLiteral("teams.leader_limit_after_planning/1")));
            teams_->setReviewUnlimitedSupported(
                daemon->hasFeature(QStringLiteral("teams.review_unlimited/1")));
            teams_->setAvailable(daemon->hasFeature(QStringLiteral("teams/1")));
        }
        const bool reconnecting =
            !daemon->isReady() && daemon->hasFeature(QStringLiteral("teams/1"));
        list->setTeamsAvailable(teams_->isAvailable(), reconnecting,
                                teams_->onMachine() ? teams_->unavailableReason() : QString{});
        scheduleSidebarRefresh();
    };
    connect(daemon, &remote::DaemonClient::readyChanged, list, update);
    connect(daemon, &remote::DaemonClient::teamEventReceived, teams_, &TeamDirectory::applyEvent);
    connect(teams_, &TeamDirectory::changed, this, [this] { scheduleSidebarRefresh(); });
    connect(teams_, &TeamDirectory::planningSupportChanged, this, &MainWindow::updateTeamRoles);
    connect(teams_, &TeamDirectory::leaderHandoverFailed, this,
            [this](const QString& team, const QString& reason) {
                statusBar()->showMessage(tr("%1's leader kept its context: %2").arg(team, reason),
                                         15000);
            });
    connect(teams_, &TeamDirectory::contextLimitsSupportChanged, this,
            &MainWindow::updateTeamRoles);
    connect(teams_->commands(), &TeamCommands::pendingChanged, this, [this](const QString& key) {
        if (key.endsWith("/planning-action") || key.endsWith("/planning-open"))
            updateTeamRoles();
    });
    // Each opens something of this machine, so its workbench comes forward first.
    connect(list, &SidebarRepositoryList::teamRequested, this, [this](const QString& team) {
        bringToFront();
        openTeam(team);
    });
    connect(list, &SidebarRepositoryList::teamMenuRequested, this, [this](const QString& team) {
        bringToFront();
        showTeamMenu(team);
    });
    connect(list, &SidebarRepositoryList::teamAddMemberRequested, this,
            [this](const QString& team) {
                bringToFront();
                showAddTeamMemberDialog(team);
            });
    connect(list, &SidebarRepositoryList::teamJoinRequested, this,
            [this](const QString& team, const QString& session) {
                bringToFront();
                joinTeam(team, session);
            });
    connect(list, &SidebarRepositoryList::newTeamRequested, this,
            [this](const QString& repository) {
                bringToFront();
                showNewTeamDialog(repository);
            });
    update();
}

// T-59: an agent chosen in a member's conversation is a switch of that one member.
AgentSessionManager::TeamAgentSender MainWindow::teamAgentSender() {
    return [this](const QString& teamId, const QString& sessionId, const QString& provider,
                  const QString& model, const QString& effort,
                  const std::function<void(const QString&)>& done) {
        const auto reply = [done](const QJsonObject& result, const QString& failure) {
            if (!failure.isEmpty()) {
                const QString message = result.value(QStringLiteral("error_message")).toString();
                done(message.isEmpty() ? failure : message);
                return;
            }
            const QJsonObject member =
                result.value(QStringLiteral("results")).toArray().first().toObject();
            done(member.value(QStringLiteral("status")).toString() == QStringLiteral("skipped")
                     ? member.value(QStringLiteral("reason")).toString()
                     : QString{});
        };
        if (!teams_->commands()->send(TeamCommands::key(teamId, QStringLiteral("provider")), {},
                                      QStringLiteral("team.provider.set"),
                                      {{QStringLiteral("team_id"), teamId},
                                       {QStringLiteral("provider"), provider},
                                       {QStringLiteral("model"), model},
                                       {QStringLiteral("effort"), effort},
                                       {QStringLiteral("members"), QJsonArray{sessionId}}},
                                      reply))
            done(tr("The team's agent is already being changed."));
    };
}

QVector<SidebarTeam>
MainWindow::takeSidebarTeams(const QString& repository,
                             const QHash<QString, QList<QJsonObject>>& teams,
                             QHash<QString, QVariantList>& conversationsByRepository) const {
    QVector<SidebarTeam> folders;
    if (teams_ == nullptr || !teams_->hasTeams())
        return folders;
    for (const QJsonObject& team : teams.value(teams_->repositoryKey(repository))) {
        SidebarTeam folder{
            .id = team.value(QStringLiteral("id")).toString(),
            .name = team.value(QStringLiteral("name")).toString(),
            .openDecisions = team.value(QStringLiteral("open_decisions")).toInt(),
            .full = TeamDirectory::count(team, QStringLiteral("developer")) >=
                    team_roles::maximumDevelopers,
            .addRefusal = team_roles::fullReason(team),
        };
        // The list's form counts the tasks itself and may still carry an older page's array
        // (TeamDirectory::store), so its total comes first.
        const QJsonValue total = team.value(QStringLiteral("tasks_total"));
        folder.tasksTotal =
            total.isDouble()
                ? total.toInt()
                : static_cast<int>(team.value(QStringLiteral("tasks")).toArray().size());
        folder.tasksDone =
            std::min(team.value(QStringLiteral("tasks_done")).toInt(), folder.tasksTotal);
        if (teams_->isAvailable()) {
            const auto progress = TeamDirectory::planningProgress(team);
            if (progress.busy)
                folder.activity = progress.text;
        }
        QJsonArray members = team.value(QStringLiteral("members")).toArray();
        QList<QJsonObject> ordered;
        for (const auto& value : members)
            ordered.append(value.toObject());
        std::stable_sort(ordered.begin(), ordered.end(), [](const auto& left, const auto& right) {
            return team_roles::order(left.value(QStringLiteral("role")).toString()) <
                   team_roles::order(right.value(QStringLiteral("role")).toString());
        });
        for (const QJsonObject& member : std::as_const(ordered)) {
            const QString sessionId = member.value(QStringLiteral("session_id")).toString();
            // T-92: the member's row from the group it was created in, which is this
            // repository unless the team moved (ADR 0123); its own repository first.
            QVariantList* holder = nullptr;
            QVariantList::iterator found;
            const auto findIn = [&](QVariantList& conversations) {
                found = std::find_if(
                    conversations.begin(), conversations.end(), [&](const QVariant& row) {
                        return row.toMap().value(QStringLiteral("sessionId")).toString() ==
                               sessionId;
                    });
                if (found != conversations.end())
                    holder = &conversations;
            };
            if (conversationsByRepository.contains(repository))
                findIn(conversationsByRepository[repository]);
            for (auto group = conversationsByRepository.begin();
                 holder == nullptr && group != conversationsByRepository.end(); ++group)
                if (group.key() != repository)
                    findIn(group.value());
            // A member whose conversation this window does not list yet appears once it does.
            if (holder == nullptr)
                continue;
            QVariantMap row = found->toMap();
            holder->erase(found);
            const QString role = member.value(QStringLiteral("role")).toString();
            row.insert(QStringLiteral("teamId"), folder.id);
            row.insert(QStringLiteral("teamRole"), role);
            // The role is the row's only tag, locked: the team sets it (#467). Conversations
            // carry no user tags in the UI (ADR 0117).
            row.insert(
                QStringLiteral("tags"),
                QVariantList{QVariantMap{{QStringLiteral("label"), team_roles::label(role)},
                                         {QStringLiteral("color"), team_roles::color(role).name()},
                                         {QStringLiteral("locked"), true}}});
            // An idle leader whose next turn is held for more updates is not just quiet.
            if (const LeaderGathering gathering = leaderGathering(team);
                role == QStringLiteral("leader") && teams_->isAvailable() && gathering.count > 0) {
                row.insert(QStringLiteral("gathering"), gathering.title());
                row.insert(QStringLiteral("gatheringNext"), gathering.nextTurn());
            }
            // #125: the leader waits for the user while a decision is open.
            if (role == QStringLiteral("leader") && folder.openDecisions > 0 &&
                !row.value(QStringLiteral("running")).toBool() &&
                !row.value(QStringLiteral("needsInput")).toBool()) {
                row.insert(QStringLiteral("needsInput"), true);
                // Attention lists the decisions themselves, not a question of the leader's.
                row.insert(QStringLiteral("teamDecision"), true);
            }
            folder.members.append(row);
        }
        folders.append(folder);
    }
    return folders;
}

void MainWindow::updateTeamRoles() {
    if (agentWorkspace_ == nullptr)
        return;
    QVariantMap roles;
    // A Linux machine that is away keeps its members' roles as last known (ADR 0144).
    if (teams_ != nullptr && (teams_->isAvailable() || teams_->isReadOnly()))
        for (const QJsonObject& team : teams_->teams()) {
            const QString integration =
                team.value(QStringLiteral("leader_integration_branch"))
                    .toString(team.value(QStringLiteral("sidebar_repository")).toString().isEmpty()
                                  ? QString{}
                                  : team.value(QStringLiteral("integration_branch")).toString());
            for (const auto& value : team.value(QStringLiteral("members")).toArray()) {
                const QJsonObject member = value.toObject();
                const QString role = member.value(QStringLiteral("role")).toString();
                QVariantMap entry{
                    {QStringLiteral("team_id"), team.value(QStringLiteral("id")).toString()},
                    {QStringLiteral("team_name"), team.value(QStringLiteral("name")).toString()},
                    {QStringLiteral("role"), role},
                    {QStringLiteral("context_limit"),
                     team_context::applied(team, member, teams_->leaderAfterPlanningSupported())},
                    // The engine compacts a reviewer only while this is set (ADR 0139).
                    {QStringLiteral("unfinished_review"),
                     !member.value(QStringLiteral("unfinished_review_task")).toString().isEmpty()},
                    {QStringLiteral("integration_branch"),
                     role == QStringLiteral("leader") ? integration : QString{}},
                    {QStringLiteral("leader_branch"),
                     role == QStringLiteral("leader") && !integration.isEmpty()
                         ? team.value(QStringLiteral("leader_branch")).toString()
                         : QString{}},
                    {QStringLiteral("label"), team_roles::label(role)},
                    {QStringLiteral("color"), team_roles::color(role).name()}};
                // The agent the team moves this member to on its next turn (team.provider.set):
                // the composer names it at once instead of after that turn.
                if (const QJsonObject pending =
                        member.value(QStringLiteral("pending_switch")).toObject();
                    !pending.value(QStringLiteral("provider")).toString().isEmpty())
                    entry.insert(QStringLiteral("pending_switch"), pending.toVariantMap());
                // The chat says why an idle leader is quiet; a machine that is away cannot tell.
                if (const LeaderGathering gathering = leaderGathering(team);
                    role == "leader" && teams_->isAvailable() && gathering.count > 0)
                    entry.insert(QStringLiteral("gathering"),
                                 QVariantMap{{QStringLiteral("count"), gathering.count},
                                             {QStringLiteral("due_at"),
                                              gathering.dueAt.toMSecsSinceEpoch()}});
                const auto round = team.value("planning_round").toObject();
                if (role == "leader" && teams_->isAvailable() && teams_->planningSupported() &&
                    !round.value("commit").toString().isEmpty()) {
                    QString pendingTask;
                    const auto impacts = round.value("impacts").toObject();
                    for (auto impact = impacts.constBegin(); impact != impacts.constEnd();
                         ++impact) {
                        if (impact.value() == "pending") {
                            pendingTask = impact.key();
                            break;
                        }
                    }
                    const auto id = team.value("id").toString();
                    entry.insert(
                        "owner_planning",
                        QVariantMap{
                            {"id", round.value("id").toString()},
                            {"revision", round.value("revision").toInteger()},
                            {"state", round.value("state").toString()},
                            {"scope_locked", round.value("scope_locked").toBool()},
                            {"pending_task", pendingTask},
                            {"merge_recovery", round.value("merge_recovery_available").toBool()},
                            {"wrong_target_merge",
                             round.value("merge_block").toObject().value("host_state") == "merged"},
                            {"merge_error", round.value("merge_error").toString()},
                            {"action_pending", teams_->commands()->isPending(
                                                   TeamCommands::key(id, "planning-action"))},
                            {"open_pending", teams_->commands()->isPending(
                                                 TeamCommands::key(id, "planning-open"))}});
                }
                roles.insert(member.value("session_id").toString(), entry);
            }
        }
    agentWorkspace_->setTeamRoles(roles);
    agentManager_->setTeamMembers(roles);
}

QString MainWindow::conversationSessionId(const QString& worktreePath,
                                          const QString& conversationId) const {
    if (agentManager_ == nullptr)
        return {};
    for (const QVariant& value : agentManager_->conversations(worktreePath)) {
        const QVariantMap conversation = value.toMap();
        if (conversation.value(QStringLiteral("id")).toString() == conversationId)
            return conversation.value(QStringLiteral("sessionId")).toString();
    }
    return {};
}

void MainWindow::showTeamMenu(const QString& teamId) {
    const auto team = teams_ ? teams_->team(teamId) : std::nullopt;
    if (!team)
        return;
    QMenu menu(this);
    menu.setObjectName(QStringLiteral("teamFolderMenu"));
    // Open team and Add member…, then the settings the team page's ⋯ offers.
    const auto actions = addTeamFolderMenuActions(menu, *team, false);
    if (teams_->isReadOnly())
        actions.addMember->setEnabled(false);
    menu.addSeparator();
    const TeamSettingsMenu settings(menu, teams_, *team);
    QAction* chosen = menu.exec(QCursor::pos());
    if (chosen == actions.open)
        openTeam(teamId);
    else if (chosen == actions.addMember)
        afterMenuCloses(this, [this, teamId] { showAddTeamMemberDialog(teamId); });
    else
        settings.run(
            chosen, this,
            {.newTeam = [this](const QString& repository) { showNewTeamDialog(repository); },
             .changeProvider = [this](const QString& id) { showTeamProviderDialog(id); },
             .addReviewer = [this](const QString& id) { showAddTeamReviewerDialog(id); },
             .deleteTeam = [this](const QString& id) { deleteTeam(id); }});
}

void MainWindow::openTeam(const QString& teamId) {
    const auto team = teams_ ? teams_->team(teamId) : std::nullopt;
    if (!team)
        return;
    showTeamPage(teamId, team->value(QStringLiteral("repository")).toString());
}

// #468: a transcript block's Open T-n shows the task on its team's page.
void MainWindow::openTeamTask(const QString& teamId, const QString& taskId) {
    openTeam(teamId);
    if (teamPage_ != nullptr && teamPage_->teamId() == teamId)
        teamPage_->openTask(taskId);
}

void MainWindow::openTeamMember(const QString& sessionId) {
    if (agentManager_ == nullptr || sessionId.isEmpty())
        return;
    for (const QString& path : agentManager_->conversationPaths().values())
        for (const QVariant& value : agentManager_->conversations(path)) {
            const QVariantMap conversation = value.toMap();
            if (conversation.value(QStringLiteral("sessionId")).toString() == sessionId) {
                // Going there opens what hides its row, even as the first selection.
                activityBar_->reveal({}, sessionId, machine_.id);
                openSidebarConversation(path, conversation.value(QStringLiteral("id")).toString());
                return;
            }
        }
    statusBar()->showMessage(tr("That conversation is not listed in this window yet."), 5000);
}

void MainWindow::openConversationNumber(const QString& number) {
    if (agentManager_ == nullptr || number.isEmpty())
        return;
    for (const QString& path : agentManager_->conversationPaths().values())
        for (const QVariant& value : agentManager_->conversations(path)) {
            const QVariantMap conversation = value.toMap();
            if (conversation.value(QStringLiteral("number")).toString() == number) {
                activityBar_->reveal({},
                                     conversation.value(QStringLiteral("sessionId")).toString());
                openSidebarConversation(path, conversation.value(QStringLiteral("id")).toString());
                return;
            }
        }
    statusBar()->showMessage(tr("@agent/%1 is not a conversation on this computer.").arg(number),
                             5000);
}

void MainWindow::showTeamPage(const QString& teamId, const QString& repository) {
    if (teams_ == nullptr)
        return;
    const bool keepPullRequests = teamPage_ != nullptr && teamPage_->pullRequestsVisible();
    hideUtilityWorkspaces();
    setRemoteWorkspaceVisible(false);
    setAtlasWorkspaceVisible(false);
    setAgentWorkspaceVisible(false);
    // The team page replaced Connections, so the sidebar no longer marks it.
    if (shellMode_ == ActivityBar::Mode::Remote)
        shellMode_ = ActivityBar::Mode::AgentWorkspace;
    host_->setMode(this, shellMode_);
    teamPage_ = new TeamPage(teams_, teamId, repository, workspaceSplit_);
    workspaceSplit_->addWidget(teamPage_);
    workspaceSplit_->setStretchFactor(workspaceSplit_->indexOf(teamPage_), 1);
    connect(teamPage_, &TeamPage::conversationRequested, this, &MainWindow::openTeamMember);
    if (agentManager_ != nullptr)
        teamPage_->setConversationDirectory(
            [this] { return agentManager_->numberedConversations(); });
    connect(teamPage_, &TeamPage::mentionRequested, this, &MainWindow::openConversationNumber);
    connect(teamPage_, &TeamPage::addMemberRequested, this, &MainWindow::showAddTeamMemberDialog);
    connect(teamPage_, &TeamPage::addReviewerRequested, this,
            &MainWindow::showAddTeamReviewerDialog);
    connect(teamPage_, &TeamPage::changeProviderRequested, this,
            &MainWindow::showTeamProviderDialog);
    connect(teamPage_, &TeamPage::newTeamRequested, this, &MainWindow::showNewTeamDialog);
    connect(teamPage_, &TeamPage::deleteRequested, this, &MainWindow::deleteTeam);
    connect(teamPage_, &TeamPage::removeMemberRequested, this, &MainWindow::leaveTeam);
    for (QWidget* other :
         {static_cast<QWidget*>(explorer_), static_cast<QWidget*>(gitChanges_),
          static_cast<QWidget*>(terminal_), static_cast<QWidget*>(agentDetailPane_)})
        if (other != nullptr)
            other->hide();
    editorSplit_->hide();
    teamPage_->show();
    if (keepPullRequests)
        teamPage_->openPullRequests();
    syncPullRequestScope();
    workspaceSplit_->show();
    mainSplit_->show();
    QList<int> sizes(workspaceSplit_->count(), 0);
    sizes[workspaceSplit_->indexOf(teamPage_)] = qMax(800, workspaceSplit_->width());
    workspaceSplit_->setSizes(sizes);
    teamPage_->setFocus();
}

void MainWindow::joinTeam(const QString& teamId, const QString& sessionId) {
    if (teams_ == nullptr || sessionId.isEmpty())
        return;
    teams_->commands()->send(
        TeamCommands::key(teamId, QStringLiteral("member/%1/join").arg(sessionId)), {},
        QStringLiteral("team.member.join"),
        {{QStringLiteral("team_id"), teamId}, {QStringLiteral("session_id"), sessionId}},
        [this](const QJsonObject&, const QString& error) {
            if (!error.isEmpty())
                statusBar()->showMessage(error, 7000);
        });
}

bool MainWindow::refuseTeamChange() {
    if (teams_ == nullptr || !teams_->isReadOnly())
        return false;
    statusBar()->showMessage(teams_->unavailableReason(), 5000);
    return true;
}

bool MainWindow::refuseWhileMachineAway() {
    if (!machine_.isRemote() || (machine_.daemon && machine_.daemon->isReady()))
        return false;
    statusBar()->showMessage(tr("%1 is not connected.").arg(machine_.name), 5000);
    return true;
}

void MainWindow::leaveTeam(const QString& teamId, const QString& sessionId) {
    if (refuseTeamChange())
        return;
    const auto team = teams_ ? teams_->team(teamId) : std::nullopt;
    if (!team)
        return;
    const QString name =
        TeamDirectory::member(*team, sessionId).value(QStringLiteral("name")).toString();
    auto* dialog = teamLeaveConfirmation(host_->dialogParent(), *team, name);
    connect(dialog, &faifo::Dialog::accepted, this, [this, teamId, sessionId] {
        if (refuseTeamChange()) // the machine may have gone away meanwhile
            return;
        // The page's Remove… for this member waits for the answer (TeamCommands).
        teams_->commands()->send(
            TeamCommands::key(teamId, QStringLiteral("member/%1/remove").arg(sessionId)), {},
            QStringLiteral("team.member.remove"),
            {{QStringLiteral("team_id"), teamId}, {QStringLiteral("session_id"), sessionId}},
            [this](const QJsonObject&, const QString& error) {
                if (!error.isEmpty())
                    statusBar()->showMessage(error, 7000);
            });
    });
    dialog->open();
}

void MainWindow::handOverTeamLeader(const QString& teamId) {
    if (refuseTeamChange())
        return;
    const auto team = teams_ ? teams_->team(teamId) : std::nullopt;
    if (!team)
        return;
    auto* dialog = teamHandoverConfirmation(host_->dialogParent(), *team);
    connect(dialog, &faifo::Dialog::accepted, this, [this, teamId] {
        if (refuseTeamChange()) // the machine may have gone away meanwhile
            return;
        teams_->commands()->send(TeamCommands::key(teamId, QStringLiteral("leader-handover")), {},
                                 QStringLiteral("team.leader_handover"),
                                 {{QStringLiteral("team_id"), teamId}},
                                 [this](const QJsonObject&, const QString& error) {
                                     if (!error.isEmpty())
                                         statusBar()->showMessage(error, 7000);
                                 });
    });
    dialog->open();
}

void MainWindow::deleteTeam(const QString& teamId) {
    if (refuseTeamChange())
        return;
    const auto team = teams_ ? teams_->team(teamId) : std::nullopt;
    if (!team)
        return;
    QHash<QString, QVariantList> listed;
    if (agentManager_ != nullptr)
        for (const QString& path : agentManager_->conversationPaths().values())
            listed.insert(path, agentManager_->conversations(path));
    const TeamMemberConversations members = teamMemberConversations(*team, listed);
    const bool engineDeletes = teams_->conversationDeletionSupported();
    const bool choosesWorktrees = teams_->worktreeChoiceSupported();
    auto* dialog = teamDeleteConfirmation(host_->dialogParent(), *team, members, engineDeletes,
                                          choosesWorktrees);
    if (choosesWorktrees)
        teams_->request(
            QStringLiteral("team.worktrees.list"), {{QStringLiteral("team_id"), teamId}},
            [dialog = QPointer<faifo::Dialog>(dialog)](const QJsonObject& result,
                                                       const QString& error) {
                if (dialog)
                    showTeamWorktrees(dialog, result.value(QStringLiteral("worktrees")).toArray(),
                                      error);
            });
    const QString teamName = team->value(QStringLiteral("name")).toString();
    connect(
        dialog, &faifo::Dialog::accepted, this,
        [this, teamId, teamName, dialog, members, engineDeletes] {
            const QString key = TeamCommands::key(teamId, QStringLiteral("delete"));
            if (refuseTeamChange() || teams_->commands()->isPending(key))
                return;
            const bool withConversations = deletesTeamConversations(dialog);
            const auto chosen = chosenTeamWorktrees(dialog);
            const QJsonArray chosenRows = chosenTeamWorktreeRows(dialog);
            const bool withWorktrees = chosen ? !chosen->isEmpty() : removesTeamWorktrees(dialog);
            QJsonObject payload{{QStringLiteral("team_id"), teamId}};
            if (chosen)
                payload.insert(QStringLiteral("worktrees"), *chosen);
            else if (withWorktrees)
                payload.insert(QStringLiteral("remove_worktrees"), true);
            if (engineDeletes && withConversations)
                payload.insert(QStringLiteral("delete_conversations"), true);
            const auto deleted =
                withConversations ? members.conversations : decltype(members.conversations){};
            setTeamRemovalHidden({teamId}, deleted, true);
            teams_->commands()->send(
                key, {}, QStringLiteral("team.delete"), payload,
                [this, window = QPointer<MainWindow>(this), teamId, teamName, chosenRows,
                 withWorktrees, deleted,
                 engineDeletes](const QJsonObject& result, const QString& error) {
                    if (!window)
                        return;
                    setTeamRemovalHidden({teamId}, deleted, false);
                    // T-10: the worktrees were removed or kept before the team was deleted, so
                    // they are reported also when the deletion failed.
                    if (withWorktrees) {
                        const QString summary = teamWorktreesSummary(result);
                        statusBar()->showMessage(
                            error.isEmpty() ? summary : error + QLatin1Char(' ') + summary, 10000);
                        if (auto* kept = teamKeptWorktrees(this, result, chosenRows, teamName))
                            kept->open();
                    }
                    if (!error.isEmpty()) {
                        if (!withWorktrees)
                            statusBar()->showMessage(error, 7000);
                        return;
                    }
                    // An engine that was asked to delete them has, and reports each as
                    // session.deleted.
                    if (engineDeletes) {
                        if (auto* kept = teamKeptConversations(this, result))
                            kept->open();
                        return;
                    }
                    // Otherwise the app deletes them, after the team is gone, so a deleted leader
                    // or reviewer does not pause it first. Each deletion reports its own failure (a
                    // turn started meanwhile).
                    if (agentManager_ == nullptr)
                        return;
                    for (const auto& [path, id] : deleted)
                        agentManager_->deleteConversation(path, id);
                });
        });
    dialog->open();
}

bool MainWindow::handleConversationTeamAction(QAction* chosen, const QString& sessionId) {
    if (chosen == nullptr || chosen->data().toString().isEmpty())
        return false;
    if (chosen->objectName() == QStringLiteral("joinTeamAction")) {
        joinTeam(chosen->data().toString(), sessionId);
        return true;
    }
    if (chosen->objectName() == QStringLiteral("handOverLeaderAction")) {
        handOverTeamLeader(chosen->data().toString());
        return true;
    }
    if (chosen->objectName() == QStringLiteral("leaveTeamAction")) {
        leaveTeam(chosen->data().toString(), sessionId);
        return true;
    }
    return false;
}

void MainWindow::ensureAgentSessions() {
    const bool created = agentWorkspace_ == nullptr;
    ensureAgentWorkspace();
    // Creating the workspace adds its pane to the split; the editor keeps its layout (T-89).
    if (created && !agentWorkspaceMode_)
        agentWorkspace_->hide();
}

void MainWindow::showNewTeamDialog(const QString& repository) {
    if (refuseTeamChange())
        return;
    if (teams_ == nullptr || !teams_->isAvailable() ||
        agentDialogOpen(host_->dialogParent(), QStringLiteral("newTeamDialog")))
        return;
    // T-89: the sidebar shows teams in the editor too, before the agent workspace exists.
    ensureAgentSessions();
    const auto open = [this, repository](const QVariantList& models) {
        auto* dialog = NewTeamForm::present(
            host_->dialogParent(), teams_, repository, models,
            [this](const QJsonObject& team) {
                statusBar()->showMessage(
                    tr("Team %1 created.").arg(team.value(QStringLiteral("name")).toString()),
                    5000);
            },
            [this] { return agentManager_->numberedConversations(); });
        team_dialogs::followModels<NewTeamForm>(dialog, agentManager_);
    };
    // The roles choose among the models the app lists; read them first if it has none yet.
    if (!agentManager_->models().isEmpty()) {
        open(agentManager_->models());
        return;
    }
    auto* once = new QObject(this);
    connect(agentManager_, &AgentSessionManager::modelsLoaded, once,
            [once, open](const QVariantList& models) {
                once->deleteLater();
                open(models);
            });
    agentManager_->loadModels();
}

void MainWindow::showAddTeamMemberDialog(const QString& teamId) {
    if (refuseTeamChange())
        return;
    const auto team = teams_ ? teams_->team(teamId) : std::nullopt;
    if (!team || agentDialogOpen(host_->dialogParent(), QStringLiteral("addMemberDialog")))
        return;
    ensureAgentSessions();
    team_dialogs::followModels<AddMemberForm>(
        AddMemberForm::present(host_->dialogParent(), teams_, *team, agentManager_->models()),
        agentManager_);
}

void MainWindow::showAddTeamReviewerDialog(const QString& teamId) {
    if (refuseTeamChange())
        return;
    const auto team = teams_ ? teams_->team(teamId) : std::nullopt;
    if (!team || agentDialogOpen(host_->dialogParent(), QStringLiteral("addMemberDialog")))
        return;
    ensureAgentSessions();
    // T-23: the same Add a member dialog, on Reviewer.
    team_dialogs::followModels<AddMemberForm>(AddMemberForm::present(host_->dialogParent(), teams_,
                                                                     *team, agentManager_->models(),
                                                                     QStringLiteral("reviewer")),
                                              agentManager_);
}

void MainWindow::showTeamProviderDialog(const QString& teamId) {
    if (refuseTeamChange())
        return;
    const auto team = teams_ ? teams_->team(teamId) : std::nullopt;
    if (!team || agentDialogOpen(host_->dialogParent(), QStringLiteral("teamProviderDialog")))
        return;
    ensureAgentSessions();
    team_dialogs::followModels<TeamProviderForm>(
        TeamProviderForm::present(host_->dialogParent(), teams_, *team, agentManager_->models()),
        agentManager_);
}

} // namespace faifocode
