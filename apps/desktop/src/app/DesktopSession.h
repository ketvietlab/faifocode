#pragma once

#include <QString>

namespace faifocode {

// The display this process's windows open on. One user can have several desktop sessions on Linux,
// and they share the runtime directory: a request between processes stays on its own display, or
// it raises a window nobody here can see. Empty on macOS and Windows.
[[nodiscard]] inline QString desktopSessionDisplay() {
#ifdef Q_OS_LINUX
    const QString wayland = qEnvironmentVariable("WAYLAND_DISPLAY");
    return wayland.isEmpty() ? qEnvironmentVariable("DISPLAY") : wayland;
#else
    return {};
#endif
}

} // namespace faifocode
