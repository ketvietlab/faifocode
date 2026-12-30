#include "app/DesktopWindow.h"

#include "app/MainWindow.h"
#include "ui/OneBandHeader.h"
#include "workspace/ActivityBar.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QHBoxLayout>
#include <QMenuBar>
#include <QStackedWidget>
#include <QTimer>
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

    bool holdSidebar(QWidget* workbench, ActivityBar* sidebar) override {
        // Left of the stack, over the window's whole height.
        sidebar->setParent(owner_.centralWidget());
        owner_.shell_->insertWidget(0, sidebar);
        sidebar->setVisible(false);
        for (Entry& entry : owner_.entries_)
            if (entry.workbench == workbench)
                entry.sidebar = sidebar;
        return true;
    }

  private:
    DesktopWindow& owner_;
};

DesktopWindow::DesktopWindow(ThemeManager& theme, WindowMachine machine, QWidget* parent)
    : QMainWindow(parent), theme_(theme) {
    frame_ = new Frame(*this);
    auto* central = new QWidget(this);
    shell_ = new QHBoxLayout(central);
    shell_->setContentsMargins(0, 0, 0, 0);
    shell_->setSpacing(0);
    stack_ = new QStackedWidget(central);
    stack_->setObjectName(QStringLiteral("workbenchStack"));
    shell_->addWidget(stack_, 1);
    setCentralWidget(central);
    frame_->setupChrome();
    showWorkbench(addWorkbench(std::move(machine)));
    connect(qApp, &QApplication::focusChanged, this, &DesktopWindow::keepFocusInFront);
}

DesktopWindow::~DesktopWindow() {
    // Workbenches first: their destructors still use their sidebars.
    for (const Entry& entry : std::as_const(entries_)) {
        delete entry.workbench;
        delete entry.sidebar;
    }
}

MainWindow* DesktopWindow::addWorkbench(WindowMachine machine) {
    // Listed before it is built: it hands over its sidebar while it builds.
    entries_.append(Entry{});
    const qsizetype index = entries_.size() - 1;
    auto* workbench =
        new MainWindow(theme_, std::move(machine), *frame_, stack_,
                       [this, index](MainWindow* built) { entries_[index].workbench = built; });
    stack_->addWidget(workbench);
    workbench->menuBar()->installEventFilter(this);
    connect(workbench, &QObject::destroyed, this, [this, workbench] { frame_->forget(workbench); });
    return workbench;
}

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
    for (const Entry& entry : entries_)
        if (entry.workbench != nullptr)
            all.append(entry.workbench);
    return all;
}

void DesktopWindow::showWorkbench(MainWindow* workbench) {
    if (workbench == nullptr || stack_->indexOf(workbench) < 0)
        return;
    stack_->setCurrentWidget(workbench);
    frame_->setFront(workbench);
    for (const Entry& entry : std::as_const(entries_)) {
        if (entry.workbench != nullptr)
            entry.workbench->frontChanged(entry.workbench == workbench);
    }
    // The sidebar of the workbench behind goes before the one in front shows.
    for (const Entry& entry : std::as_const(entries_))
        if (entry.workbench != workbench && entry.sidebar != nullptr)
            entry.sidebar->hide();
    syncMenus();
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
}

} // namespace faifocode
