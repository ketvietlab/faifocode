// SPDX-License-Identifier: MPL-2.0
#include "MacTitleBar.h"

#include <QWindow>

void placeMacWindowButtons(QWindow*, double) {}

void titleBarDoubleClicked(QWindow* window) {
    if (!window)
        return;
    if (window->visibility() == QWindow::Maximized)
        window->showNormal();
    else
        window->showMaximized();
}
