#include "ipc/SentClock.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace faifocode::daemon {
namespace {

// Longer than any client listens, and short enough for every clock.
constexpr double maximumAgeMs = 24.0 * 3'600'000;

} // namespace

RequestArrivals::Clock::time_point countedFrom(const QJsonValue& sentClock,
                                               const std::chrono::milliseconds daemonClock,
                                               const RequestArrivals::Clock::time_point now,
                                               const RequestArrivals::Clock::time_point arrived) {
    const double sent = sentClock.toDouble(std::numeric_limits<double>::quiet_NaN());
    const double age = double(daemonClock.count()) - sent;
    if (!std::isfinite(sent) || age < 0)
        return arrived;
    const std::chrono::milliseconds counted(qint64(std::ceil(std::min(age, maximumAgeMs))));
    return std::min(arrived, now - counted);
}

} // namespace faifocode::daemon
