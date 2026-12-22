#include "terminal/TerminalSession.h"

#include "terminal/VTermRows.h"

#include <algorithm>
#include <utility>

// Line numbers, and what happens to them when the terminal moves rows. Output that scrolls into
// the history and history that is trimmed or cleared leave the numbers alone; a reflow, inserted
// and deleted lines, and an erased screen do not.

namespace faifocode {

qint64 TerminalSession::firstLine() const noexcept { return firstLine_; }

qint64 TerminalSession::screenTopLine() const noexcept { return firstLine_ + history_.size(); }

TerminalMarks& TerminalSession::marks() noexcept { return marks_; }

void TerminalSession::dropHistory(const int lineCount) {
    history_.remove(0, lineCount);
    firstLine_ += lineCount;
    marks_.dropBefore(firstLine_);
}

void TerminalSession::moveLines(const TerminalLineMap& map) {
    marks_.moveLines(map);
    emit linesMoved(map);
}

std::optional<qint64> TerminalSession::cursorLine() const {
    if (alternateScreen_)
        return std::nullopt;
    int row = cursor_.row;
    while (row > 0 && faifocode_vterm_primary_row_continues(terminal_, row) != 0)
        --row;
    return screenTopLine() + row;
}

bool TerminalSession::removeLinesBeforeCursor(const qint64 line) {
    const std::optional<qint64> end = cursorLine();
    const qint64 start = std::max(line, firstLine_);
    if (!end || start >= *end || faifocode_vterm_between_sequences(terminal_) == 0)
        return false;

    // The part on the screen: delete its rows, which moves the cursor's line up, and put the
    // cursor back on it. The deleted rows do not go to the history.
    const qint64 top = screenTopLine();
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
        const qint64 removed = top - start;
        history_.remove(start - firstLine_, removed);
        moveLines([start, top, removed](const qint64 old) {
            return old < start ? old : old < top ? qint64{-1} : old - removed;
        });
    }
    emit contentChanged();
    return true;
}

QVector<bool> TerminalSession::continuationRows() const {
    QVector<bool> rows(rows_);
    for (int row = 0; row < rows_; ++row)
        rows[row] = faifocode_vterm_primary_row_continues(terminal_, row) != 0;
    return rows;
}

void TerminalSession::resizeScreen(const int rows, const int columns) {
    const QVector<bool> before = continuationRows();
    const qint64 top = screenTopLine();
    const int oldColumns = columns_;
    rows_ = rows;
    columns_ = columns;
    pushedRows_ = 0;
    poppedRows_ = 0;
    resizing_ = true;
    vterm_set_size(terminal_, rows_, columns_);
    resizing_ = false;
    const int pushed = std::exchange(pushedRows_, 0);
    const int popped = std::exchange(poppedRows_, 0);
    const QVector<bool> after = continuationRows();

    // libvterm pushes whole rows from the top of the old screen into the history as they are,
    // then rewraps the lines that are left, in order, below the rows it popped back.
    const int oldRows = static_cast<int>(before.size());
    QVector<qint64> moved(oldRows, -1);
    int row = 0;
    for (; row < std::min(pushed, oldRows); ++row)
        moved[row] = top + row;
    // It drops the rest of a line that was pushed in part.
    for (; row > 0 && row < oldRows && before.at(row); ++row)
        moved[row] = moved.at(row - 1);
    int newRow = popped;
    while (row < oldRows && newRow < rows_) {
        const int start = row;
        int newEnd = newRow + 1;
        while (newEnd < rows_ && after.at(newEnd))
            ++newEnd;
        do {
            const int offset = (row - start) * oldColumns / columns_;
            moved[row] = top + pushed - popped + std::min(newRow + offset, newEnd - 1);
        } while (++row < oldRows && before.at(row));
        newRow = newEnd;
    }
    moveLines([&moved, top](const qint64 old) {
        if (old < top)
            return old;
        return old - top < moved.size() ? moved.at(old - top) : qint64{-1};
    });
}

int TerminalSession::moveRectCallback(const VTermRect destination, const VTermRect source,
                                      void* user) {
    auto* session = static_cast<TerminalSession*>(user);
    const int pushed = std::exchange(session->pushedRows_, 0);
    const int up = source.start_row - destination.start_row;
    // 1 means handled: every change redraws the view, so libvterm need not report the damage.
    if (session->alternateScreen_ || up == 0 || destination.start_col != 0 ||
        destination.end_col != session->columns_)
        return 1;
    // Ordinary scrolling: each row that moved up also has one more row of history above it.
    if (pushed == up && source.end_row == session->rows_)
        return 1;
    const qint64 newTop = session->screenTopLine();
    const qint64 oldTop = newTop - pushed;
    session->moveLines([=](const qint64 old) {
        const qint64 row = old - oldTop;
        if (row < pushed)
            return old;
        if (row >= source.start_row && row < source.end_row)
            return newTop + row - up;
        if (row >= destination.start_row && row < destination.end_row)
            return qint64{-1};
        return newTop + row;
    });
    return 1;
}

int TerminalSession::damageCallback(const VTermRect rect, void* user) {
    auto* session = static_cast<TerminalSession*>(user);
    // Text and line edits damage one row at a time; several at once are an erase, or a change of
    // appearance, which leaves the text there.
    if (session->resizing_ || session->alternateScreen_ || rect.end_row - rect.start_row < 2 ||
        rect.start_col != 0 || rect.end_col != session->columns_)
        return 1;
    const qint64 top = session->screenTopLine();
    session->moveLines([session, rect, top](const qint64 old) {
        const qint64 row = old - top;
        const bool erased =
            row >= rect.start_row && row < rect.end_row &&
            session->lineText(static_cast<int>(old - session->firstLine_)).isEmpty();
        return erased ? qint64{-1} : old;
    });
    return 1;
}

} // namespace faifocode
