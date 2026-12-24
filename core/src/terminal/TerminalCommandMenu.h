#pragma once

#include <functional>

class QMenu;

namespace faifocode {

class TerminalView;
struct TerminalCommand;

// Adds what can be done with `command` to `menu`, then the actions of the view's host.
void addTerminalCommandActions(QMenu* menu, TerminalView& view, const TerminalCommand& command);
// What the host does with the selection; disabled without one, and nothing when it does nothing.
void addTerminalSelectionActions(QMenu* menu, TerminalView& view);

// Adds a Command submenu with the same items for the current command of the view `view` returns
// when the submenu opens, which may be none.
void addTerminalCommandMenu(QMenu* menu, const std::function<TerminalView*()>& view);

} // namespace faifocode
