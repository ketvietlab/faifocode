// The part of TerminalSession that answers for commands as blocks: which one is where, what it
// printed, and the mark each one has.
#include "terminal/TerminalSession.h"

#include "terminal/VtermLineInfo.h"

#include <algorithm>

namespace faifocode {

QVector<TerminalCommand> TerminalSession::commandsInRows(const int firstRow,
                                                         const int lastRow) const {
    QVector<TerminalCommand> found;
    if (alternateScreen_)
        return found;
    const qint64 first = firstLine_ + firstRow;
    const qint64 last = firstLine_ + lastRow;
    for (const TerminalCommandLog::Record& record : commands_.records()) {
        const bool runs = !record.finishedAt.isValid();
        if (record.firstLine() <= last &&
            (runs || std::max(record.outputEndLine, record.firstLine() + 1) > first))
            found.append(describe(record));
    }
    return found;
}

std::optional<TerminalCommand> TerminalSession::commandBefore(const qint64 line) const {
    if (alternateScreen_)
        return std::nullopt;
    const auto& records = commands_.records();
    const auto found = std::find_if(records.crbegin(), records.crend(), [line](const auto& record) {
        return record.firstLine() <= line;
    });
    return found == records.crend() ? std::nullopt : std::optional(describe(*found));
}

std::optional<TerminalCommand> TerminalSession::commandAtLine(const qint64 line) const {
    const std::optional<TerminalCommand> command = commandBefore(line);
    return command && line - firstLine_ < command->endRow() ? command : std::nullopt;
}

std::optional<TerminalCommand> TerminalSession::command(const quint64 id) const {
    const auto& records = commands_.records();
    const auto record = std::find_if(records.crbegin(), records.crend(),
                                     [id](const auto& candidate) { return candidate.id == id; });
    return record == records.crend() ? std::nullopt : std::optional(describe(*record));
}

std::optional<TerminalCommandBlock> TerminalSession::commandBlock(const quint64 id) const {
    const std::optional<TerminalCommand> found = command(id);
    if (!found)
        return std::nullopt;
    TerminalCommandBlock block{*found, {}, machineName()};
    if (found->outputEndRow > found->outputRow)
        block.output =
            printedText(found->outputRow, 0, found->outputEndRow - 1, found->outputEndColumn - 1);
    return block;
}

bool TerminalSession::promptKeepsLineBreaks() {
    return !pasteModeLeftOn_ && bracketedPasteEnabled();
}

// The place after the last character of output, for a mark that says the command ended.
TerminalCommandLog::Position TerminalSession::outputEnd() const {
    TerminalCommandLog::Position at = cursorLine();
    if (faifocode_vterm_cursor_after_last_column(vterm_obtain_state(terminal_)) != 0) {
        at.column = columns_;
        return at;
    }
    // After output without a final line break, zsh prints % (# for root) and spaces up to the next
    // row, then marks the end there. A wrap that leaves spaces behind and an empty row is its
    // trace.
    const int row = static_cast<int>(at.line - firstLine_);
    if (at.column != 0 || !primaryRowContinues(row) ||
        cellAt(row - 1, columns_ - 1).chars[0] != static_cast<uint32_t>(' '))
        return at;
    const QString above = lineText(row - 1);
    if (!above.endsWith(QLatin1Char('%')) && !above.endsWith(QLatin1Char('#')))
        return at;
    int column = columns_ - 1;
    while (column > 0 && cellAt(row - 1, column).chars[0] == static_cast<uint32_t>(' '))
        --column;
    return {at.line - 1, column};
}

void TerminalSession::markCommands() {
    const auto& records = commands_.records();
    if (records.empty() || records.back().id <= lastMarkedCommand_)
        return;
    for (const TerminalCommandLog::Record& record : records) {
        if (record.id <= lastMarkedCommand_ || record.promptLine < firstLine_)
            continue;
        // Return marks the first row of a wrapped line, which can be above the prompt's.
        qint64 first = record.promptLine;
        while (primaryRowContinues(static_cast<int>(first - firstLine_)))
            --first;
        marks_.addCommand(record.promptLine, first,
                          std::max(record.outputLine, record.promptLine + 1));
    }
    lastMarkedCommand_ = records.back().id;
}

} // namespace faifocode
