#pragma once

#include <chrono>

namespace faifocode {

// Milliseconds since some fixed moment, also those the computer spent asleep. It never goes back
// and does not follow the time of day. Only differences mean anything, and only on one computer.
//
// std::chrono::steady_clock is not this clock: on Linux it stands still during sleep.
[[nodiscard]] std::chrono::milliseconds sleepClockNow();

} // namespace faifocode
