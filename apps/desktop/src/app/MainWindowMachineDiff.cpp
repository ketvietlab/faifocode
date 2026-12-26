// The Git diff a Linux machine's window waits for, over a connection that can end meanwhile
// (docs/git.md).
#include "app/MainWindow.h"

#include "agent/AgentSessionManager.h"
#include "git/GitService.h"

#include <QFileInfo>
#include <QStatusBar>
#include <QTabWidget>

#include <utility>

namespace faifocode {

MainWindow::DiffScreen MainWindow::shownDiffScreen() const {
    DiffScreen screen;
    screen.mode = activityBar_->mode();
    screen.checkout =
        gitPathForWindow(fileContextRoot_.isEmpty() ? workspaceRoot_ : fileContextRoot_);
    if (agentWorkspaceMode_) {
        const QString path = shownConversationWorktree();
        screen.conversation = path + u'\n' + agentManager_->activeConversationId(path);
        screen.tab = agentDetailTabs_ != nullptr ? agentDetailTabs_->currentWidget() : nullptr;
    } else {
        screen.tab = tabs_->currentWidget();
    }
    return screen;
}

void MainWindow::awaitMachineDiff(const QString& path, const GitDiffMode mode) {
    machineDiff_ = MachineDiff{path, mode, shownDiffScreen(), statusBar()->currentMessage()};
}

void MainWindow::forgetMachineDiff() {
    const auto diff = std::exchange(machineDiff_, {});
    if (diff && statusBar()->currentMessage() == diff->message)
        statusBar()->clearMessage();
}

void MainWindow::machineDiffFailed(const QString& reason) {
    if (!machineDiff_)
        return;
    if (shownDiffScreen() != machineDiff_->screen) {
        forgetMachineDiff();
        return;
    }
    machineDiff_.reset();
    statusBar()->showMessage(tr("Unable to show Git diff: %1").arg(reason), 6000);
}

// Before GitService lets go of the repository: from then on it no longer reports this diff.
void MainWindow::machineDiffLost() {
    if (!machineDiff_ || machineDiff_->lost)
        return;
    if (shownDiffScreen() != machineDiff_->screen) {
        forgetMachineDiff();
    } else if (machineDiff_->again) {
        // Loading it may be what ends the connection.
        machineDiffFailed(tr("the connection to %1 was lost again. Open the diff to try once more.")
                              .arg(machine_.name));
    } else {
        machineDiff_->lost = true;
        machineDiff_->message =
            tr("The connection to %1 was lost. The diff of %2 loads when it is back.")
                .arg(machine_.name, QFileInfo(machineDiff_->path).fileName());
        statusBar()->showMessage(machineDiff_->message);
    }
}

// Git on the machine has answered again.
void MainWindow::reloadMachineDiff() {
    if (!machineDiff_ || !machineDiff_->lost)
        return;
    if (shownDiffScreen() != machineDiff_->screen) {
        forgetMachineDiff();
        return;
    }
    const auto diff = *std::exchange(machineDiff_, {});
    requestFileDiff(diff.path, diff.mode);
    if (machineDiff_)
        machineDiff_->again = true;
}

} // namespace faifocode
