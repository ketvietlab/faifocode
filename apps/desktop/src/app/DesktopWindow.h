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
    [[nodiscard]] MainWindow* front() const;
    [[nodiscard]] QList<MainWindow*> workbenches() const;
    void showWorkbench(MainWindow* workbench);

  protected:
    void changeEvent(QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    class Frame;
    struct Entry {
        QPointer<MainWindow> workbench;
        QPointer<QWidget> sidebar;
    };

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
    QList<Entry> entries_;
    bool menuSyncQueued_{false};
};

} // namespace faifocode
