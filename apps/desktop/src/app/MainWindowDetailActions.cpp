#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoIcons.h"
#include "FaifoRecipes.h"
#include "agent/AgentWorkspaceView.h"
#include "app/MainWindow.h"
#include "ui/Theme.h"

#include <QHBoxLayout>
#include <QMenu>
#include <QTabBar>
#include <QTabWidget>
#include <QToolButton>

namespace faifocode {
namespace {

void styleTabScrollButton(QToolButton& button) {
    const auto& appearance = faifo::Appearance::instance();
    const auto theme = appearance.theme();
    const auto rest = faifo::iconButtonRecipe(faifo::ControlSize::Small, {}, theme);
    const auto hover = faifo::iconButtonRecipe(faifo::ControlSize::Small, {.hovered = true}, theme);
    const auto pressed =
        faifo::iconButtonRecipe(faifo::ControlSize::Small, {.pressed = true}, theme);
    const auto disabled =
        faifo::iconButtonRecipe(faifo::ControlSize::Small, {.enabled = false}, theme);
    auto disabledInk = disabled.text;
    disabledInk.setAlphaF(disabledInk.alphaF() * disabled.opacity);

    // QTabBar lays out these buttons itself. The application button padding consumes
    // their content rect, so keep the Qt scrolling behavior and apply the kit recipe.
    button.setStyleSheet(
        QStringLiteral("QToolButton { min-height: 0; padding: 0; border: 0; border-radius: %1px; "
                       "background: transparent; color: %2; }"
                       "QToolButton:hover { background: %3; }"
                       "QToolButton:pressed { background: %4; }"
                       "QToolButton:disabled { background: transparent; color: %5; }")
            .arg(qRound(appearance.scaled(rest.radius)))
            .arg(rest.text.name(QColor::HexArgb), hover.background.name(QColor::HexArgb),
                 pressed.background.name(QColor::HexArgb), disabledInk.name(QColor::HexArgb)));
}

} // namespace

// The mock's DetailsPane actions beside its tabs: Open content (the openers the header hides
// while the pane is open), Open tabs and Hide content pane.
void MainWindow::installAgentDetailActions() {
    auto* tabBar = agentDetailTabs_->tabBar();
    tabBar->setUsesScrollButtons(true);
    const auto configureScroller = [this, tabBar](const QString& name, const QString& label) {
        // These are the two scrolling controls owned by QTabBar.
        if (auto* button = tabBar->findChild<QToolButton*>(name, Qt::FindDirectChildrenOnly)) {
            button->setToolTip(label);
            button->setAccessibleName(label);
            styleTabScrollButton(*button);
            connect(&theme_, &ThemeManager::themeChanged, button,
                    [button] { styleTabScrollButton(*button); });
        }
    };
    configureScroller(QStringLiteral("ScrollLeftButton"), tr("Scroll to earlier tabs"));
    configureScroller(QStringLiteral("ScrollRightButton"), tr("Scroll to later tabs"));

    auto* actions = new QWidget(agentDetailTabs_);
    actions->setObjectName(QStringLiteral("agentDetailActions"));
    auto* layout = new QHBoxLayout(actions);
    layout->setContentsMargins(4, 0, 4, 0);
    layout->setSpacing(0);
    const auto button = [actions, layout](const char16_t* icon, const QString& text,
                                          const QString& name) {
        auto* action = new faifo::IconButton(faifo::Icons::icon(faifo::Icons::codeForLucide(icon)),
                                             text, actions);
        action->setObjectName(name);
        layout->addWidget(action);
        return action;
    };
    auto* open = button(u"plus", tr("Open content"), QStringLiteral("agentDetailOpenContent"));
    auto* tabs = button(u"chevron-down", tr("Open tabs"), QStringLiteral("agentDetailOpenTabs"));
    auto* hide = button(u"panel-right-close", tr("Hide content pane"),
                        QStringLiteral("agentDetailHidePane"));
    connect(open, &QAbstractButton::clicked, this, [this, open] {
        QMenu menu(open);
        menu.setObjectName(QStringLiteral("agentDetailOpenContentMenu"));
        auto* terminal = menu.addAction(tr("New terminal"));
        auto* changes = menu.addAction(tr("Changes"));
        auto* report = menu.addAction(tr("Work report"));
        const auto* chosen = menu.exec(open->mapToGlobal(QPoint(0, open->height())));
        if (chosen == terminal)
            agentWorkspace_->requestTerminal();
        else if (chosen == changes)
            openAgentChangesTab();
        else if (chosen == report)
            openAgentWorkReportTab();
    });
    connect(tabs, &QAbstractButton::clicked, this, [this, tabs] {
        QMenu menu(tabs);
        menu.setObjectName(QStringLiteral("agentDetailOpenTabsMenu"));
        for (int index = 0; index < agentDetailTabs_->count(); ++index) {
            auto* action = menu.addAction(agentDetailTabs_->tabText(index));
            action->setCheckable(true);
            action->setChecked(index == agentDetailTabs_->currentIndex());
            connect(action, &QAction::triggered, agentDetailTabs_,
                    [this, index] { agentDetailTabs_->setCurrentIndex(index); });
        }
        menu.exec(tabs->mapToGlobal(QPoint(0, tabs->height())));
    });
    connect(hide, &QAbstractButton::clicked, this, &MainWindow::hideAgentDetailPane);
    agentDetailTabs_->setCornerWidget(actions, Qt::TopRightCorner);
}

void MainWindow::hideAgentDetailPane() {
    // The Editor and Git views always show their content: hiding it goes back to the chat.
    if (conversationView() != conversation_view::View::Chat)
        showConversationView(conversation_view::View::Chat);
    agentDetailPaneHidden_ = true;
    updateAgentDetailTabs();
    if (agentWorkspace_ != nullptr)
        agentWorkspace_->focusPrompt();
}

} // namespace faifocode
