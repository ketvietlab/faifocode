#include "DaemonClock.h"

#include <algorithm>

namespace faifocode::remote {

void DaemonClock::answered(const Time sent, const Time received, const Time theirs) {
    // The daemon read its clock between the two moments.
    const Time least = theirs - received;
    const Time most = theirs - sent;
    if (const auto known = at(received)) {
        const Time ahead = *known - received;
        if (ahead >= least && ahead <= most)
            return;
        // Above `most`, the daemon's clock stood still for a while, as in a paused virtual machine.
        // What was known is worth nothing then, and only `least` is sure not to be ahead.
    }
    ahead_ = least;
    measuredAt_ = received;
}

std::optional<DaemonClock::Time> DaemonClock::at(const Time now) const {
    if (!ahead_)
        return std::nullopt;
    const Time age = std::max(now - measuredAt_, Time::zero());
    return now + *ahead_ - std::chrono::ceil<Time>(age / double(driftParts));
}

bool DaemonClock::refreshDue(const Time now) const {
    return ahead_ &&
           now - std::max(measuredAt_, refreshedAt_.value_or(measuredAt_)) >= refreshAfter;
}

} // namespace faifocode::remote
