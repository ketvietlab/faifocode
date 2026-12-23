// The part of TerminalSession that acts on lines: the user's marks, and rows that a program or
// "Clear to Previous Mark" moves or deletes.
#include "terminal/TerminalSession.h"

#include "terminal/VtermLineInfo.h"

#include <algorithm>
#include <utility>

namespace faifocode {

TerminalMarks& TerminalSession::marks() noexcept { return marks_; }

std::optional<qint64> TerminalSession::currentLine() const {
    if (alternateScreen_)
        return std::nullopt;
    const VTermState* state = vterm_obtain_state(terminal_);
    int row = cursor_.row;
    while (row > 0 && faifocode_vterm_primary_row_continues(state, row) != 0)
        --row;
    return firstScreenLine() + row;
}

bool TerminalSession::removeLinesBeforeCursor(const qint64 line) {
    const std::optional<qint64> end = currentLine();
    const qint64 start = std::max(line, firstLine_);
    if (!end || start >= *end || faifocode_vterm_between_sequences(terminal_) == 0)
        return false;

    // The part on the screen: delete its rows, which moves the cursor's line up, and put the
    // cursor back on it. The deleted rows do not go to the history.
    const qint64 top = firstScreenLine();
    const int screenRow = static_cast<int>(std::max<qint64>(0, start - top));
    const int count = static_cast<int>(*end - top) - screenRow;
    if (count > 0) {
        const QByteArray bytes =
            QByteArrayLiteral("\x1b[r\x1b[") + QByteArray::number(screenRow + 1) + ";1H\x1b[" +
            QByteArray::number(count) + "M\x1b[" + QByteArray::number(cursor_.row - count + 1) +
            ';' + QByteArray::number(cursor_.col + 1) + 'H';
        keepScrolledRows_ = false;
        vterm_input_write(terminal_, bytes.constData(), static_cast<size_t>(bytes.size()));
        vterm_screen_flush_damage(screen_);
        keepScrolledRows_ = true;
    }
    if (start < top) {
        history_.remove(start - firstLine_, top - start);
        noteMovedLines(TerminalLineMap::moved({{start, -1}, {top, start}}));
    }
    if (start <= top && !history_.isEmpty())
        history_.last().wraps = false;
    emitMarkChanges();
    emit contentChanged();
    return true;
}

void TerminalSession::noteMovedLines(const TerminalLineMap& map) {
    commands_.moveLines(map);
    movedLines_.append(map);
}

int TerminalSession::moveRectCallback(const VTermRect destination, const VTermRect source,
                                      void* user) {
    auto* session = static_cast<TerminalSession*>(user);
    const int pushed = std::exchange(session->pushedRows_, 0);
    const int up = source.start_row - destination.start_row;
    // Of rows that scroll together only the last still has its flag when it is pushed. A row that
    // is written to its end usually wraps.
    for (int above = 2; above <= pushed && above <= session->history_.size(); ++above) {
        HistoryRow& row = session->history_[session->history_.size() - above];
        row.wraps = !row.cells.isEmpty() && row.cells.constLast().chars[0] != 0U;
    }
    // 1 means handled: every change redraws the view, so libvterm need not report the damage.
    if (session->alternateScreen_ || up == 0 || destination.start_col != 0 ||
        destination.end_col != session->columns_)
        return 1;
    // Ordinary scrolling: each row that moved up also has one more row of history above it.
    if (pushed == up && source.end_row == session->rows_)
        return 1;

    const qint64 newTop = session->firstScreenLine();
    const qint64 oldTop = newTop - pushed;
    QVector<TerminalLineMap::Block> blocks;
    if (up > 0) {
        // Rows that went to the history keep their ids; other overwritten rows are gone.
        const int firstGone = std::max(pushed, destination.start_row);
        if (firstGone < source.start_row)
            blocks.append({oldTop + firstGone, -1});
        blocks.append({oldTop + source.start_row, newTop + destination.start_row});
        blocks.append({oldTop + source.end_row, newTop + source.end_row});
    } else {
        blocks.append({oldTop + source.start_row, newTop + destination.start_row});
        blocks.append({oldTop + source.end_row, -1});
        blocks.append({oldTop + destination.end_row, newTop + destination.end_row});
    }
    session->noteMovedLines(TerminalLineMap::moved(blocks));
    return 1;
}

} // namespace faifocode
