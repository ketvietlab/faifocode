#include "agent/AgentWorkspaceView.h"
#include "app/MainWindow.h"
#include "app/WorkbenchHost.h"
#include <QAction>
#include <QSignalBlocker>
#include <QStatusBar>

namespace faifocode {
void MainWindow::setCompactConversationWindow(const bool enabled) {
    if (enabled == compactConversationWindow_)
        return;
    if (enabled) {
        // A workbench behind cannot resize the window.
        if (!host_->isInFront(this))
            return;
        compactStatusVisible_ = statusBar()->isVisible();
        compactDetailsVisible_ = agentDetailPane_ && agentDetailPane_->isVisible();
        // Reuse the same view, session and draft. No session switch or new window.
        if (!agentWorkspaceMode_)
            setAgentWorkspaceVisible(true);
        compactConversationWindow_ = true;
        applySidebarVisibility();
        statusBar()->hide();
        if (agentDetailPane_)
            agentDetailPane_->hide();
        host_->setCompact(this, true);
    } else {
        compactConversationWindow_ = false;
        applySidebarVisibility();
        statusBar()->setVisible(compactStatusVisible_);
        if (agentDetailPane_)
            agentDetailPane_->setVisible(compactDetailsVisible_);
        host_->setCompact(this, false);
    }
    if (agentWorkspace_)
        agentWorkspace_->setCompactWindow(enabled);
    // The compact window always shows the chat; leaving it brings the conversation's view back.
    applyConversationView();
    if (compactConversationAction_) {
        const QSignalBlocker blocker(compactConversationAction_);
        compactConversationAction_->setChecked(enabled);
    }
}
} // namespace faifocode
