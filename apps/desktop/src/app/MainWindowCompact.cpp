#include "FaifoAppearance.h"
#include "agent/AgentWorkspaceView.h"
#include "app/MainWindow.h"
#include <QAction>
#include <QSignalBlocker>
#include <QStatusBar>

namespace faifocode {
void MainWindow::setCompactConversationWindow(const bool enabled) {
    if (enabled == compactConversationWindow_)
        return;
    if (enabled) {
        normalConversationGeometry_ = saveGeometry();
        normalConversationMinimum_ = minimumSize();
        normalConversationSize_ = size();
        compactStatusVisible_ = statusBar()->isVisible();
        compactDetailsVisible_ = agentDetailPane_ && agentDetailPane_->isVisible();
        if (isFullScreen())
            setFullScreen(false);
        if (isMaximized())
            showNormal();
        // Reuse the same view, session and draft. No session switch or new window.
        if (!agentWorkspaceMode_)
            setAgentWorkspaceVisible(true);
        compactConversationWindow_ = true;
        applySidebarVisibility();
        statusBar()->hide();
        if (agentDetailPane_)
            agentDetailPane_->hide();
        setMinimumSize(320, 420);
        const auto zoom = faifo::Appearance::instance().zoom();
        resize(qRound(faifo::Appearance::scale(480, zoom)),
               qMin(height(), qRound(faifo::Appearance::scale(760, zoom))));
    } else {
        compactConversationWindow_ = false;
        setMinimumSize(normalConversationMinimum_);
        applySidebarVisibility();
        statusBar()->setVisible(compactStatusVisible_);
        if (agentDetailPane_)
            agentDetailPane_->setVisible(compactDetailsVisible_);
        restoreGeometry(normalConversationGeometry_);
        if (!isFullScreen() && !isMaximized())
            resize(normalConversationSize_);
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
