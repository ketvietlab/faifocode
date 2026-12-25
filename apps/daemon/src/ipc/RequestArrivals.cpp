#include "ipc/RequestArrivals.h"

namespace faifocode::daemon {

void RequestArrivals::received(const qint64 total, const bool full, const Clock::time_point now) {
    if (full || !behind_)
        heldBack_ = fullSinceCheck_ = full;
    if (total <= total_)
        return;
    total_ = total;
    if (!behind_) {
        // Everything before was read as it came.
        marks_.clear();
        marks_.append({total, now});
        return;
    }
    if (!marks_.isEmpty() && marks_.constLast().at == emptyAt_) {
        marks_.last().end = total;
        return;
    }
    if (marks_.size() == maximumMarks) {
        // Two become one that keeps the earlier time.
        for (qsizetype index = 0; index < maximumMarks / 2; ++index)
            marks_[index] = {marks_.at(2 * index + 1).end, marks_.at(2 * index).at};
        marks_.resize(maximumMarks / 2);
    }
    marks_.append({total, emptyAt_});
}

void RequestArrivals::fallBehind(const Clock::time_point now) {
    if (behind_)
        return;
    behind_ = true;
    emptyAt_ = now;
    checkedAt_ = now;
    totalAtCheck_ = total_;
    roomAt_.clear();
    roomInARow_ = 0;
}

void RequestArrivals::checked(const bool empty, const bool reading, const Clock::time_point now) {
    // After a pause of the event loop the sender needs a moment to send what it could not.
    const bool room = !fullSinceCheck_ && now - checkedAt_ <= 2 * checkInterval;
    const bool quiet = total_ == totalAtCheck_;
    checkedAt_ = now;
    totalAtCheck_ = total_;
    fullSinceCheck_ = false;
    if (!room) {
        heldBack_ = true;
        roomInARow_ = 0;
        return;
    }
    ++roomInARow_;
    if ((empty && (quiet || !heldBack_)) || roomInARow_ >= checksToCatchUp) {
        caughtUp(reading, now);
        return;
    }
    // Pauses that keep coming back must not hold on to the first of them.
    roomAt_.append(now);
    if (roomAt_.size() > checksToCatchUp)
        emptyAt_ = roomAt_.takeFirst();
}

void RequestArrivals::caughtUp(const bool reading, const Clock::time_point now) {
    heldBack_ = false;
    roomAt_.clear();
    emptyAt_ = now;
    if (reading)
        behind_ = false;
}

RequestArrivals::Clock::time_point RequestArrivals::arrival(const qint64 end) {
    while (marks_.size() > 1 && marks_.constFirst().end < end)
        marks_.removeFirst();
    return marks_.isEmpty() ? emptyAt_ : marks_.constFirst().at;
}

} // namespace faifocode::daemon
