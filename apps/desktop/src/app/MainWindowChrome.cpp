#include "agent/AgentWorkspaceView.h"
#include "app/MainWindow.h"
#include "ui/AppMenu.h"
#include "ui/MacTitleBar.h"
#include "ui/OneBandHeader.h"
#include "ui/TitleBand.h"
#ifdef Q_OS_LINUX
#include "ui/LinuxTitleBar.h"
#else
#include "ui/WindowsTitleBar.h"
#endif
#include "workspace/ActivityBar.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"

#include <QAction>
#include <QSettings>
#include <QStatusBar>
#include <QTabWidget>
#include <QWindow>

namespace faifocode {
namespace {
const auto kSidebarOpenSetting = QStringLiteral("sidebar/open");

// The keys the sidebar toggles name in their tooltips. The macOS band names none.
QString toggleKeys(const QAction* action) {
    if (action == nullptr || OneBandHeader::style() == HeaderStyle::MacBand)
        return {};
    return action->shortcut().toString(QKeySequence::NativeText);
}
} // namespace

void MainWindow::setupWindowChrome() {
    const HeaderStyle style = OneBandHeader::style();
    TitleBand::setMenuLayout(style == HeaderStyle::MenuBand);
    if (style == HeaderStyle::MenuBand) {
        // One band, as on macOS: no title bar and no menu bar row.
        header_ = new OneBandHeader(this);
        connect(header_, &OneBandHeader::changed, this, &MainWindow::applySidebarVisibility);
        connect(header_, &OneBandHeader::roomChanged, this, [this] {
            activityBar_->titleBand()->refresh();
            productBand_->refresh();
        });
        header_->addDragSurface(activityBar_);
        // The frame, with window buttons of its own.
#ifdef Q_OS_LINUX
        new LinuxTitleBar(this, header_);
#else
        new WindowsTitleBar(this, header_);
#endif
    } else if (style == HeaderStyle::MacBand) {
        // As in the mock: no title bar. The sidebar's band, the band over the other screens and
        // the conversation header take its place, so the content starts at the top edge.
        setWindowFlags(windowFlags() | Qt::ExpandedClientAreaHint | Qt::NoTitleBarBackgroundHint);
        setAttribute(Qt::WA_ContentsMarginsRespectsSafeArea, false);
        TitleBand::setWindowButtonsRight(mac_title_bar::windowButtonsRight());
        winId();
        mac_title_bar::placeWindowButtons(windowHandle(), TitleBand::kHeight);
    }
    sidebarOpen_ = QSettings().value(kSidebarOpenSetting, true).toBool();
    for (TitleBand* band : {activityBar_->titleBand(), productBand_}) {
        connect(band, &TitleBand::sidebarToggleClicked, sidebarAction_, &QAction::trigger);
        band->setLeadingControls(true);
        if (header_ != nullptr)
            connect(band, &TitleBand::menuRequested, header_->appMenu(),
                    qOverload<>(&AppMenu::open));
    }
    // The toggles name the keys, also after they change.
    if (header_ != nullptr)
        connect(sidebarAction_, &QAction::changed, this, &MainWindow::updateTopBand);
    else if (style == HeaderStyle::System)
        connect(sidebarAction_, &QAction::changed, this, &MainWindow::applySidebarVisibility);
    applySidebarVisibility();
}

void MainWindow::updateTopBand() {
    if (header_ == nullptr || productBand_ == nullptr)
        return;
    const bool shown = sidebarShown();
    const int reserved = header_->rightRoom();
    // The conversation header (or the header bar of the Editor and Git views) and the Atlas
    // tabs are rows of their own at the top; every other screen gets the band.
    const bool conversation = agentWorkspace_ != nullptr && agentWorkspace_->isVisibleTo(this) &&
                              !agentWorkspace_->transcriptOnly();
    const bool atlas = atlasTabs_ != nullptr && atlasTabs_->isVisibleTo(this);
    productBand_->setVisible(!conversation && !(atlas && shown));
    productBand_->setLeadingControls(!shown);
    productBand_->setToggleShown(!compactConversationWindow_ && !distractionFree_);
    const QString keys = toggleKeys(sidebarAction_);
    activityBar_->titleBand()->setSidebarKeys(keys);
    productBand_->setSidebarKeys(keys);

    // In the Chat view the content pane, when open, is the column at the right.
    const bool content = conversation && conversationViewShown_ == conversation_view::View::Chat &&
                         agentDetailPane_ != nullptr && agentDetailPane_->isVisibleTo(this);
    header_->reserveTabRow(agentDetailTabs_, content ? reserved : 0);
    header_->reserveTabRow(atlasTabs_, atlas && shown ? reserved : 0);
    header_->setEndsInTabRow(content || (atlas && shown));
    header_->setStartsInSidebar(shown);
    // The window buttons stay over the band, so a tall dialog has to fit below it.
    if (settingsModal_ != nullptr) {
        const qreal zoom = faifo::Appearance::instance().zoom();
        settingsModal_->setCardHeight(
            qMin<qreal>(780, (height() - 2 * TitleBand::bandHeight(zoom)) / zoom));
    }
    if (agentWorkspace_ != nullptr) {
        agentWorkspace_->setTitleBand(
            {{QStringLiteral("leading"), !shown},
             {QStringLiteral("buttonsRight"), header_->leftRoom()},
             {QStringLiteral("menu"), true},
             {QStringLiteral("trailing"), content ? 0 : reserved},
             {QStringLiteral("toggle"), !compactConversationWindow_ && !distractionFree_},
             {QStringLiteral("sidebarOpen"), sidebarOpen_},
             {QStringLiteral("sidebarKeys"), keys},
             {QStringLiteral("movable"), true}});
    }
}

void MainWindow::setSidebarOpen(const bool open) {
    if (open == sidebarOpen_)
        return;
    sidebarOpen_ = open;
    QSettings().setValue(kSidebarOpenSetting, open);
    applySidebarVisibility();
}

bool MainWindow::sidebarShown() const {
    return sidebarOpen_ && !compactConversationWindow_ && !distractionFree_;
}

void MainWindow::applySidebarVisibility() {
    const bool shown = sidebarShown();
    // The compact window and distraction-free mode hide the sidebar on their own; the toggle
    // has nothing to show there.
    const bool toggleAvailable = !compactConversationWindow_ && !distractionFree_;
    // In full screen macOS hides the window buttons, and the toggle moves to where they were.
    const bool buttonsShown = !isFullScreen();
    activityBar_->setVisible(shown);
    activityBar_->titleBand()->setSidebarOpen(sidebarOpen_);
    activityBar_->titleBand()->setWindowButtonsShown(buttonsShown);
    if (productBand_ != nullptr) {
        productBand_->setSidebarOpen(sidebarOpen_);
        productBand_->setWindowButtonsShown(buttonsShown);
        if (header_ == nullptr)
            productBand_->setVisible(!shown && toggleAvailable && !agentWorkspaceMode_);
    }
    if (sidebarAction_ != nullptr) {
        sidebarAction_->setText(sidebarOpen_ ? tr("Hide Sidebar") : tr("Show Sidebar"));
        sidebarAction_->setEnabled(toggleAvailable);
    }
    statusBar()->setContentsMargins(shown ? activityBar_->width() : 0, 0, 0, 0);
    if (header_ != nullptr) {
        updateTopBand();
        return;
    }
    const QString keys = toggleKeys(sidebarAction_);
    activityBar_->titleBand()->setSidebarKeys(keys);
    if (productBand_ != nullptr)
        productBand_->setSidebarKeys(keys);
    // With the sidebar hidden the conversation sits at the window's left edge, under the window
    // buttons, and its header draws the toggle after them.
    if (agentWorkspace_ != nullptr) {
        const qreal buttonsRight = TitleBand::windowButtonsRight();
        agentWorkspace_->setTitleBand(
            {{QStringLiteral("leading"), !shown},
             {QStringLiteral("buttonsRight"), buttonsShown ? buttonsRight : 0},
             {QStringLiteral("toggle"), toggleAvailable},
             {QStringLiteral("sidebarOpen"), sidebarOpen_},
             {QStringLiteral("sidebarKeys"), keys},
             {QStringLiteral("movable"), buttonsRight > 0}});
    }
}

void MainWindow::titleBandRequested(const QString& action) {
    if (action == QStringLiteral("toggle-sidebar")) {
        if (sidebarAction_ != nullptr && sidebarAction_->isEnabled())
            sidebarAction_->trigger();
    } else if (action == QStringLiteral("move")) {
        if (QWindow* handle = windowHandle())
            OneBandHeader::startMove(handle);
    } else if (action == QStringLiteral("double-click")) {
        if (header_ != nullptr)
            OneBandHeader::toggleMaximized(windowHandle());
        else
            mac_title_bar::doubleClicked(windowHandle());
    } else if (action == QStringLiteral("menu") && header_ != nullptr) {
        header_->appMenu()->open();
    }
}

} // namespace faifocode
