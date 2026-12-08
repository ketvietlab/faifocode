#pragma once

class QWindow;

namespace faifocode::mac_title_bar {

// Whether this platform and Qt draw the window without a title bar (macOS, Qt 6.9 or later):
// the window buttons then sit in the top band of the window's own content.
[[nodiscard]] bool supported();

// Takes the title bar away from `window` and centres the macOS window buttons in a band
// `bandHeight` points tall at the top left; keeps them there as AppKit lays them out again.
void placeWindowButtons(QWindow* window, double bandHeight);

// Where the window buttons placed there end, in points from the window's left edge. 0 where
// the window keeps its title bar.
[[nodiscard]] double windowButtonsRight();

// A double-click on a band or header that stands in for the title bar: on macOS the action
// System Settings chooses (Zoom by default, which fills the screen without full screen).
void doubleClicked(QWindow* window);

} // namespace faifocode::mac_title_bar
