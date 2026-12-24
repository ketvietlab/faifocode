#pragma once

#include <QString>

namespace faifocode {

// In a Wayland session the app is an X11 client (XWayland) when the session offers one: there the
// chat views, which are windows embedded in the main window, get the keyboard and the input method
// from Qt itself. Without X11 it is a native Wayland client and EmbeddedWindowInput does that.
//
// Create before QApplication and drop after it: the choice is an environment variable, which the
// terminals and agents the app starts must not inherit.
class LinuxDisplay final {
  public:
    LinuxDisplay();
    ~LinuxDisplay();
    Q_DISABLE_COPY_MOVE(LinuxDisplay)

  private:
    bool chosen_{false};
};

} // namespace faifocode
