#include "terminal/TerminalLineMap.h"

#include <algorithm>
#include <limits>

namespace faifocode {
namespace {

// The rows of the wrapped line that starts at `row`.
int wrappedRows(const TerminalLineMap::Screen& screen, const int row) {
    int end = row + 1;
    while (end < screen.continuation.size() && screen.continuation.at(end))
        ++end;
    return end - row;
}

} // namespace

TerminalLineMap TerminalLineMap::moved(const QVector<Block>& blocks) {
    // Rows as wide as can be do not wrap, so a line keeps its distance to the start of its block.
    constexpr int unlimited = std::numeric_limits<int>::max();
    TerminalLineMap map;
    map.fromColumns_ = unlimited;
    map.toColumns_ = unlimited;
    if (!blocks.isEmpty())
        map.firstMoved_ = blocks.constFirst().from;
    for (const Block& block : blocks)
        map.lines_.append({block.from, unlimited, block.to, unlimited});
    return map;
}

TerminalLineMap TerminalLineMap::erased(const qint64 firstLine) {
    TerminalLineMap map;
    map.firstMoved_ = firstLine;
    return map;
}

TerminalLineMap TerminalLineMap::resized(const qint64 firstLine, const Screen& before,
                                         const int pushed, const int popped, const Screen& after) {
    TerminalLineMap map;
    map.firstMoved_ = firstLine + pushed;
    map.fromColumns_ = std::max(1, before.columns);
    map.toColumns_ = std::max(1, after.columns);

    // libvterm moves whole wrapped lines and keeps their order. Of a wrapped line that no longer
    // fits it pushes only the first row; the rest of that line is lost with it.
    const qint64 newFirstLine = firstLine + pushed - popped;
    int oldRow = pushed;
    if (pushed > 0) {
        while (oldRow < before.continuation.size() && before.continuation.at(oldRow))
            ++oldRow;
        if (oldRow > pushed)
            map.lines_.append({firstLine + pushed, oldRow - pushed, firstLine + pushed - 1, 1});
    }
    int newRow = popped;
    while (oldRow < before.continuation.size() && newRow < after.continuation.size()) {
        const int oldRows = wrappedRows(before, oldRow);
        const int newRows = wrappedRows(after, newRow);
        map.lines_.append({firstLine + oldRow, oldRows, newFirstLine + newRow, newRows});
        oldRow += oldRows;
        newRow += newRows;
    }
    return map;
}

qint64 TerminalLineMap::map(const qint64 line, int* column) const {
    if (line < firstMoved_)
        return line;
    if (lines_.isEmpty())
        return -1;
    const auto after = std::upper_bound(
        lines_.cbegin(), lines_.cend(), line,
        [](const qint64 value, const Wrapped& wrapped) { return value < wrapped.from; });
    // Blank rows below the last line that was kept fall off the screen; they stay at its end.
    const Wrapped& wrapped = after == lines_.cbegin() ? *after : *(after - 1);
    if (wrapped.to < 0)
        return -1;
    const qint64 offset =
        std::max<qint64>(0, line - wrapped.from) * fromColumns_ + (column != nullptr ? *column : 0);
    const qint64 row = offset / toColumns_;
    if (row >= wrapped.toRows) {
        if (column != nullptr)
            *column = toColumns_ - 1;
        return wrapped.to + wrapped.toRows - 1;
    }
    if (column != nullptr)
        *column = static_cast<int>(offset % toColumns_);
    return wrapped.to + row;
}

qint64 TerminalLineMap::end(const qint64 line) const {
    int column = fromColumns_ - 1;
    const qint64 last = map(line, &column);
    return last < 0 ? -1 : last + 1;
}

} // namespace faifocode
