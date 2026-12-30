// The app's windows as main() wires them (specs/003): one window lists every machine, and each
// machine has a workbench in it.
#pragma once

#include "app/DesktopWindow.h"
#include "app/MachineWindows.h"
#include "app/MainWindow.h"
#include "remote/LinuxMachines.h"
#include "workspace/ActivityBar.h"
#include "workspace/SidebarRepositoryList.h"

#include "FaifoSidebarTree.h"

#include <QSize>

namespace faifocode::testing {

inline DesktopWindow* makeShell(ThemeManager& theme, LinuxMachines& machines,
                                MachineWindows& windows, QSize size) {
    auto* shell = new DesktopWindow(theme);
    shell->setAttribute(Qt::WA_DeleteOnClose);
    shell->front()->useLinuxMachines(&machines);
    shell->resize(size);
    windows.adopt(shell);
    return shell;
}

inline DesktopWindow* shellOf(const MainWindow& workbench) {
    return qobject_cast<DesktopWindow*>(workbench.window());
}

// The sidebar list of a workbench's machine.
inline SidebarRepositoryList* sidebarListOf(const MainWindow& workbench) {
    return shellOf(workbench)->sidebar()->sections()->list(workbench.windowMachine().id);
}

// The conversation rows its machine's section shows.
inline QList<faifo::SidebarRow*> sidebarRows(const MainWindow& workbench) {
    QList<faifo::SidebarRow*> shown;
    auto* list = sidebarListOf(workbench);
    if (list == nullptr)
        return shown;
    for (auto* row : list->findChildren<faifo::SidebarRow*>())
        if (row->isVisibleTo(shellOf(workbench)))
            shown.append(row);
    return shown;
}

} // namespace faifocode::testing
