// SPDX-License-Identifier: MPL-2.0
#pragma once

class QWindow;

// The Pro window draws into the title bar (Qt::ExpandedClientAreaHint); this moves the
// macOS window buttons to the middle of a band `bandHeight` points tall at the top of the
// sidebar, and keeps them there as the window resizes. Does nothing on other platforms.
void placeMacWindowButtons(QWindow* window, double bandHeight);

// A double-click on the band or a header, as on a title bar: the action System Settings
// chooses (Zoom by default, which fills the screen and keeps the window, not full screen).
// Elsewhere it maximizes or restores the window.
void titleBarDoubleClicked(QWindow* window);
