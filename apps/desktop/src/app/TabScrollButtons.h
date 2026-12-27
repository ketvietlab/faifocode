#pragma once

class QTabBar;

namespace faifocode {

class ThemeManager;

// Gives the two scroll buttons QTabBar owns the kit's small icon button look. Under the
// application's button padding they outgrow the room QTabBar lays out for them and overlap.
void installKitTabScrollButtons(QTabBar& tabBar, ThemeManager& theme);

} // namespace faifocode
