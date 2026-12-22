#include "terminal/TerminalHistory.h"

#include <algorithm>
#include <cstring>

namespace faifocode::daemon::terminal {
namespace {

constexpr qsizetype initialBytes = 64 * 1024;
// A program that writes a little between many size changes must not make their list grow with it.
constexpr qsizetype maximumGrids = 256;

} // namespace

TerminalHistory::TerminalHistory(const qsizetype capacity, const Grid grid)
    : capacity_(std::max<qsizetype>(1, capacity)), grids_{{0, grid}} {}

void TerminalHistory::append(const QByteArray& bytes) {
    for (qsizetype taken = 0; taken < bytes.size();) {
        const qsizetype count = std::min(bytes.size() - taken, capacity_);
        if (size_ + count > capacity_)
            drop(size_ + count - capacity_);
        grow(size_ + count);
        const auto ringSize = static_cast<qsizetype>(ring_.size());
        const qsizetype tail = (head_ + size_) % ringSize;
        const qsizetype first = std::min(count, ringSize - tail);
        std::memcpy(ring_.data() + tail, bytes.constData() + taken, static_cast<size_t>(first));
        std::memcpy(ring_.data(), bytes.constData() + taken + first,
                    static_cast<size_t>(count - first));
        size_ += count;
        taken += count;
        // The last drop ended inside a sequence that continues in the new bytes.
        moveReplayStart(start_);
    }
    for (const char byte : bytes)
        written_.consume(byte);
}

// To the first boundary from `minimum` on, or to the end when there is none yet.
void TerminalHistory::moveReplayStart(const qint64 minimum) {
    const auto ringSize = static_cast<qsizetype>(ring_.size());
    while (replayStart_ < end() && (replayStart_ < minimum || !dropped_.atBoundary())) {
        const auto index = head_ + static_cast<qsizetype>(replayStart_ - start_);
        dropped_.consume(ring_[static_cast<size_t>(index % ringSize)]);
        ++replayStart_;
    }
}

void TerminalHistory::drop(const qsizetype count) {
    moveReplayStart(start_ + count); // Reads the bytes while they are here.
    head_ = (head_ + count) % static_cast<qsizetype>(ring_.size());
    size_ -= count;
    start_ += count;
    while (grids_.size() > 1 && grids_.at(1).offset <= start_)
        grids_.removeFirst();
}

void TerminalHistory::grow(const qsizetype needed) {
    const auto old = static_cast<qsizetype>(ring_.size());
    if (needed <= old)
        return;
    qsizetype wanted = std::max(old, std::min(initialBytes, capacity_));
    while (wanted < needed)
        wanted = std::min(wanted * 2, capacity_);
    std::vector<char> larger(static_cast<size_t>(wanted));
    if (size_ > 0) {
        const qsizetype first = std::min(size_, old - head_);
        std::memcpy(larger.data(), ring_.data() + head_, static_cast<size_t>(first));
        std::memcpy(larger.data() + first, ring_.data(), static_cast<size_t>(size_ - first));
    }
    ring_.swap(larger);
    head_ = 0;
}

void TerminalHistory::setGrid(const Grid grid) {
    if (grids_.last().grid == grid)
        return;
    // Nothing was written for the previous size.
    if (grids_.last().offset == end())
        grids_.last().grid = grid;
    else
        grids_.append({end(), grid});
    if (grids_.size() <= maximumGrids)
        return;
    // The shortest piece of output joins the one before it. The newest size always stays exact.
    qsizetype shortest = 1;
    const auto length = [this](const qsizetype index) {
        return grids_.at(index + 1).offset - grids_.at(index).offset;
    };
    for (qsizetype index = 2; index + 1 < grids_.size(); ++index)
        if (length(index) < length(shortest))
            shortest = index;
    grids_.removeAt(shortest);
}

QByteArray TerminalHistory::read(const qint64 offset, const qsizetype maximum, Grid* grid) const {
    if (offset < start_ || offset > end())
        return {};
    qint64 limit = std::min(end(), offset + maximum);
    Grid at = grids_.first().grid;
    for (const GridChange& change : grids_) {
        if (change.offset > offset) {
            limit = std::min(limit, change.offset);
            break;
        }
        at = change.grid;
    }
    if (grid != nullptr)
        *grid = at;
    const auto count = static_cast<qsizetype>(limit - offset);
    if (count <= 0)
        return {};
    QByteArray result(count, Qt::Uninitialized);
    const auto ringSize = static_cast<qsizetype>(ring_.size());
    const qsizetype from = (head_ + static_cast<qsizetype>(offset - start_)) % ringSize;
    const qsizetype first = std::min(count, ringSize - from);
    std::memcpy(result.data(), ring_.data() + from, static_cast<size_t>(first));
    std::memcpy(result.data() + first, ring_.data(), static_cast<size_t>(count - first));
    return result;
}

} // namespace faifocode::daemon::terminal
