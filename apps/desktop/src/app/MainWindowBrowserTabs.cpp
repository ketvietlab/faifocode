// SPDX-License-Identifier: MPL-2.0
#include "app/MainWindow.h"

#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "app/SettingsBrowserPage.h"
#include "app/SettingsWorkspacePage.h"
#include "browser/BrowserTabs.h"

#include <QTabWidget>

namespace faifocode {
namespace {

// As the composer names them.
QString providerTitle(const QString& provider) {
    if (provider == QStringLiteral("claude"))
        return QStringLiteral("Claude");
    if (provider == QStringLiteral("cursor"))
        return QStringLiteral("Cursor");
    if (provider == QStringLiteral("copilot"))
        return QStringLiteral("GitHub Copilot");
    if (provider == QStringLiteral("antigravity"))
        return QStringLiteral("Google Antigravity");
    if (provider == QStringLiteral("grok"))
        return QStringLiteral("Grok Build");
    return QStringLiteral("Codex");
}

} // namespace

void MainWindow::connectAgentBrowserTabs() {
    // The pages are pictures of this computer's browser: no machine window asks for them.
    if (machine_.isRemote() || browserTabs_ != nullptr)
        return;
    browser::BrowserTabs::Window window;
    window.tabs = [this] { return agentDetailTabs_; };
    window.tabsKeepingPane = [this] {
        const bool hidden = agentDetailPaneHidden_;
        QTabWidget* tabs = ensureAgentDetailTabs();
        agentDetailPaneHidden_ = hidden;
        return tabs;
    };
    window.showPane = [this] {
        if (compactConversationWindow_)
            setCompactConversationWindow(false);
        ensureAgentDetailTabs();
        updateAgentDetailTabs();
    };
    window.paneVisible = [this] {
        return agentDetailPane_ != nullptr && agentDetailPane_->isVisible();
    };
    window.session = [this] {
        return agentWorkspaceMode_ ? agentManager_->activeSessionId(agentWorkspace_->activePath())
                                   : QString{};
    };
    window.agentName = [this] {
        return providerTitle(agentManager_->conversationConfiguration(agentWorkspace_->activePath())
                                 .value(QStringLiteral("provider"))
                                 .toString());
    };
    window.openSettings = [this] { showSettingsSection(QStringLiteral("browser")); };
    browserTabs_ = new browser::BrowserTabs(accountDaemon(), std::move(window), this);

    connect(browserTabs_, &browser::BrowserTabs::offeredChanged, agentWorkspace_,
            &AgentWorkspaceView::setBrowserOffered);
    connect(agentWorkspace_, &AgentWorkspaceView::showBrowserRequested, browserTabs_,
            &browser::BrowserTabs::showPages);
    connect(browserTabs_, &browser::BrowserTabs::chromePageChanged, agentWorkspace_,
            &AgentWorkspaceView::setChromePageId);
    connect(agentWorkspace_, &AgentWorkspaceView::showChromeRequested, browserTabs_,
            &browser::BrowserTabs::showChrome);
    // Another conversation or worktree brings its own pages, and a new one gets its session with
    // its first message.
    const auto follow = [this] { browserTabs_->selectionChanged(); };
    connect(agentManager_, &AgentSessionManager::messagesReset, browserTabs_, follow);
    connect(agentManager_, &AgentSessionManager::sessionStateChanged, browserTabs_, follow);
    connect(agentWorkspace_, &AgentWorkspaceView::activePathChanged, browserTabs_, follow);
}

void MainWindow::connectBrowserWindowSettings() {
    if (!browserTabs_ || !settingsWorkspace_)
        return;
    auto* browserPage = settingsWorkspace_->findChild<SettingsBrowserPage*>();
    if (!browserPage)
        return;
    auto& client = browserTabs_->client();
    browserPage->setWindowFallbackReason(client.windowFallbackReason());
    connect(&client, &remote::BrowserTabClient::windowFallbackReasonChanged, browserPage,
            &SettingsBrowserPage::setWindowFallbackReason);
}

} // namespace faifocode
