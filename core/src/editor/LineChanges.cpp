#include "editor/LineChanges.h"

#include <QByteArrayView>

#include <algorithm>

namespace faifocode {
namespace {

// Beyond this many inserted and removed lines the comparison stops and reports the rest as
// one change: the cost of Myers' algorithm grows with the square of the edits.
constexpr int maximumEdits = 600;

std::vector<QByteArrayView> splitLines(const QByteArray& text) {
    std::vector<QByteArrayView> lines;
    qsizetype start = 0;
    while (true) {
        const qsizetype end = text.indexOf('\n', start);
        QByteArrayView line(text.constData() + start, (end < 0 ? text.size() : end) - start);
        if (line.endsWith('\r'))
            line.chop(1);
        lines.push_back(line);
        if (end < 0)
            break;
        start = end + 1;
    }
    return lines;
}

// Marks the lines of `base` that were removed and the lines of `current` that were inserted
// between [first, baseEnd) and [first, currentEnd). Returns false when the texts differ in
// more than maximumEdits lines.
bool markEdits(const std::vector<QByteArrayView>& base, const std::vector<QByteArrayView>& current,
               const int first, const int baseEnd, const int currentEnd, std::vector<bool>& removed,
               std::vector<bool>& inserted) {
    const int n = baseEnd - first;
    const int m = currentEnd - first;
    const int offset = maximumEdits + 1;
    std::vector<int> furthest(static_cast<std::size_t>(2 * offset + 1), 0);
    std::vector<std::vector<int>> trace;
    const auto at = [offset](std::vector<int>& values, const int k) -> int& {
        return values[static_cast<std::size_t>(k + offset)];
    };

    for (int edits = 0; edits <= maximumEdits; ++edits) {
        trace.push_back(furthest);
        for (int k = -edits; k <= edits; k += 2) {
            int x = (k == -edits || (k != edits && at(furthest, k - 1) < at(furthest, k + 1)))
                        ? at(furthest, k + 1)
                        : at(furthest, k - 1) + 1;
            int y = x - k;
            while (x < n && y < m &&
                   base[static_cast<std::size_t>(first + x)] ==
                       current[static_cast<std::size_t>(first + y)]) {
                ++x;
                ++y;
            }
            at(furthest, k) = x;
            if (x < n || y < m)
                continue;

            // Walk back from the end, one edit per step.
            for (int step = edits; step > 0; --step) {
                auto& previous = trace[static_cast<std::size_t>(step)];
                const int diagonal = x - y;
                const bool down =
                    diagonal == -step ||
                    (diagonal != step && at(previous, diagonal - 1) < at(previous, diagonal + 1));
                const int previousDiagonal = down ? diagonal + 1 : diagonal - 1;
                const int previousX = at(previous, previousDiagonal);
                const int previousY = previousX - previousDiagonal;
                if (down)
                    inserted[static_cast<std::size_t>(first + previousY)] = true;
                else
                    removed[static_cast<std::size_t>(first + previousX)] = true;
                x = previousX;
                y = previousY;
            }
            return true;
        }
    }
    return false;
}

} // namespace

std::vector<LineChange> compareLines(const QByteArray& base, const QByteArray& current) {
    const auto baseLines = splitLines(base);
    const auto currentLines = splitLines(current);
    const int baseCount = static_cast<int>(baseLines.size());
    const int currentCount = static_cast<int>(currentLines.size());

    // The unchanged start and end need no comparison.
    int first = 0;
    while (first < baseCount && first < currentCount &&
           baseLines[static_cast<std::size_t>(first)] ==
               currentLines[static_cast<std::size_t>(first)])
        ++first;
    int baseEnd = baseCount;
    int currentEnd = currentCount;
    while (baseEnd > first && currentEnd > first &&
           baseLines[static_cast<std::size_t>(baseEnd - 1)] ==
               currentLines[static_cast<std::size_t>(currentEnd - 1)]) {
        --baseEnd;
        --currentEnd;
    }

    std::vector<bool> removed(static_cast<std::size_t>(baseCount), false);
    std::vector<bool> inserted(static_cast<std::size_t>(currentCount), false);
    if (!markEdits(baseLines, currentLines, first, baseEnd, currentEnd, removed, inserted)) {
        std::fill(removed.begin() + first, removed.begin() + baseEnd, true);
        std::fill(inserted.begin() + first, inserted.begin() + currentEnd, true);
    }

    // Lines kept on both sides stay in the same order, so walking both at once pairs them and
    // leaves each run of edits between two kept lines.
    std::vector<LineChange> changes;
    int baseLine = 0;
    int currentLine = 0;
    while (baseLine < baseCount || currentLine < currentCount) {
        const bool baseKept = baseLine < baseCount && !removed[static_cast<std::size_t>(baseLine)];
        const bool currentKept =
            currentLine < currentCount && !inserted[static_cast<std::size_t>(currentLine)];
        if (baseKept && currentKept) {
            ++baseLine;
            ++currentLine;
            continue;
        }
        int removedLines = 0;
        while (baseLine < baseCount && removed[static_cast<std::size_t>(baseLine)]) {
            ++baseLine;
            ++removedLines;
        }
        const int start = currentLine;
        while (currentLine < currentCount && inserted[static_cast<std::size_t>(currentLine)])
            ++currentLine;
        const int insertedLines = currentLine - start;
        if (insertedLines == 0 && removedLines == 0)
            break; // Unreachable: both sides were kept.
        if (insertedLines == 0) {
            changes.push_back({LineChange::Kind::Deleted, std::min(start, currentCount - 1), 0});
        } else {
            changes.push_back(
                {removedLines == 0 ? LineChange::Kind::Added : LineChange::Kind::Modified, start,
                 insertedLines});
        }
    }
    return changes;
}

} // namespace faifocode
