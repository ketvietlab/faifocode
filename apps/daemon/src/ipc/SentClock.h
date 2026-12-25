#pragma once

#include "ipc/RequestArrivals.h"

#include <QJsonValue>

#include <chrono>

namespace faifocode::daemon {

// When a request counts from. `sentClock` is what this daemon's clock showed when the client sent
// it, as the client worked out from earlier answers; `daemonClock` is what it shows `now`. The
// result is never later than `arrived`, which also stands when the client did not say, or said
// something that cannot be: no number, or a time still to come. A number below zero is a time
// before this daemon started, and valid.
[[nodiscard]] RequestArrivals::Clock::time_point
countedFrom(const QJsonValue& sentClock, std::chrono::milliseconds daemonClock,
            RequestArrivals::Clock::time_point now, RequestArrivals::Clock::time_point arrived);

} // namespace faifocode::daemon
