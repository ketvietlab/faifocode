#include "agent/AgentWorkspaceView.h"
#include "app/MainWindow.h"
#include "app/WorkbenchHost.h"
#include "ui/AppMenu.h"
#include "ui/MacTitleBar.h"
#include "ui/OneBandHeader.h"
#include "ui/TitleBand.h"
#include "workspace/ActivityBar.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"

#include <QAction>
#include <QSettings>
#include <QStatusBar>
#include <QTabWidget>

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

// The band and window buttons are the window's (WindowFrame); this places the workbench under
// them.
void MainWindow::setupWindowChrome() {
    const HeaderStyle style = OneBandHeader::style();
    header_ = host_->header();
    // The window holds the sidebar beside its stack; a window of its own keeps it here.
    sidebarInWindow_ = host_->holdSidebar(this, activityBar_);
    if (header_ != nullptr) {
        connect(header_, &OneBandHeader::changed, this, &MainWindow::applySidebarVisibility);
        connect(header_, &OneBandHeader::roomChanged, this, [this] {
            activityBar_->titleBand()->refresh();
            productBand_->refresh();
        });
        // Once: the window's one sidebar is every workbench's.
        if (!activityBar_->property("dragSurface").toBool()) {
            activityBar_->setProperty("dragSurface", true);
            header_->addDragSurface(activityBar_);
        }
    }
    sidebarOpen_ = QSettings().value(kSidebarOpenSetting, true).toBool();
    for (TitleBand* band : {activityBar_->titleBand(), productBand_}) {
        connect(band, &TitleBand::sidebarToggleClicked, this, [this] {
            if (host_->isInFront(this))
                sidebarAction_->trigger();
        });
        band->setLeadingControls(true);
        if (header_ != nullptr)
            connect(band, &TitleBand::menuRequested, this, [this] {
                if (host_->isInFront(this))
                    header_->appMenu()->open();
            });
    }
    // The toggles name the keys, also after they change.
    if (header_ != nullptr)
        connect(sidebarAction_, &QAction::changed, this, &MainWindow::updateTopBand);
    else if (style == HeaderStyle::System)
        connect(sidebarAction_, &QAction::changed, this, &MainWindow::applySidebarVisibility);
    applySidebarVisibility();
}

void MainWindow::updateTopBand() {
    // The title band is the window's: only the workbench in front arranges it.
    if (header_ == nullptr || productBand_ == nullptr || !host_->isInFront(this))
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
            qMin<qreal>(780, (host_->height() - 2 * TitleBand::bandHeight(zoom)) / zoom));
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

// Open or closed is the window's, and every window starts from the last choice.
void MainWindow::syncSidebarOpen() {
    if (sidebarInWindow_)
        sidebarOpen_ = QSettings().value(kSidebarOpenSetting, true).toBool();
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
    const bool buttonsShown = !host_->isFullScreen();
    // A sidebar the window holds shows what the workbench in front wants of it.
    const bool ownsSidebar = !sidebarInWindow_ || host_->isInFront(this);
    if (ownsSidebar) {
        activityBar_->setVisible(shown);
        activityBar_->titleBand()->setSidebarOpen(sidebarOpen_);
        activityBar_->titleBand()->setWindowButtonsShown(buttonsShown);
    }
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
    statusBar()->setContentsMargins(shown && !sidebarInWindow_ ? activityBar_->width() : 0, 0, 0,
                                    0);
    if (header_ != nullptr) {
        updateTopBand();
        return;
    }
    const QString keys = toggleKeys(sidebarAction_);
    if (ownsSidebar)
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
        host_->startMove();
    } else if (action == QStringLiteral("double-click")) {
        host_->doubleClickBand();
    } else if (action == QStringLiteral("menu") && header_ != nullptr) {
        header_->appMenu()->open();
    }
}

} // namespace faifocode
