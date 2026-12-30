// What the sidebar asks of a workbench. A window shares one sidebar between its workbenches: a
// row or heading carries its machine's id, and what carries none goes to the workbench in front.
#include "app/MainWindow.h"
#include "app/WorkbenchHost.h"

#include "agent/AgentWorkspaceView.h"
#include "machine/MachineComposition.h"
#include "machine/MachineConversationActions.h"
#include "machine/MachineWorkspaceView.h"
#include "update/AppUpdater.h"
#include "workspace/ActivityBar.h"
#include "workspace/SidebarRepositoryList.h"

namespace faifocode {

void MainWindow::connectSidebar() {
    connect(activityBar_, &ActivityBar::repositoryRequested, this,
            [this](const QString& machineId) {
                if (!ownsSidebarId(machineId))
                    return;
                host_->show(this);
                chooseFolder();
            });
    connect(activityBar_, &ActivityBar::machineRequested, this, [this](const QString& machineId) {
        // The picker is this computer's.
        if (sidebarInWindow_ && machine_.isRemote())
            return;
        if (sidebarInWindow_)
            host_->show(this);
        selectMachine(machineId);
    });
    connect(activityBar_, &ActivityBar::repositoryActivationRequested, this,
            [this](const QString& path, const QString& machineId) {
                if (!ownsSidebarId(machineId))
                    return;
                frontSidebarMachine(machineId);
                host_->show(this);
                // Open in this window; the sidebar spans repositories.
                if (gitPathForWindow(path) != activeSidebarRepository())
                    openFolder(path);
            });
    connect(activityBar_, &ActivityBar::newConversationRequested, this,
            [this](const QString& repositoryPath, const QString& machineId) {
                if (!ownsSidebarId(machineId))
                    return;
                frontSidebarMachine(machineId);
                host_->show(this);
                startSidebarConversation(repositoryPath);
            });
    connect(activityBar_, &ActivityBar::conversationRequested, this,
            [this](const QString& worktreePath, const QString& conversationId,
                   const QString& machineId) {
                if (!ownsSidebarId(machineId))
                    return;
                frontSidebarMachine(machineId);
                host_->show(this);
                openSidebarConversation(worktreePath, conversationId);
            });
    connect(activityBar_, &ActivityBar::conversationContextMenuRequested, this,
            [this](const QString& worktreePath, const QString& conversationId,
                   const QString& machineId) {
                if (!ownsSidebarId(machineId))
                    return;
                frontSidebarMachine(machineId);
                if (selectedMachineId_ != QStringLiteral("local")) {
                    showMachineConversationMenu(machines_, conversationId, this);
                    return;
                }
                ensureAgentWorkspace();
                showAgentConversationContextMenu(gitPathForWindow(worktreePath), conversationId);
            });
    connect(sidebarList(), &SidebarRepositoryList::selectionContextMenuRequested, this,
            &MainWindow::showSidebarSelectionMenu);
    connect(activityBar_, &ActivityBar::conversationRenameRequested, this,
            [this](const QString& worktreePath, const QString& conversationId,
                   const QString& machineId) {
                if (!ownsSidebarId(machineId))
                    return;
                frontSidebarMachine(machineId);
                if (selectedMachineId_ != QStringLiteral("local")) {
                    renameMachineConversation(machines_, conversationId, this);
                    return;
                }
                ensureAgentWorkspace();
                // Leave the double-click event before running the modal dialog.
                QMetaObject::invokeMethod(
                    this,
                    [this, path = gitPathForWindow(worktreePath), conversationId] {
                        renameAgentConversation(path, conversationId);
                    },
                    Qt::QueuedConnection);
            });
    connect(activityBar_, &ActivityBar::settingsRequested, this, [this] {
        if (host_->isInFront(this))
            showSettings();
    });
    connect(activityBar_, &ActivityBar::settingsSectionRequested, this, [this](const QString& id) {
        if (host_->isInFront(this))
            showSettingsSection(id);
    });
    connect(activityBar_, &ActivityBar::updatesRequested, this, [this] {
        if (!host_->isInFront(this))
            return;
        auto& updater = AppUpdater::instance();
        // A check would clear the failure the sidebar reports before anyone read it.
        if (updater.installsInApp() &&
            (!updater.errorText().isEmpty() || !updater.noticeText().isEmpty()))
            showUpdateSettings();
        else
            checkForUpdates();
    });
    connect(activityBar_, &ActivityBar::identityRequested, this, [this] {
        if (host_->isInFront(this))
            setRemoteWorkspaceVisible(true);
    });
    connect(activityBar_, &ActivityBar::connectionsCloseRequested, this, [this] {
        if (host_->isInFront(this))
            closeConnections();
    });
    connect(activityBar_, &ActivityBar::modeRequested, this, [this](const ActivityBar::Mode mode) {
        if (!host_->isInFront(this))
            return;
        switch (mode) {
        case ActivityBar::Mode::Explorer:
            setExplorerVisible(true);
            break;
        case ActivityBar::Mode::Search:
            setSearchPanelVisible(true);
            break;
        case ActivityBar::Mode::SourceControl:
            setSourceControlVisible(true);
            break;
        case ActivityBar::Mode::AgentWorkspace:
            setAgentWorkspaceVisible(true);
            break;
        case ActivityBar::Mode::Atlas:
            setAtlasWorkspaceVisible(true);
            break;
        case ActivityBar::Mode::Remote:
            setRemoteWorkspaceVisible(true);
            break;
        case ActivityBar::Mode::Settings:
            showSettings();
            break;
        }
    });
}

void MainWindow::startSidebarConversation(const QString& repositoryPath) {
    if (selectedMachineId_ != QStringLiteral("local")) {
        setMachineWorkspaceVisible(true);
        if (machines_->shown())
            machines_->existingView()->startNewConversation(repositoryPath);
        return;
    }
    // The action is offered on every repository; open another one in this window. Without its
    // worktree form, a machine starts the conversation in the repository itself, not in the
    // worktree on screen.
    const bool hasForm = !machine_.isRemote() ||
                         (machineWorktreesUnavailableReason().isEmpty() &&
                          machineRepositories_.contains(machineRepositoryOf(repositoryPath)));
    const QString current = hasForm || agentWorkspace_ == nullptr
                                ? activeSidebarRepository()
                                : gitPathForWindow(agentWorkspace_->activePath());
    if (!repositoryPath.isEmpty() && gitPathForWindow(repositoryPath) != current)
        openFolder(repositoryPath);
    setAgentWorkspaceVisible(true);
    startNewAgentConversation();
}

} // namespace faifocode
