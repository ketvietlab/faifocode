// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QString>

class QMenuBar;
class QWidget;

namespace faifocode {
class TerminalTab;
}

// Adds the Window menu with the window groups (#612) to a terminal window's menu bar.
void addGroupMenu(QMenuBar* bar, QWidget* window);
// Says in the pane that its saved folder is gone and the home folder was opened instead.
void showLostFolder(faifocode::TerminalTab* pane, const QString& folder);
