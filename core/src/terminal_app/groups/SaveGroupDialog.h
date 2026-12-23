#pragma once

class QWidget;

namespace faifo {
class Dialog;
}

namespace faifocode {

class WindowGroupStore;
struct TerminalArrangement;

// Asks for the name to save `arrangement` under. A name that is taken turns Save into Replace,
// which has to be pressed as well. One window asks once at a time.
faifo::Dialog* askForGroupName(QWidget* window, WindowGroupStore& groups,
                               const TerminalArrangement& arrangement);

} // namespace faifocode
