#include "app/DesktopWindow.h"

#include "app/MainWindow.h"
#include "ui/OneBandHeader.h"
#include "workspace/ActivityBar.h"
#include "workspace/SidebarSections.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QHBoxLayout>
#include <QMenuBar>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTimer>
#include <QVBoxLayout>
#include <QWindowStateChangeEvent>

#include <algorithm>

namespace faifocode {

class DesktopWindow::Frame final : public WindowFrame {
  public:
    explicit Frame(DesktopWindow& window) : WindowFrame(&window), owner_(window) {}

    void show(QWidget* workbench) override {
        owner_.showWorkbench(qobject_cast<MainWindow*>(workbench));
        WindowFrame::show(workbench);
    }

    [[nodiscard]] ActivityBar* sharedSidebar() const override { return owner_.bar_; }

    bool holdSidebar(QWidget* workbench, ActivityBar* sidebar) override {
        // Left of the stack, over the window's whole height.
        WindowFrame::holdSidebar(workbench, sidebar);
        if (owner_.bar_ == sidebar)
            return true;
        owner_.bar_ = sidebar;
        sidebar->setParent(owner_.side_);
        owner_.sideLayout_->insertWidget(0, sidebar, 1);
        sidebar->setVisible(false);
        sidebar->installEventFilter(&owner_);
        return true;
    }

  private:
    DesktopWindow& owner_;
};

DesktopWindow::DesktopWindow(ThemeManager& theme, WindowMachine machine, QWidget* parent)
    : QMainWindow(parent), theme_(theme) {
    frame_ = new Frame(*this);
    auto* central = new QWidget(this);
    auto* shell = new QHBoxLayout(central);
    shell->setContentsMargins(0, 0, 0, 0);
    shell->setSpacing(0);
    side_ = new QWidget(central);
    side_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    sideLayout_ = new QVBoxLayout(side_);
    sideLayout_->setContentsMargins(0, 0, 0, 0);
    sideLayout_->setSpacing(0);
    sidebarFooter_ = new QStatusBar(side_);
    sidebarFooter_->setSizeGripEnabled(false);
    sidebarFooter_->hide();
    sideLayout_->addWidget(sidebarFooter_);
    side_->hide();
    shell->addWidget(side_);
    stack_ = new QStackedWidget(central);
    stack_->setObjectName(QStringLiteral("workbenchStack"));
    shell->addWidget(stack_, 1);
    setCentralWidget(central);
    frame_->setupChrome();
    showWorkbench(addWorkbench(std::move(machine)));
    connect(qApp, &QApplication::focusChanged, this, &DesktopWindow::keepFocusInFront);
}

DesktopWindow::~DesktopWindow() {
    // Workbenches first: their destructors still use the sidebar. Those taken away and still
    // waiting for their deferred deletion are in the stack too.
    for (const auto& workbench : std::as_const(entries_))
        delete workbench;
    qDeleteAll(stack_->findChildren<MainWindow*>(Qt::FindDirectChildrenOnly));
    delete bar_;
}

MainWindow* DesktopWindow::addWorkbench(WindowMachine machine) {
    // Its section exists before it does: it connects to the section's list while it builds.
    if (bar_ != nullptr && bar_->sections()->list(machine.id) == nullptr) {
        auto sections = bar_->sections()->sections();
        sections.append({.id = machine.id,
                         .name = machine.name,
                         .route = SidebarSection::Route::Ssh,
                         .canAddRepository = true});
        bar_->sections()->setSections(sections);
    }
    auto* workbench = new MainWindow(theme_, std::move(machine), *frame_, stack_,
                                     [this](MainWindow* built) { entries_.append(built); });
    stack_->addWidget(workbench);
    workbench->statusBar()->installEventFilter(this);
    workbench->menuBar()->installEventFilter(this);
    connect(workbench, &QObject::destroyed, this, [this, workbench] { frame_->forget(workbench); });
    if (stack_->currentWidget() != workbench) {
        workbench->frontChanged(false);
        syncMenus();
    }
    return workbench;
}

void DesktopWindow::removeWorkbench(MainWindow* workbench) {
    if (workbench == nullptr || stack_->indexOf(workbench) < 0 || workbench == entries_.value(0))
        return;
    if (front() == workbench)
        showWorkbench(entries_.value(0));
    entries_.removeAll(workbench);
    stack_->removeWidget(workbench);
    workbench->hide();
    frame_->forget(workbench);
    // Its own signals may be what asked for this.
    workbench->deleteLater();
}

void DesktopWindow::setRowsHeld(const MainWindow* workbench, const bool held) {
    frame_->setRowsHeld(workbench, held);
}

MainWindow* DesktopWindow::workbench(const QString& machineId) const {
    for (MainWindow* each : workbenches())
        if (each->windowMachine().id == machineId)
            return each;
    return nullptr;
}

ActivityBar* DesktopWindow::sidebar() const { return bar_; }

// Work that ends in a workbench behind may call setFocus(); the keys stay with the one in front.
void DesktopWindow::keepFocusInFront(QWidget* before, QWidget* now) {
    const auto behind = [this](QWidget* widget) {
        const MainWindow* shown = front();
        return widget != nullptr && shown != nullptr && stack_->isAncestorOf(widget) &&
               widget != shown && !shown->isAncestorOf(widget);
    };
    if (!behind(now))
        return;
    if (before != nullptr && !behind(before))
        before->setFocus();
    else
        now->clearFocus();
}

MainWindow* DesktopWindow::front() const {
    return qobject_cast<MainWindow*>(stack_->currentWidget());
}

QList<MainWindow*> DesktopWindow::workbenches() const {
    QList<MainWindow*> all;
    for (const auto& workbench : entries_)
        if (workbench != nullptr)
            all.append(workbench);
    return all;
}

void DesktopWindow::showWorkbench(MainWindow* workbench) {
    if (workbench == nullptr || stack_->indexOf(workbench) < 0)
        return;
    stack_->setCurrentWidget(workbench);
    frame_->setFront(workbench);
    // Those behind first, so that the one in front has the last word on the shared sidebar.
    for (MainWindow* each : workbenches())
        if (each != workbench)
            each->frontChanged(false);
    workbench->frontChanged(true);
    syncSidebarFooter();
    syncMenus();
    if (announcedFront_ != workbench) {
        announcedFront_ = workbench;
        emit frontChanged();
    }
}

void DesktopWindow::syncSidebarFooter() {
    const MainWindow* workbench = front();
    if (workbench == nullptr || bar_ == nullptr) {
        side_->hide();
        return;
    }
    const QStatusBar* bar = workbench->statusBar();
    side_->setVisible(!bar_->isHidden());
    sidebarFooter_->setFixedHeight(bar->isVisible() ? bar->height() : bar->sizeHint().height());
    sidebarFooter_->setVisible(!bar->isHidden());
}

// The window's menu bar has no menus of its own: it shows those of the workbench in front.
// On macOS a workbench that keeps a native menu bar of its own leaves the system menu empty
// after the first switch.
void DesktopWindow::syncMenus() {
    menuSyncQueued_ = false;
    const MainWindow* workbench = front();
    if (workbench == nullptr)
        return;
    // macOS merges these into the application menu and keeps them there when their menu
    // leaves the menu bar, so those of a workbench behind are hidden.
    for (MainWindow* each : workbenches())
        for (QAction* action : each->findChildren<QAction*>())
            if (action->menuRole() == QAction::ApplicationSpecificRole)
                action->setVisible(each == workbench);
    menuBar()->clear();
    menuBar()->addActions(workbench->menuBar()->actions());
}

bool DesktopWindow::eventFilter(QObject* watched, QEvent* event) {
    if ((event->type() == QEvent::ActionAdded || event->type() == QEvent::ActionRemoved) &&
        front() != nullptr && watched == front()->menuBar() && !menuSyncQueued_) {
        menuSyncQueued_ = true;
        QTimer::singleShot(0, this, &DesktopWindow::syncMenus);
    }
    switch (event->type()) {
    case QEvent::ShowToParent:
    case QEvent::HideToParent:
    case QEvent::Resize:
    // The first size of a status bar comes while it still counts as hidden.
    case QEvent::Show:
        syncSidebarFooter();
        break;
    default:
        break;
    }
    return QMainWindow::eventFilter(watched, event);
}

void DesktopWindow::changeEvent(QEvent* event) {
    QMainWindow::changeEvent(event);
    if (event->type() != QEvent::WindowStateChange)
        return;
    const auto previous = static_cast<QWindowStateChangeEvent*>(event)->oldState();
    for (MainWindow* workbench : workbenches())
        workbench->windowStateChanged(previous);
}

void DesktopWindow::closeEvent(QCloseEvent* event) {
    for (MainWindow* workbench : workbenches()) {
        if (!workbench->confirmDocumentsBeforeQuit()) {
            event->ignore();
            return;
        }
    }
    event->accept();
    emit closing();
}

} // namespace faifocode
