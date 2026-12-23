#pragma once

#include <functional>

class QWidget;

namespace faifocode {

// Opens a control's tooltip when Tab or Shift+Tab reaches it, and closes it when the focus
// leaves: Qt opens a tooltip for the pointer only. `wanted` says, each time, whether there is
// something to read there; without it there always is.
void openToolTipForKeyboard(QWidget* control, std::function<bool()> wanted = {});

// Opens it now, under the control.
void openToolTip(QWidget* control);

} // namespace faifocode
