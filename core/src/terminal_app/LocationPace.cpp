#include "terminal_app/LocationPace.h"

#include <algorithm>

namespace faifocode {

void LocationPace::folderChanged(const Time now) {
    lastActivity_ = now;
    wait_ = shortestWait;
    asked(now);
}

std::optional<LocationPace::Time> LocationPace::commandFinished(const Time now) {
    const bool wasQuiet = now - lastActivity_ >= longestWait;
    lastActivity_ = now;
    if (state_ == State::Asking) {
        missedCommand_ = true;
        return std::nullopt;
    }
    if (state_ == State::Waiting)
        return std::nullopt;
    if (!wasQuiet)
        return waitFrom(now);
    wait_ = shortestWait;
    state_ = State::Waiting;
    return Time::zero();
}

void LocationPace::asked(const Time now) {
    state_ = State::Asking;
    missedCommand_ = false;
    askedAt_ = now;
}

std::optional<LocationPace::Time> LocationPace::answered(const Time now) {
    if (state_ != State::Asking)
        return std::nullopt;
    state_ = State::Idle;
    answeredAt_ = now;
    return missedCommand_ ? std::optional(waitFrom(now)) : std::nullopt;
}

LocationPace::Time LocationPace::waitFrom(const Time now) {
    const Time rest = (answeredAt_ - askedAt_) * restPerCost;
    const Time due = answeredAt_ + std::min(std::max(wait_, rest), longestWait);
    wait_ = std::min(wait_ * 2, longestWait);
    state_ = State::Waiting;
    return std::max(due - now, Time::zero());
}

} // namespace faifocode
