#pragma once

#include <QString>

namespace faifocode {

// Qt has a native file dialog of its own for GTK desktops only. On KDE and others the desktop's
// dialog is reached through xdg-desktop-portal, which Qt uses when that platform theme is
// chosen, so it is chosen when the portal is there; without one Qt's own dialog stays.
//
// Create before QApplication and drop after it: the choice is an environment variable, which
// the terminals and agents the app starts must not inherit.
class LinuxFileDialogs final {
  public:
    LinuxFileDialogs();
    ~LinuxFileDialogs();
    Q_DISABLE_COPY_MOVE(LinuxFileDialogs)

    // Whether Qt already uses GTK's dialog on `currentDesktop` (XDG_CURRENT_DESKTOP).
    [[nodiscard]] static bool hasGtkDialogs(const QString& currentDesktop);
    // Version of the desktop's file chooser portal, 0 when there is none.
    [[nodiscard]] static uint fileChooserPortalVersion();

  private:
    bool chosen_{false};
};

} // namespace faifocode
