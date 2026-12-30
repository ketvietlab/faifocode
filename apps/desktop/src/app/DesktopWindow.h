#pragma once

#include "app/WindowFrame.h"
#include "app/WindowMachine.h"

#include <QList>
#include <QMainWindow>
#include <QPointer>

class QStackedWidget;
class QStatusBar;
class QVBoxLayout;

namespace faifocode {

class ActivityBar;
class MainWindow;
class ThemeManager;

// The app's window (ADR 2026-12-30): the sidebar, the menu bar and a stack with one workbench
// for each machine. Only the workbench in front takes menu commands, shortcuts and focus.
class DesktopWindow final : public QMainWindow {
    Q_OBJECT

  public:
    explicit DesktopWindow(ThemeManager& theme, WindowMachine machine = {},
                           QWidget* parent = nullptr);
    ~DesktopWindow() override;

    // A further workbench, behind the one in front.
    MainWindow* addWorkbench(WindowMachine machine);
    // Takes a workbench away; the one of this computer comes to the front in its place. The
    // caller has settled its files.
    void removeWorkbench(MainWindow* workbench);
    // The workbench of a machine here, or null.
    [[nodiscard]] MainWindow* workbench(const QString& machineId) const;
    // The window's one sidebar, with a section for every machine.
    [[nodiscard]] ActivityBar* sidebar() const;
    [[nodiscard]] MainWindow* front() const;
    [[nodiscard]] QList<MainWindow*> workbenches() const;
    void showWorkbench(MainWindow* workbench);
    // Keeps a workbench's rows out of its section while the Relay fills it.
    void setRowsHeld(const MainWindow* workbench, bool held);

  signals:
    // The window agreed to close: its machines are free for another window.
    void closing();
    // Another workbench came to the front.
    void frontChanged();

  protected:
    void changeEvent(QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    class Frame;

    void syncMenus();
    void syncSidebarFooter();
    void keepFocusInFront(QWidget* before, QWidget* now);

    ThemeManager& theme_;
    // The column left of the stack: the sidebar in front, over a strip that continues the
    // status bar of its workbench.
    QWidget* side_{nullptr};
    QVBoxLayout* sideLayout_{nullptr};
    QStatusBar* sidebarFooter_{nullptr};
    QStackedWidget* stack_{nullptr};
    Frame* frame_{nullptr};
    QList<QPointer<MainWindow>> entries_;
    // The workbench frontChanged() last announced.
    QPointer<MainWindow> announcedFront_;
    QPointer<ActivityBar> bar_;
    bool menuSyncQueued_{false};
};

} // namespace faifocode
