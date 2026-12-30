// Change Agent, Archive and Delete on several conversations and teams selected together in the
// sidebar.
#include "LinkedWorktreeRemoval.h"
#include "ThisMachine.h"
#include "app/MainWindow.h"
#include "app/WorkbenchHost.h"

#include "FaifoDialog.h"
#include "agent/AgentSessionManager.h"
#include "agent/ProviderRuntimeStatus.h"
#include "app/AgentWorktreeDialog.h"
#include "git/GitService.h"
#include "teams/SidebarAgentChangeDialog.h"
#include "teams/SidebarBulkActions.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamMenus.h"
#include "teams/TeamModels.h"
#include "workspace/ActivityBar.h"
#include "workspace/SidebarRepositoryList.h"

#include <QCursor>
#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QStatusBar>
#include <QtConcurrent>

namespace faifocode {

namespace {

QString normalizedPath(const QString& path) {
    if (path.isEmpty())
        return {};
    const QFileInfo file(path);
    const QString canonical = file.canonicalFilePath();
    return QDir::cleanPath(canonical.isEmpty() ? file.absoluteFilePath() : canonical);
}

struct WorktreeRemovalResult {
    QStringList removed;
    QStringList kept; // "path: reason"
};

WorktreeRemovalResult removeWorktrees(const QList<BulkWorktree>& removals,
                                      const git::LocalChanges changes) {
    WorktreeRemovalResult result;
    for (const BulkWorktree& removal : removals) {
        if (!QFileInfo(QDir(removal.worktree).filePath(QStringLiteral(".git"))).isFile())
            continue; // Already gone, or a main checkout.
        const QString refusal = git::removeLinkedWorktree(removal.repository, removal.worktree, {},
                                                          git::IgnoredFiles::Keep, {}, changes);
        if (refusal.isEmpty())
            result.removed.append(removal.worktree);
        else
            result.kept.append(
                QStringLiteral("%1: %2").arg(QDir::toNativeSeparators(removal.worktree), refusal));
    }
    return result;
}

} // namespace

AgentChangeSelection MainWindow::sidebarAgentChangeSelection(const QVariantList& conversations,
                                                             const QStringList& teamIds) const {
    QHash<QString, QVariantList> listed;
    for (const QString& path : agentManager_->conversationPaths().values())
        listed.insert(path, agentManager_->conversations(path));
    return agentChangeSelection(conversations, teamIds,
                                teams_ ? teams_->teams() : QList<QJsonObject>{}, listed);
}

void MainWindow::showSidebarAgentChange(const QVariantList& conversations,
                                        const QStringList& teamIds) {
    if (agentManager_ == nullptr ||
        agentDialogOpen(host_->dialogParent(), QStringLiteral("sidebarAgentChangeDialog")))
        return;
    AgentChangeSelection selection = sidebarAgentChangeSelection(conversations, teamIds);
    if (selection.rows.isEmpty() || (!selection.teams.isEmpty() && refuseTeamChange()))
        return;
    SidebarAgentChangeForm::Services services{
        .teams = teams_,
        .unusable =
            [agents = agentManager_] {
                return agents->providerStatus()
                    ->state()
                    .value(QStringLiteral("setups"))
                    .toMap()
                    .keys();
            },
        .apply =
            [agents = agentManager_](const AgentChangeRow& row, const TeamAgent& agent,
                                     std::function<void(const QString&)> done) {
                agents->setConversationAgent(row.path, row.conversationId, agent.provider,
                                             agent.model, agent.effort, std::move(done));
            }};
    auto* dialog = SidebarAgentChangeForm::present(host_->dialogParent(), std::move(services),
                                                   std::move(selection), agentManager_->models());
    connect(dialog->findChild<SidebarAgentChangeForm*>(), &SidebarAgentChangeForm::resultsShown,
            this, [this] {
                if (auto* list = activityBar_->repositoryList())
                    list->clearSelection();
            });
    team_dialogs::followModels<SidebarAgentChangeForm>(dialog, agentManager_);
}

void MainWindow::showSidebarSelectionMenu(const QVariantList& conversations,
                                          const QStringList& teamIds) {
    if (selectedMachineId_ != QStringLiteral("local")) {
        statusBar()->showMessage(tr("Actions on several conversations work on %1 only.")
                                     .arg(faifocode::remote::thisMachineName()),
                                 5000);
        return;
    }
    ensureAgentWorkspace();
    const int count = static_cast<int>(conversations.size() + teamIds.size());
    QMenu menu(this);
    menu.setObjectName(QStringLiteral("sidebarSelectionMenu"));
    const int talks =
        agentManager_ == nullptr
            ? 0
            : static_cast<int>(sidebarAgentChangeSelection(conversations, teamIds).rows.size());
    QAction* change = nullptr;
    if (talks > 0) {
        change = menu.addAction(talks == 1 ? tr("Change Agent for 1 Conversation…")
                                           : tr("Change Agent for %1 Conversations…").arg(talks));
        change->setObjectName(QStringLiteral("sidebarSelectionChangeAgent"));
        menu.addSeparator();
    }
    QAction* archive = menu.addAction(tr("Archive %1 Items").arg(count));
    archive->setObjectName(QStringLiteral("sidebarSelectionArchive"));
    QAction* remove = menu.addAction(tr("Delete %1 Items…").arg(count));
    remove->setObjectName(QStringLiteral("sidebarSelectionDelete"));
    QAction* chosen = menu.exec(QCursor::pos());
    if (change != nullptr && chosen == change) {
        afterMenuCloses(this, [this, conversations, teamIds] {
            showSidebarAgentChange(conversations, teamIds);
        });
        return;
    }
    if (chosen != archive && chosen != remove)
        return;
    const BulkAction action = chosen == archive ? BulkAction::Archive : BulkAction::Delete;
    afterMenuCloses(this, [this, conversations, teamIds, action] {
        runSidebarBulkAction(conversations, teamIds, action);
    });
}

void MainWindow::runSidebarBulkAction(const QVariantList& conversations, const QStringList& teamIds,
                                      const BulkAction action) {
    if (agentManager_ == nullptr ||
        agentDialogOpen(host_->dialogParent(), QStringLiteral("sidebarBulkActionDialog")))
        return;
    if (refuseWhileMachineAway() || (!teamIds.isEmpty() && refuseTeamChange()))
        return;
    QList<QJsonObject> teams;
    for (const QString& id : teamIds)
        if (const auto team = teams_ ? teams_->team(id) : std::nullopt)
            teams.append(*team);
    QHash<QString, QVariantList> listed;
    for (const QString& path : agentManager_->conversationPaths().values())
        listed.insert(path, agentManager_->conversations(path));
    const BulkSelection selection = bulkSelection(conversations, teams, listed);
    const BulkPlan plan = bulkPlan(selection, action);
    // The worktrees an archived team leaves behind, read before its conversations are gone.
    QList<BulkWorktree> worktrees;
    // ADR 0144: a Linux machine's daemon removes its own; git on This Mac never touches them.
    if (action == BulkAction::Archive && !machine_.isRemote())
        for (const BulkTeam& team : selection.teams) {
            QStringList paths = team.taskWorktrees;
            for (const BulkConversation& member : team.members)
                paths += agentManager_->conversationOwnedWorktreePaths(member.path, member.id);
            paths.removeDuplicates();
            for (const QString& path : paths)
                worktrees.append({team.repository, path});
        }
    auto* dialog = bulkActionConfirmation(host_->dialogParent(), action, plan, machine_.isRemote());
    connect(dialog, &faifo::Dialog::accepted, this, [this, dialog, plan, worktrees, teamIds] {
        // The machine may have gone away while the dialog was open.
        if (refuseWhileMachineAway() || (!teamIds.isEmpty() && refuseTeamChange()))
            return;
        const bool discardChanges = discardsWorktreeChanges(dialog);
        if (auto* list = activityBar_->repositoryList())
            list->clearSelection();
        applySidebarBulkPlan(plan, worktrees, discardChanges);
    });
    dialog->open();
}

// Hides teams with the conversations deleted after them, or shows what is still there again.
void MainWindow::setTeamRemovalHidden(const QStringList& teams,
                                      const QList<QPair<QString, QString>>& conversations,
                                      const bool hidden) {
    const auto mark = [hidden](QSet<QString>& ids, const QString& id) {
        if (hidden)
            ids.insert(id);
        else
            ids.remove(id);
    };
    for (const QString& team : teams)
        mark(sidebarRemovals_.teams, team);
    for (const auto& [path, id] : conversations)
        mark(sidebarRemovals_.conversations, id);
    scheduleSidebarRefresh();
}

void MainWindow::applySidebarBulkPlan(const BulkPlan& plan, const QList<BulkWorktree>& worktrees,
                                      const bool discardChanges) {
    int failed = 0;
    for (const auto& [path, id] : plan.archive)
        failed += agentManager_->archiveConversation(path, id) ? 0 : 1;
    if (plan.deletedTeams.isEmpty()) {
        for (const auto& [path, id] : plan.remove)
            failed += agentManager_->deleteConversation(path, id) ? 0 : 1;
        reportSidebarBulkAction(plan, failed);
        return;
    }
    // Each team is deleted first, so deleting its leader does not pause it; then its
    // conversations, then its worktrees, once nothing of the team uses them.
    auto pending = std::make_shared<int>(static_cast<int>(plan.deletedTeams.size()));
    auto errors = std::make_shared<QStringList>();
    setTeamRemovalHidden(plan.deletedTeams, plan.remove, true);
    const auto answered = [this, window = QPointer<MainWindow>(this), plan, worktrees,
                           discardChanges, failed, pending,
                           errors](const QJsonObject& result, const QString& error) {
        if (!window)
            return;
        if (machine_.isRemote())
            if (auto* kept = teamKeptWorktrees(this, result))
                kept->open();
        if (!error.isEmpty())
            errors->append(error);
        if (--*pending > 0)
            return;
        setTeamRemovalHidden(plan.deletedTeams, plan.remove, false);
        if (!errors->isEmpty()) {
            // A team that is still there keeps its conversations and worktrees.
            statusBar()->showMessage(errors->join(QLatin1Char(' ')), 10000);
            return;
        }
        int failures = failed;
        for (const auto& [path, id] : plan.remove)
            failures += agentManager_->deleteConversation(path, id) ? 0 : 1;
        reportSidebarBulkAction(plan, failures);
        removeSidebarBulkWorktrees(worktrees, discardChanges);
    };
    for (const QString& teamId : plan.deletedTeams) {
        QJsonObject payload{{QStringLiteral("team_id"), teamId}};
        if (machine_.isRemote())
            payload.insert(QStringLiteral("remove_worktrees"), true);
        if (!teams_->commands()->send(TeamCommands::key(teamId, QStringLiteral("delete")), {},
                                      QStringLiteral("team.delete"), payload, answered))
            answered({}, tr("A team is already being deleted."));
    }
}

void MainWindow::removeSidebarBulkWorktrees(const QList<BulkWorktree>& worktrees,
                                            const bool discardChanges) {
    if (worktrees.isEmpty())
        return;
    const QString primary = primaryWorktreePath();
    for (const BulkWorktree& removal : worktrees)
        if (normalizedPath(removal.worktree) == normalizedPath(workspaceRoot_) &&
            normalizedPath(primary) != normalizedPath(removal.worktree)) {
            switchToWorktree(primary);
            break;
        }
    auto* watcher = new QFutureWatcher<WorktreeRemovalResult>(this);
    connect(watcher, &QFutureWatcher<WorktreeRemovalResult>::finished, this, [this, watcher] {
        const WorktreeRemovalResult result = watcher->result();
        watcher->deleteLater();
        for (const QString& path : result.removed)
            agentManager_->archiveConversationsForWorktree(path);
        git_->scheduleRefresh(0);
        if (result.kept.isEmpty())
            return;
        ask([=, this] {
            auto* notice = new QMessageBox(
                QMessageBox::Warning, tr("Some worktrees were kept"),
                tr("These worktrees have changes or are in use and were not deleted. Archive again "
                   "with \"Also delete worktrees with changes\" ticked to delete them:\n%1")
                    .arg(result.kept.join(QLatin1Char('\n'))),
                QMessageBox::Ok, host_->dialogParent());
            notice->setObjectName(QStringLiteral("worktreeDeletionSkipped"));
            notice->setAttribute(Qt::WA_DeleteOnClose);
            notice->open();
        });
    });
    watcher->setFuture(
        QtConcurrent::run(removeWorktrees, worktrees,
                          discardChanges ? git::LocalChanges::Discard : git::LocalChanges::Keep));
}

void MainWindow::reportSidebarBulkAction(const BulkPlan& plan, const int failed) {
    const int total = static_cast<int>(plan.archive.size() + plan.remove.size());
    if (failed > 0)
        statusBar()->showMessage(
            tr("%1 of %2 conversations could not be changed. A team member is archived only "
               "with its team, and a running conversation is never deleted.")
                .arg(failed)
                .arg(total),
            10000);
    else
        statusBar()->showMessage(tr("Done: %1 conversations.").arg(total), 5000);
}

} // namespace faifocode
