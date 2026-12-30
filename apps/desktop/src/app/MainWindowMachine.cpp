#include "app/MainWindow.h"

#include "agent/AgentWorkspaceView.h"

#include "git/GitChangesPanel.h"
#include "machine/MachineCatalog.h"
#include "machine/MachineComposition.h"
#include "machine/MachineRichTranscript.h"
#include "machine/MachineSelection.h"
#include "machine/MachineWorkspaceView.h"
#include "remote/LinuxMachines.h"
#include "remote/RemoteControlView.h"
#include "terminal/TerminalPanel.h"
#include "workspace/ActivityBar.h"
#include "workspace/ExplorerPanel.h"
#include "workspace/SidebarSections.h"

#include <QAction>
#include <QSplitter>

#include <algorithm>
#include <utility>

namespace faifocode {

MachineComposition* MainWindow::machineComposition() {
    if (machines_ != nullptr)
        return machines_;
    machines_ = new MachineComposition(accountDaemon(), this);
    connect(machines_, &MachineComposition::sidebarChanged, this, [this] {
        if (selectedMachineId_ != QStringLiteral("local"))
            refreshSidebarRepositories();
    });
    // The selection changes on its own when Connections registers, replaces or removes a
    // backend. The window follows it here; selectMachine() handles a row used.
    connect(machines_, &MachineComposition::machineChanged, this,
            [this](const QString& machineId, const bool remote) {
                if (machineId != selectedMachineId_) {
                    // Connections no longer lists the picked machine: back to This Mac.
                    machines_->awaitingBackend = false;
                    const bool shown = machines_->shown();
                    selectedMachineId_ = machineId;
                    refreshSidebarRepositories();
                    if (shown && !remote) {
                        setMachineWorkspaceVisible(false);
                        setAgentWorkspaceVisible(true);
                    }
                    return;
                }
                if (!remote)
                    return;
                refreshSidebarRepositories();
                // A backend arrived for the picked machine: its workspace shows if it was picked
                // without one, or wherever the window is not on Connections.
                if (machines_->selection()->backend() == nullptr)
                    return;
                if (std::exchange(machines_->awaitingBackend, false) || !remoteWorkspaceMode_)
                    setMachineWorkspaceVisible(true);
            });
    return machines_;
}

void MainWindow::selectMachine(const QString& machineId) {
    // A machine reached over SSH has a workbench of its own: picking it brings that one
    // forward.
    if (machine_.isRemote()) {
        if (machineRouter_ && machineId != machine_.id)
            machineRouter_(machineId);
        return;
    }
    if (machineId != QStringLiteral("local") && machineRouter_ && machineRouter_(machineId)) {
        return;
    }
    // In the shared window an SSH machine is never picked here: it has a section of its own.
    // One without a workbench yet is connected in Connections.
    if (sidebarInWindow_ && sharedLinuxMachines_ != nullptr && !sectionViaRelay(machineId) &&
        sharedLinuxMachines_->sshBackend(machineId) != nullptr) {
        setRemoteWorkspaceVisible(true);
        return;
    }
    if (machineId == selectedMachineId_)
        return;
    selectedMachineId_ = machineId;
    const bool local = machineId == QStringLiteral("local");
    MachineSelection* selection = machineComposition()->selection();
    machines_->awaitingBackend = false;
    selection->select(machineId);
    // What the sidebar already lists is there at once, so a row opens as it reads.
    if (const auto* listed = relayCatalogs_ ? relayCatalogs_(machineId) : nullptr)
        machines_->catalog()->seed(*listed);
    refreshSidebarRepositories();
    if (local) {
        setMachineWorkspaceVisible(false);
        setAgentWorkspaceVisible(true);
    } else if (selection->backend() == nullptr) {
        // No route to this machine yet: Connections connects it. The sidebar stays empty
        // rather than showing This Mac's lists. Opening Connections may register it at once.
        setRemoteWorkspaceVisible(true);
        if (selection->backend() != nullptr)
            setMachineWorkspaceVisible(true);
        else
            machines_->awaitingBackend = selection->machineId() == machineId;
    } else {
        setMachineWorkspaceVisible(true);
    }
}

bool MainWindow::sectionViaRelay(const QString& machineId) const {
    const auto sections = activityBar_->sections()->sections();
    return std::any_of(sections.cbegin(), sections.cend(), [&machineId](const auto& section) {
        return section.id == machineId && section.route == SidebarSection::Route::Relay;
    });
}

void MainWindow::frontSidebarMachine(const QString& machineId) {
    if (!sidebarInWindow_ || machine_.isRemote())
        return;
    if (machineId == QStringLiteral("local") || sectionViaRelay(machineId))
        selectMachine(machineId);
}

QString MainWindow::openRelaySession(const QString& machineId) const {
    if (machineId != selectedMachineId_ || machines_ == nullptr || !machines_->shown())
        return {};
    return machines_->existingView()->openSessionId();
}

void MainWindow::leavePickedMachine() {
    selectedMachineId_ = QStringLiteral("local");
    MachineSelection* selection = machineComposition()->selection();
    machines_->awaitingBackend = false;
    selection->select(selectedMachineId_);
    refreshSidebarRepositories();
    // Connections stays in front: the user may be connecting that machine there.
    if (machines_->shown()) {
        setMachineWorkspaceVisible(false);
        setAgentWorkspaceVisible(true);
    }
}

void MainWindow::setMachineWorkspaceVisible(const bool visible) {
    const bool shown = machines_ != nullptr && machines_->shown();
    if (!visible) {
        if (!shown)
            return;
        machines_->existingView()->hide();
        editorSplit_->show();
        terminalAction_->setEnabled(true);
        return;
    }
    if (shown || selectedMachineId_ == QStringLiteral("local"))
        return;
    // Every other workspace hides first. Showing any of them calls setAgentWorkspaceVisible(false),
    // which hides this one.
    setAgentWorkspaceVisible(false);
    setAtlasWorkspaceVisible(false);
    setRemoteWorkspaceVisible(false);
    hideUtilityWorkspaces();
    MachineWorkspaceView* view = machineComposition()->view(workspaceSplit_);
    view->transcript()->view()->applyColorScheme(theme_.colorScheme(),
                                                 appearanceSettings_.interfaceZoomPercent);
    if (workspaceSplit_->indexOf(view) < 0)
        workspaceSplit_->addWidget(view);
    if (explorer_ != nullptr)
        explorer_->hide();
    if (gitChanges_ != nullptr)
        gitChanges_->hide();
    if (terminal_ != nullptr)
        terminal_->hide();
    hideSearchPanel();
    editorSplit_->hide();
    terminalAction_->setEnabled(false);
    view->show();
    setShellMode(ActivityBar::Mode::AgentWorkspace);
    QList<int> sizes(workspaceSplit_->count(), 0);
    sizes[workspaceSplit_->indexOf(view)] = qMax(800, workspaceSplit_->width());
    workspaceSplit_->setSizes(sizes);
}

} // namespace faifocode
