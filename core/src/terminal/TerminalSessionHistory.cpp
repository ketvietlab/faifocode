// The part of TerminalSession that keeps the rows above the screen and reads lines as they were
// printed, across the rows they wrap over.
#include "terminal/TerminalSession.h"

#include "terminal/VtermLineInfo.h"

#include <algorithm>
#include <cstring>

namespace faifocode {
namespace {

bool isBlank(const VTermScreenCell& cell) {
    return cell.chars[0] == 0U || cell.chars[0] == static_cast<uint32_t>(' ');
}

} // namespace

int TerminalSession::scrollbackPushCallback(const int columns, const VTermScreenCell* cells,
                                            void* user) {
    auto* session = static_cast<TerminalSession*>(user);
    if (!session->keepScrolledRows_) {
        return 1;
    }
    HistoryRow row{QVector<VTermScreenCell>(columns)};
    std::memcpy(row.cells.data(), cells, static_cast<size_t>(columns) * sizeof(VTermScreenCell));
    // Rows leave from the top, and neither a resize nor a scroll (core/cmake/Dependencies.cmake)
    // has moved the flags yet. A resize already has the new number of rows.
    const int next = session->pushedRows_ + 1;
    row.wraps = session->resizing_ ? session->continuationBeforeResize_.value(next, false)
                                   : faifocode_vterm_primary_row_continues(
                                         vterm_obtain_state(session->terminal_), next) != 0;
    session->history_.append(std::move(row));
    ++session->pushedRows_;
    session->trimHistory();
    return 1;
}

// libvterm cuts a row that is wider than the new screen, and what wraps is only a part of its line
// that ends in the last column. Such rows stay in the scrollback.
bool TerminalSession::fitsScreen(const HistoryRow& row, const int columns) const {
    const int width = std::min(columns, columns_);
    if (row.wraps && row.cells.size() != columns_)
        return false;
    return row.cells.size() <= width ||
           std::all_of(row.cells.cbegin() + width, row.cells.cend(), isBlank);
}

int TerminalSession::scrollbackPopCallback(const int columns, VTermScreenCell* cells, void* user) {
    auto* session = static_cast<TerminalSession*>(user);
    if (session->history_.isEmpty() ||
        !session->fitsScreen(session->history_.constLast(), columns)) {
        return 0;
    }
    const HistoryRow row = session->history_.takeLast();
    const QVector<VTermScreenCell>& line = row.cells;
    session->poppedRows_.append(row.wraps);
    const int kept = std::min(columns, static_cast<int>(line.size()));
    std::memset(cells, 0, static_cast<size_t>(columns) * sizeof(VTermScreenCell));
    std::memcpy(cells, line.constData(), static_cast<size_t>(kept) * sizeof(VTermScreenCell));
    // libvterm steps over the row by cell width; a width of 0 would never reach its end.
    for (int column = kept; column < columns; ++column) {
        cells[column].width = 1;
        cells[column].fg.type = VTERM_COLOR_DEFAULT_FG;
        cells[column].bg.type = VTERM_COLOR_DEFAULT_BG;
    }
    return 1;
}

int TerminalSession::scrollbackClearCallback(void* user) {
    static_cast<TerminalSession*>(user)->forgetHistory();
    return 1;
}

// Also right behind the alternate screen.
bool TerminalSession::primaryRowContinues(const int absoluteRow) const {
    const int screenRow = absoluteRow - static_cast<int>(history_.size());
    if (absoluteRow <= 0 || screenRow >= rows_)
        return false;
    if (screenRow <= 0)
        return history_.at(absoluteRow - 1).wraps;
    return faifocode_vterm_primary_row_continues(vterm_obtain_state(terminal_), screenRow) != 0;
}

bool TerminalSession::rowContinues(const int absoluteRow) const {
    if (!alternateScreen_)
        return primaryRowContinues(absoluteRow);
    return absoluteRow > 0 && absoluteRow < rows_ &&
           vterm_state_get_lineinfo(vterm_obtain_state(terminal_), absoluteRow)->continuation != 0U;
}

QString TerminalSession::printedRow(const int absoluteRow, const int firstColumn,
                                    const int lastColumn, const bool wraps,
                                    QVector<int>* columns) const {
    const bool kept = !alternateScreen_ && absoluteRow >= 0 && absoluteRow < history_.size();
    const int width = kept ? static_cast<int>(history_.at(absoluteRow).cells.size()) : columns_;
    const auto cell = [&](const int column) {
        return kept ? history_.at(absoluteRow).cells.at(column) : cellAt(absoluteRow, column);
    };
    int column = std::clamp(firstColumn, 0, width);
    if (column > 0 && column < width && isWide(cell(column - 1)))
        --column;
    const int end = lastColumn < 0 ? width : std::min(lastColumn + 1, width);
    QString text;
    qsizetype written = 0; // Up to the last cell that has something, a space included.
    while (column < end) {
        const VTermScreenCell current = cell(column);
        const QString character = textForCell(current);
        text += character.isEmpty() ? QStringLiteral(" ") : character;
        if (!character.isEmpty())
            written = text.size();
        if (columns != nullptr)
            columns->resize(text.size(), column);
        column += isWide(current) ? 2 : 1;
    }
    // A wrapped row ends with a blank where a double-width character did not fit.
    text.truncate(written);
    while (!wraps && text.endsWith(QLatin1Char(' ')))
        text.chop(1);
    if (columns != nullptr)
        columns->resize(text.size());
    return text;
}

QString TerminalSession::printedText(const int firstRow, const int firstColumn, const int lastRow,
                                     const int lastColumn) const {
    QString text;
    for (int row = firstRow; row <= lastRow; ++row) {
        const bool last = row == lastRow;
        const bool wraps = !last && rowContinues(row + 1);
        text += printedRow(row, row == firstRow ? firstColumn : 0, last ? lastColumn : -1, wraps);
        if (!last && !wraps)
            text += QLatin1Char('\n');
    }
    return text;
}

} // namespace faifocode
