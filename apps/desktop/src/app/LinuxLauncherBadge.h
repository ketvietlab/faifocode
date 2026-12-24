#pragma once

#include <QDBusMessage>

namespace faifocode {

// The count on the app's taskbar or dock entry, as the Unity LauncherEntry signal that KDE
// Plasma, Dash to Dock and others read. Qt's own setBadgeNumber() puts the application name in
// the object path, and "FaifoCode Pro" has a space, which D-Bus does not allow there.
[[nodiscard]] QDBusMessage launcherBadgeUpdate(int count);
void setLinuxLauncherBadge(int count);

} // namespace faifocode
