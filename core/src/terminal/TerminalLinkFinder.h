#pragma once

#include "terminal/TerminalLinkPolicy.h"

#include <QString>
#include <QVector>

#include <optional>

namespace faifocode {

class TerminalSession;

// Cells of one row, both ends included. The row is absolute, as in TerminalSession::cellAt.
struct TerminalCellRange final {
    int row{0};
    int firstColumn{0};
    int lastColumn{0};
};

struct TerminalLink final {
    QString target; // What the output names: an address, or a path as it is written.
    // The program gave the target apart from the text (OSC 8), so the text may say anything. Show
    // the target before opening it.
    bool hiddenTarget{false};
    bool printedHere{true};
    TerminalLinkDecision decision;
    QVector<TerminalCellRange> cells;
    QString text; // What the cells held.

    [[nodiscard]] bool covers(int row, int column) const;
};

// The link at one cell: an OSC 8 hyperlink, an http or https address, or the path of a file that
// exists. Reads one line and looks up at most maximumPathCandidates names on disk, so call it for
// the cell under the pointer while the user asks for links, never for output as it arrives.
[[nodiscard]] std::optional<TerminalLink> findTerminalLink(const TerminalSession& session, int row,
                                                           int column);

// Whether the cells still show the link; output may have replaced or moved it.
[[nodiscard]] bool terminalLinkIsCurrent(const TerminalSession& session, const TerminalLink& link);

// The decision as of now, for the click: the shell may have gone to another computer, and the file
// may be gone.
[[nodiscard]] TerminalLinkDecision decideAgain(const TerminalSession& session,
                                               const TerminalLink& link);

} // namespace faifocode
