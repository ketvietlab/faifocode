#pragma once

#include <functional>

class QMenu;

namespace faifocode {

class TerminalView;

// Adds the Marks and Bookmarks submenus to `menu`. They act on the view `view` returns when an
// item is chosen, which may be none. `shortcuts` is for a menu bar, whose keys work while the
// menu is closed.
void addTerminalMarkMenus(QMenu* menu, const std::function<TerminalView*()>& view, bool shortcuts);

} // namespace faifocode
