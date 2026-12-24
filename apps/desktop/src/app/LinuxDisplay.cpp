#include "app/LinuxDisplay.h"

namespace faifocode {
namespace {
constexpr auto platform = "QT_QPA_PLATFORM";
} // namespace

LinuxDisplay::LinuxDisplay() {
    // The user's own choice wins.
    if (qEnvironmentVariableIsSet(platform) || qEnvironmentVariableIsEmpty("DISPLAY"))
        return;
    // Qt tries these in order, so a DISPLAY nobody answers still leaves Wayland.
    qputenv(platform, "xcb;wayland");
    chosen_ = true;
}

LinuxDisplay::~LinuxDisplay() {
    if (chosen_)
        qunsetenv(platform);
}

} // namespace faifocode
