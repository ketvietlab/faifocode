// SPDX-License-Identifier: MPL-2.0
// Pointer and keyboard checks of the review, attention, pull request, worktree, rewind and team
// context flows, run by --check-state on the states that start them.
#pragma once

#include <QString>

class QQuickItem;
class QQuickWindow;

// The first visible item with this object name, depth first.
QQuickItem* findVisibleItem(QQuickItem* root, const QString& name);

// Runs the check that belongs to the state. True when it passes, or when there is none.
bool checkWorkflow(QQuickWindow* window, const QString& screen, const QString& state);
