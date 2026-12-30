#include "app/MainWindow.h"

#include "ThisMachine.h"
#include "attention/AttentionPage.h"
#include "git/GitChangesPanel.h"
#include "machine/MachineComposition.h"
#include "machine/MachineSelection.h"
#include "remote/LinuxMachines.h"
#include "remote/LinuxMachinesSection.h"
#include "remote/RemoteControlView.h"
#include "teams/TeamPage.h"
#include "terminal/TerminalPanel.h"
#include "workspace/ActivityBar.h"
#include "workspace/ExplorerPanel.h"

#include <QAction>
#include <QSignalBlocker>
#include <QSplitter>

#include <utility>

namespace faifocode {

void MainWindow::setRemoteWorkspaceVisible(const bool visible) {
    if (!visible) {
        if (!remoteWorkspaceMode_)
            return;
        remoteWorkspaceMode_ = false;
        if (remoteControl_ != nullptr)
            remoteControl_->hide();
        editorSplit_->show();
        terminalAction_->setEnabled(true);
        const QSignalBlocker blocker(remoteControlAction_);
        remoteControlAction_->setChecked(false);
        return;
    }

    // Before anything below hides it.
    if (!remoteWorkspaceMode_)
        connectionsReturn_ = shownWorkspaceRestorer();
    setAgentWorkspaceVisible(false);
    setAtlasWorkspaceVisible(false);
    ensureRemoteControl();
    if (explorer_ != nullptr)
        explorer_->hide();
    if (gitChanges_ != nullptr)
        gitChanges_->hide();
    if (terminal_ != nullptr)
        terminal_->hide();
    hideSearchPanel();
    editorSplit_->hide();
    remoteWorkspaceMode_ = true;
    remoteControl_->show();
    remoteControl_->activate();
    const QSignalBlocker remoteBlocker(remoteControlAction_);
    const QSignalBlocker explorerBlocker(explorerAction_);
    const QSignalBlocker sourceBlocker(sourceControlAction_);
    const QSignalBlocker terminalBlocker(terminalAction_);
    remoteControlAction_->setChecked(true);
    explorerAction_->setChecked(false);
    sourceControlAction_->setChecked(false);
    terminalAction_->setChecked(false);
    terminalAction_->setEnabled(false);
    setShellMode(ActivityBar::Mode::Remote);
    QList<int> sizes(workspaceSplit_->count(), 0);
    sizes[workspaceSplit_->indexOf(remoteControl_)] = qMax(800, workspaceSplit_->width());
    workspaceSplit_->setSizes(sizes);
}

void MainWindow::closeConnections() {
    if (!remoteWorkspaceMode_)
        return;
    if (const auto restore = std::exchange(connectionsReturn_, {}))
        restore();
    // What it was opened over is gone, a team for one: the Agent Workspace.
    if (remoteWorkspaceMode_)
        setAgentWorkspaceVisible(true);
}

std::function<void()> MainWindow::shownWorkspaceRestorer() {
    if (attentionPage_ != nullptr) {
        const auto filter = attentionPage_->filter();
        return [this, filter] { showAttention(filter.machineId, filter.repository); };
    }
    if (teamPage_ != nullptr) {
        const QString team = teamPage_->teamId();
        const bool pullRequests = teamPage_->pullRequestsVisible();
        const auto planFilter = teamPage_->planFilter();
        const QString taskFilter = teamPage_->taskFilter();
        return [this, team, pullRequests, planFilter, taskFilter] {
            openTeam(team);
            if (teamPage_ == nullptr)
                return;
            if (planFilter.active())
                teamPage_->setPlanFilter(planFilter);
            teamPage_->setTaskFilter(taskFilter);
            if (pullRequests)
                teamPage_->openPullRequests();
        };
    }
    if (atlasWorkspaceMode_)
        return [this] { setAtlasWorkspaceVisible(true); };
    if (agentWorkspaceMode_ || (machines_ != nullptr && machines_->shown()))
        return [this] { setAgentWorkspaceVisible(true); };
    // The editor, with whichever of the panels beside it was up.
    const bool explorer = explorerAction_->isChecked();
    const bool changes = sourceControlAction_->isChecked();
    const bool search = searchPanelAction_->isChecked();
    const bool terminal = terminalAction_->isChecked();
    return [this, explorer, changes, search, terminal] {
        if (search) {
            setSearchPanelVisible(true);
        } else if (changes) {
            setSourceControlVisible(true);
        } else {
            setExplorerVisible(true);
            if (!explorer)
                setExplorerVisible(false);
        }
        if (terminal)
            terminalAction_->setChecked(true);
    };
}

void MainWindow::ensureRemoteControl() {
    if (remoteControl_ != nullptr)
        return;
    remoteControl_ = new RemoteControlView(workspaceSplit_);
    remoteControl_->hide(); // shown only by setRemoteWorkspaceVisible
    connect(remoteControl_, &RemoteControlView::machinesChanged, this,
            [this](const QStringList& ids, const QStringList& names) {
                remoteMachineIds_ = ids;
                QStringList choices{QStringLiteral("local")};
                choices.append(ids);
                QStringList labels{faifocode::remote::thisMachineName()};
                labels.append(names);
                // ADR 0119: every listed machine's backend, SSH or the Relay fallback. A
                // machine no longer listed is forgotten (MainWindowMachine follows it).
                auto* section = remoteControl_->linuxMachines();
                machineComposition()->selection()->syncBackends(
                    ids, [section](const QString& id) { return section->machineBackend(id); });
                // A window opened before its machine named itself keeps the "ssh:" id it
                // was opened with: the machine's own entry carries it, under its new name.
                if (machine_.isRemote() && !choices.contains(machine_.id))
                    if (auto* own = section->machineBackend(machine_.id))
                        for (qsizetype i = 1; i < choices.size(); ++i)
                            if (section->machineBackend(choices.at(i)) == own)
                                choices[i] = machine_.id;
                // ADR 0144: a machine window's picker always shows its own machine.
                const QString shown = machine_.isRemote() ? machine_.id : selectedMachineId_;
                if (!sidebarInWindow_) {
                    activityBar_->setMachines(choices, labels, shown);
                    activityBar_->setRemoteMachineSelected(shown != QStringLiteral("local"));
                } else if (!machine_.isRemote()) {
                    // A machine with a section of its own is not offered a second time.
                    for (qsizetype i = choices.size() - 1; i > 0; --i)
                        if (sharedLinuxMachines_ != nullptr &&
                            sharedLinuxMachines_->sshBackend(choices.at(i)) != nullptr) {
                            choices.removeAt(i);
                            labels.removeAt(i);
                        }
                    // A machine picked over the Relay that now has a section leaves the picker.
                    const bool moved = sharedLinuxMachines_ != nullptr &&
                                       sharedLinuxMachines_->sshBackend(shown) != nullptr;
                    activityBar_->setMachines(choices, labels,
                                              moved ? QStringLiteral("local") : shown);
                    if (moved)
                        leavePickedMachine();
                    else
                        activityBar_->setRemoteMachineSelected(shown != QStringLiteral("local"));
                }
                refreshSidebarRepositories();
            });
    connect(remoteControl_, &RemoteControlView::accountChanged, activityBar_,
            &ActivityBar::setAccount); // sign-in and sign-out happen here
    workspaceSplit_->addWidget(remoteControl_);
    if (sharedLinuxMachines_ != nullptr) {
        remoteControl_->linuxMachines()->setMachines(sharedLinuxMachines_);
        return;
    }
    // No shared set: this window's own saved SSH machines and Relay route (ADR 0119).
    remoteControl_->linuxMachines()->attachSshBackend();
    remoteControl_->linuxMachines()->attachRelayBackend();
}

void MainWindow::useLinuxMachines(LinuxMachines* machines) {
    sharedLinuxMachines_ = machines;
    ensureRemoteControl();
    remoteControl_->linuxMachines()->setMachines(machines);
}

} // namespace faifocode
