#pragma once

#include "workspace/ActivityBar.h"

#include <QList>
#include <QString>

#include <functional>

class QWidget;

namespace faifocode {

class OneBandHeader;
struct SidebarRepository;
struct SidebarSelection;

// What a workbench asks of the window that holds it
// (specs/003-one-window-all-machines/contracts/window-and-workbench.md). A workbench never calls
// the window itself; this header includes no window header.
//
// What a workbench behind sets is kept and applied when it comes to the front. A change to the
// window's size or state from a workbench behind is ignored.
class WorkbenchHost {
  public:
    virtual ~WorkbenchHost() = default;

    // Brings this workbench, and its window, to the front.
    virtual void show(QWidget* workbench) = 0;
    [[nodiscard]] virtual bool isInFront(const QWidget* workbench) const = 0;
    virtual void setTitle(const QWidget* workbench, const QString& title) = 0;
    virtual void setModified(const QWidget* workbench, bool modified) = 0;
    virtual void setFilePath(const QWidget* workbench, const QString& path) = 0;

    // The window's one sidebar once a workbench holds it; null before, and in a window of its own.
    [[nodiscard]] virtual ActivityBar* sharedSidebar() const { return nullptr; }
    // The machine the workbench belongs to: its rows go to that section of the sidebar.
    virtual void setMachineId(const QWidget* workbench, const QString& machineId) = 0;

    // Which sidebar destination is lit. Kept, applied when in front.
    virtual void setMode(const QWidget* workbench, ActivityBar::Mode mode) = 0;
    // The rows of the workbench's section of the sidebar, its open row marked. Applied at once.
    virtual void setRepositories(const QWidget* workbench,
                                 const QList<SidebarRepository>& repositories) = 0;
    // Changes the open row without new rows. Kept: only the workbench in front has a selected row.
    virtual void setSelection(const QWidget* workbench, const SidebarSelection& selection) = 0;
    // Closes the window, which asks every workbench first; this also quits.
    virtual void close() = 0;

    virtual void setCompact(const QWidget* workbench, bool compact) = 0;
    virtual void setFullScreen(const QWidget* workbench, bool fullScreen) = 0;

    [[nodiscard]] virtual bool isFullScreen() const = 0;
    // The window's own size, sidebar included.
    [[nodiscard]] virtual int width() const = 0;
    [[nodiscard]] virtual int height() const = 0;
    // The parent of every dialog of a workbench.
    [[nodiscard]] virtual QWidget* dialogParent() const = 0;

    // Runs a dialog that no press of the user opens: now for the workbench in front, else when
    // it comes to the front.
    virtual void ask(const QWidget* workbench, std::function<void()> question) = 0;

    // The band the window draws over its top; null where the system draws the title bar.
    [[nodiscard]] virtual OneBandHeader* header() const = 0;
    // A press on the empty band moves the window; a double-click does what the system's does.
    virtual void startMove() = 0;
    virtual void doubleClickBand() = 0;
    // Takes the workbench's sidebar. Returns false when it stays in the workbench's own layout.
    virtual bool holdSidebar(QWidget* workbench, ActivityBar* sidebar) = 0;
};

} // namespace faifocode
