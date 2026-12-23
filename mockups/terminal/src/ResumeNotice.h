// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QString>

namespace faifocode {
class TerminalTab;
}

// What FaifoTerm says above a new window's text when Resume (#613) did not open the saved windows:
// `crashed` when it closed while it was opening them the last time, so it asks before it tries
// again, and `damaged` when the saved windows could not be read.
void showResumeNotice(faifocode::TerminalTab* pane, const QString& reason);
