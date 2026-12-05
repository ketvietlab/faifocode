#include "codeintel/LineMap.h"

#include <QHash>

#include <vector>

namespace ketplus::codeintel {
namespace {

QList<QByteArray> splitLines(const QByteArray& text) {
    QList<QByteArray> lines = text.split('\n');
    for (QByteArray& line : lines) {
        if (line.endsWith('\r'))
            line.chop(1);
    }
    return lines;
}

} // namespace

LineMap::LineMap(const QByteArray& older, const QByteArray& newer, const int maxEdits) {
    const QList<QByteArray> a = splitLines(older);
    const QList<QByteArray> b = splitLines(newer);
    olderToNewer_ = QList<int>(a.size(), -1);
    newerToOlder_ = QList<int>(b.size(), -1);

    // Myers' O(ND) diff on the lines between the common prefix and suffix.
    int prefix = 0;
    while (prefix < a.size() && prefix < b.size() && a[prefix] == b[prefix]) {
        olderToNewer_[prefix] = prefix;
        newerToOlder_[prefix] = prefix;
        ++prefix;
    }
    int suffix = 0;
    while (suffix < a.size() - prefix && suffix < b.size() - prefix &&
           a[a.size() - 1 - suffix] == b[b.size() - 1 - suffix]) {
        olderToNewer_[a.size() - 1 - suffix] = int(b.size()) - 1 - suffix;
        newerToOlder_[b.size() - 1 - suffix] = int(a.size()) - 1 - suffix;
        ++suffix;
    }
    const int n = int(a.size()) - prefix - suffix;
    const int m = int(b.size()) - prefix - suffix;
    if (n == 0 || m == 0) {
        valid_ = true;
        return;
    }
    // Compare hashes, not lines, in the inner loop.
    std::vector<std::size_t> ha(static_cast<std::size_t>(n));
    std::vector<std::size_t> hb(static_cast<std::size_t>(m));
    for (int i = 0; i < n; ++i)
        ha[std::size_t(i)] = qHash(a[prefix + i]);
    for (int j = 0; j < m; ++j)
        hb[std::size_t(j)] = qHash(b[prefix + j]);
    const auto same = [&](int i, int j) {
        return ha[std::size_t(i)] == hb[std::size_t(j)] && a[prefix + i] == b[prefix + j];
    };

    const int limit = std::min(n + m, maxEdits);
    const int offset = limit + 1;
    std::vector<int> v(std::size_t(2 * limit + 3), 0);
    std::vector<std::vector<int>> trace;
    int found = -1;
    for (int d = 0; d <= limit && found < 0; ++d) {
        // Keep only diagonals -d..d of the previous round: O(D^2) memory in all.
        trace.emplace_back(v.begin() + (offset - d), v.begin() + (offset + d + 1));
        for (int k = -d; k <= d; k += 2) {
            int x = (k == -d ||
                     (k != d && v[std::size_t(k - 1 + offset)] < v[std::size_t(k + 1 + offset)]))
                        ? v[std::size_t(k + 1 + offset)]
                        : v[std::size_t(k - 1 + offset)] + 1;
            int y = x - k;
            while (x < n && y < m && same(x, y)) {
                ++x;
                ++y;
            }
            v[std::size_t(k + offset)] = x;
            if (x >= n && y >= m) {
                found = d;
                break;
            }
        }
    }
    if (found < 0)
        return; // too different: no mapping
    // Walk back through the trace, pairing the diagonal (equal) lines.
    int x = n, y = m;
    for (int d = found; d > 0; --d) {
        const std::vector<int>& previous = trace[std::size_t(d)];
        const auto at = [&](int diagonal) { return previous[std::size_t(diagonal + d)]; };
        const int k = x - y;
        const bool down = k == -d || (k != d && at(k - 1) < at(k + 1));
        const int previousK = down ? k + 1 : k - 1;
        const int previousX = at(previousK);
        const int previousY = previousX - previousK;
        while (x > previousX && y > previousY) {
            --x;
            --y;
            olderToNewer_[prefix + x] = prefix + y;
            newerToOlder_[prefix + y] = prefix + x;
        }
        x = previousX;
        y = previousY;
    }
    while (x > 0 && y > 0) {
        --x;
        --y;
        olderToNewer_[prefix + x] = prefix + y;
        newerToOlder_[prefix + y] = prefix + x;
    }
    valid_ = true;
}

std::optional<int> LineMap::toNewer(const int olderLine) const {
    if (!valid_ || olderLine < 0 || olderLine >= olderToNewer_.size() ||
        olderToNewer_[olderLine] < 0)
        return std::nullopt;
    return olderToNewer_[olderLine];
}

std::optional<int> LineMap::toOlder(const int newerLine) const {
    if (!valid_ || newerLine < 0 || newerLine >= newerToOlder_.size() ||
        newerToOlder_[newerLine] < 0)
        return std::nullopt;
    return newerToOlder_[newerLine];
}

} // namespace ketplus::codeintel
