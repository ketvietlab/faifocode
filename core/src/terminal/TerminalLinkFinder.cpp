#include "terminal/TerminalLinkFinder.h"

#include "terminal/TerminalLinkText.h"
#include "terminal/TerminalSession.h"

#include <algorithm>

namespace faifocode {
namespace {

QString textOf(const TerminalSession& session, const QVector<TerminalCellRange>& cells) {
    QString text;
    for (const TerminalCellRange& range : cells)
        text += session.textInColumns(range.row, range.firstColumn, range.lastColumn);
    return text;
}

QVector<TerminalCellRange> cellsOf(const TerminalSession& session, const TerminalWrappedLine& line,
                                   const TerminalTextSpan& span) {
    QVector<TerminalCellRange> cells;
    for (qsizetype index = span.start; index < span.end; ++index) {
        const int row = line.rows.at(index);
        const int column = line.columns.at(index);
        const int last = column + (TerminalSession::isWide(session.cellAt(row, column)) ? 1 : 0);
        if (cells.isEmpty() || cells.constLast().row != row)
            cells.append({row, column, last});
        else
            cells.last().lastColumn = last;
    }
    return cells;
}

TerminalLinkPlace placeOf(const TerminalSession& session) {
    return {session.currentDirectory(), session.machineName()};
}

TerminalLink linkFor(const TerminalSession& session, const TerminalWrappedLine& line,
                     const TerminalTextSpan& span, const QString& target,
                     const TerminalLinkDecision& decision) {
    TerminalLink link;
    link.target = target;
    link.decision = decision;
    link.cells = cellsOf(session, line, span);
    link.text = textOf(session, link.cells);
    return link;
}

} // namespace

bool TerminalLink::covers(const int row, const int column) const {
    return std::any_of(cells.cbegin(), cells.cend(), [=](const TerminalCellRange& range) {
        return range.row == row && column >= range.firstColumn && column <= range.lastColumn;
    });
}

std::optional<TerminalLink> findTerminalLink(const TerminalSession& session, const int row,
                                             const int column) {
    if (const auto hyperlink = session.hyperlinkAt(row, column)) {
        TerminalLink link;
        link.target = hyperlink->target;
        link.hiddenTarget = true;
        link.printedHere = hyperlink->printedHere;
        link.cells = hyperlink->cells;
        link.text = textOf(session, link.cells);
        link.decision = decideAgain(session, link);
        return link;
    }

    const TerminalWrappedLine line = session.wrappedLineAt(row);
    const qsizetype index = line.indexAt(row, column);
    if (index < 0 || line.text.at(index).isSpace())
        return std::nullopt;
    if (const auto span = webAddressAt(line.text, index)) {
        const QString address = line.text.sliced(span->start, span->end - span->start);
        return linkFor(session, line, *span, address,
                       decideTerminalUrl(address, {{}, session.machineName()}));
    }
    const TerminalLinkPlace place = placeOf(session);
    if (!place.filesAreHere())
        return std::nullopt;
    for (const auto& candidate : pathCandidatesAt(line.text, index, line.rowStarts)) {
        TerminalLinkDecision decision = decideTerminalPath(candidate.path, place);
        if (!decision.opens())
            continue;
        decision.target.line = candidate.line;
        decision.target.column = candidate.column;
        return linkFor(session, line, candidate.span, candidate.path, decision);
    }
    return std::nullopt;
}

bool terminalLinkIsCurrent(const TerminalSession& session, const TerminalLink& link) {
    return textOf(session, link.cells) == link.text;
}

TerminalLinkDecision decideAgain(const TerminalSession& session, const TerminalLink& link) {
    const TerminalLinkPlace place = placeOf(session);
    if (link.hiddenTarget)
        // The machine is the terminal's whoever printed the link; only the directory is in doubt.
        return decideTerminalUrl(link.target,
                                 link.printedHere ? place : TerminalLinkPlace{{}, place.machine});
    if (!link.decision.opens() || link.decision.target.kind != TerminalLinkTarget::Kind::File)
        return link.decision;
    // The file that was shown, even if the shell has changed its directory since.
    TerminalLinkDecision decision = decideTerminalPath(link.decision.target.path, place);
    decision.target.line = link.decision.target.line;
    decision.target.column = link.decision.target.column;
    return decision;
}

} // namespace faifocode
