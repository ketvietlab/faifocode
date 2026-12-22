// SPDX-License-Identifier: MPL-2.0
#include "app/MainWindow.h"

#include "FaifoIcons.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "app/WorkspacePullRequestFeed.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPage.h"

#include <QTabWidget>

namespace faifocode {
namespace {

PullRequestsPane* pullRequestsPane(QTabWidget* tabs) {
    if (tabs)
        for (int index = 0; index < tabs->count(); ++index)
            if (auto* pane = qobject_cast<PullRequestsPane*>(tabs->widget(index)))
                return pane;
    return nullptr;
}

} // namespace

void MainWindow::openAgentPullRequestsTab() {
    if (!agentWorkspaceMode_)
        return;
    if (compactConversationWindow_)
        setCompactConversationWindow(false);
    if (conversationView() != conversation_view::View::Chat)
        showConversationView(conversation_view::View::Chat);
    auto* tabs = ensureAgentDetailTabs();
    auto* pane = pullRequestsPane(tabs);
    if (!pane) {
        pane = new PullRequestsPane(tabs);
        tabs->addTab(pane, faifo::Icons::icon(u"pull-request"), tr("Pull requests"));
    }
    syncPullRequestScope();
    pane->setSnapshot(pullRequestFeed_->snapshot());
    tabs->setCurrentWidget(pane);
    updateAgentDetailTabs();
}

void MainWindow::syncPullRequestScope() {
    if (!pullRequestFeed_) {
        if (!agentWorkspaceMode_ && !teamPage_)
            return;
        // ADR 0144: read by the window's own machine, with that machine's GitHub sign-in.
        pullRequestFeed_ = new WorkspacePullRequestFeed(
            windowDaemon(), this, machine_.isRemote() ? machine_.name : QString{});
        connect(pullRequestFeed_, &WorkspacePullRequestFeed::changed, this, [this] {
            const auto& snapshot = pullRequestFeed_->snapshot();
            if (agentWorkspace_)
                agentWorkspace_->setHasOpenPullRequests(agentWorkspaceMode_ && snapshot.hasOpen());
            if (teamPage_)
                teamPage_->setPullRequests(snapshot);
            else if (auto* pane = pullRequestsPane(agentDetailTabs_))
                pane->setSnapshot(snapshot);
        });
        connect(pullRequestFeed_, &WorkspacePullRequestFeed::answered, this,
                &MainWindow::settleAttentionPullRequest);
    }
    if (teamPage_) {
        const QString id = teamPage_->teamId();
        const auto team = teams_->team(id);
        pullRequestFeed_->select(QStringLiteral("team"), id,
                                 tr("Team · %1").arg(team ? team->value("name").toString() : id));
        teamPage_->setPullRequests(pullRequestFeed_->snapshot());
        return;
    }
    if (agentWorkspaceMode_ && agentWorkspace_ && agentManager_) {
        const QString path = agentWorkspace_->activePath();
        const QString id = conversationSessionId(path, agentManager_->activeConversationId(path));
        const QString title = agentManager_->title(path);
        const QString label =
            title.isEmpty() ? tr("Conversation") : tr("Conversation · %1").arg(title);
        pullRequestFeed_->select(QStringLiteral("conversation"), id, label,
                                 agentWorkspace_->executionPath());
        return;
    }
    pullRequestFeed_->select({}, {}, {});
}

} // namespace faifocode
