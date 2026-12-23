// The part of TerminalSession that links need: OSC 8 hyperlinks and lines that wrap.
#include "terminal/TerminalSession.h"

#include "terminal/VtermLineInfo.h"

#include <algorithm>

namespace faifocode {
namespace {

// A resize wraps the text of a link elsewhere, and a row that a double-width character did not fit
// in ends with a blank.
QString withoutSpaces(QString text) {
    text.removeIf([](const QChar character) { return character.isSpace(); });
    return text;
}

bool isBefore(const TerminalHyperlinkLog::Position& left,
              const TerminalHyperlinkLog::Position& right) {
    return left.line < right.line || (left.line == right.line && left.column < right.column);
}

} // namespace

qsizetype TerminalWrappedLine::indexAt(const int row, const int column) const {
    for (qsizetype index = text.size() - 1; index >= 0; --index)
        if (rows.at(index) == row && columns.at(index) <= column)
            return index;
    return -1;
}

TerminalHyperlinkLog& TerminalSession::shownHyperlinks() {
    return alternateScreen_ ? alternateHyperlinks_ : hyperlinks_;
}

// The alternate screen has no line ids; its links are kept by row, and forgotten with the screen.
int TerminalSession::rowOfHyperlinkLine(const qint64 line) const {
    if (!alternateScreen_)
        return rowOfLine(line);
    return line >= 0 && line < rows_ ? static_cast<int>(line) : -1;
}

void TerminalSession::readHyperlink(const QByteArray& text, const bool truncated) {
    endHyperlink();
    const std::optional<QString> target = parseHyperlink(text, truncated);
    if (!target || target->isEmpty())
        return;
    const TerminalCommandLog::Position at = cursorLine();
    const qint64 line = alternateScreen_ ? at.line - firstScreenLine() : at.line;
    // Text that follows a full row starts on the next one.
    const bool wraps = faifocode_vterm_cursor_after_last_column(vterm_obtain_state(terminal_)) != 0;
    shownHyperlinks().open(*target, !currentDirectory().isEmpty(),
                           wraps ? TerminalHyperlinkLog::Position{line + 1, 0}
                                 : TerminalHyperlinkLog::Position{line, at.column});
}

void TerminalSession::endHyperlink() {
    std::optional<TerminalHyperlinkLog::Record> record = shownHyperlinks().takeOpen();
    if (!record)
        return;
    const TerminalCommandLog::Position at = cursorLine();
    record->last = {alternateScreen_ ? at.line - firstScreenLine() : at.line, at.column};
    if (faifocode_vterm_cursor_after_last_column(vterm_obtain_state(terminal_)) == 0)
        --record->last.column;
    if (record->last.column < 0)
        record->last = {record->last.line - 1, columns_ - 1};
    if (isBefore(record->last, record->first) ||
        record->last.line - record->first.line >= TerminalHyperlinkLog::maximumRows)
        return;
    record->text = textBetween(record->first, record->last);
    if (!record->text.isEmpty())
        shownHyperlinks().add(std::move(*record));
}

QVector<TerminalCellRange>
TerminalSession::cellsBetween(const TerminalHyperlinkLog::Position& first,
                              const TerminalHyperlinkLog::Position& last) const {
    QVector<TerminalCellRange> cells;
    for (qint64 line = first.line; line <= last.line; ++line) {
        const int row = rowOfHyperlinkLine(line);
        if (row < 0)
            return {};
        cells.append({row, line == first.line ? first.column : 0,
                      line == last.line ? last.column : columns_ - 1});
    }
    return cells;
}

QString TerminalSession::textBetween(const TerminalHyperlinkLog::Position& first,
                                     const TerminalHyperlinkLog::Position& last) const {
    QString text;
    for (const TerminalCellRange& range : cellsBetween(first, last))
        text += textInColumns(range.row, range.firstColumn, range.lastColumn);
    return withoutSpaces(text);
}

std::optional<TerminalHyperlink> TerminalSession::hyperlinkAt(const int absoluteRow,
                                                              const int column) const {
    const auto& records = (alternateScreen_ ? alternateHyperlinks_ : hyperlinks_).records();
    const qint64 line = alternateScreen_ ? absoluteRow : lineAt(absoluteRow);
    if (line < 0)
        return std::nullopt;
    const TerminalHyperlinkLog::Position at{line, column};
    // The last one printed there is the one that shows.
    const auto found = std::find_if(records.crbegin(), records.crend(), [&](const auto& record) {
        return !isBefore(at, record.first) && !isBefore(record.last, at) &&
               textBetween(record.first, record.last) == record.text;
    });
    if (found == records.crend())
        return std::nullopt;
    return TerminalHyperlink{found->target, found->printedHere,
                             cellsBetween(found->first, found->last)};
}

bool TerminalSession::rowContinues(const int absoluteRow) const {
    if (absoluteRow <= 0 || absoluteRow >= contentLineCount())
        return false;
    if (alternateScreen_)
        return vterm_state_get_lineinfo(vterm_obtain_state(terminal_), absoluteRow)->continuation !=
               0U;
    const int screenRow = absoluteRow - static_cast<int>(history_.size());
    if (screenRow >= 0)
        return faifocode_vterm_primary_row_continues(vterm_obtain_state(terminal_), screenRow) != 0;
    // The history does not say, but a row that is written to its end usually continues.
    const QVector<VTermScreenCell>& above = history_.at(absoluteRow - 1);
    return !above.isEmpty() && above.constLast().chars[0] != 0U;
}

TerminalWrappedLine TerminalSession::wrappedLineAt(const int absoluteRow) const {
    TerminalWrappedLine line;
    if (absoluteRow < 0 || absoluteRow >= contentLineCount())
        return line;
    int first = absoluteRow;
    while (absoluteRow - first < TerminalHyperlinkLog::maximumRows && rowContinues(first))
        --first;
    int last = absoluteRow;
    while (last - absoluteRow < TerminalHyperlinkLog::maximumRows && rowContinues(last + 1))
        ++last;
    for (int row = first; row <= last; ++row) {
        QVector<int> columns;
        QString text = textInColumns(row, 0, columns_ - 1, &columns);
        if (row == last) {
            while (text.endsWith(QLatin1Char(' ')))
                text.chop(1);
        } else if (isWide(cellAt(row + 1, 0)) && cellAt(row, columns_ - 1).chars[0] == 0U) {
            // The blank is where the double-width character did not fit.
            text.chop(1);
        }
        columns.resize(text.size());
        line.rowStarts.append(line.text.size());
        line.text += text;
        line.columns += columns;
        line.rows.resize(line.text.size(), row);
    }
    return line;
}

} // namespace faifocode
