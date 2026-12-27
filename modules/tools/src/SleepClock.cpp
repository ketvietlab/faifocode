#include "SleepClock.h"

#include <QtGlobal>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <ctime>
#endif

namespace faifocode {

std::chrono::milliseconds sleepClockNow() {
#ifdef Q_OS_WIN
    // Counts sleep and hibernation, in steps of 10 to 16 ms.
    return std::chrono::milliseconds(::GetTickCount64());
#else
#ifdef Q_OS_LINUX
    constexpr clockid_t clock = CLOCK_BOOTTIME; // CLOCK_MONOTONIC leaves sleep out.
#else
    // Named for macOS, where it counts sleep; the clock that leaves it out is CLOCK_UPTIME_RAW.
    constexpr clockid_t clock = CLOCK_MONOTONIC_RAW;
#endif
    timespec now{};
    ::clock_gettime(clock, &now);
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::seconds(now.tv_sec) + std::chrono::nanoseconds(now.tv_nsec));
#endif
}

} // namespace faifocode
