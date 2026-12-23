// SPDX-License-Identifier: MPL-2.0
#pragma once

class QWidget;

namespace faifo {
class Dialog;
}

// Asks for the name to save the open windows under (#612). A name that is taken turns Save into
// Replace, which has to be pressed as well.
faifo::Dialog* askForGroupName(QWidget* window, int windows, int tabs);
