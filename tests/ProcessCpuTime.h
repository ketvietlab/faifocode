#pragma once

#include <QtGlobal>

#include <optional>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <ctime>
#endif

namespace faifocode::testing {

// Cumulative user and kernel CPU time for the current process, in milliseconds.
inline std::optional<double> processCpuMilliseconds() {
#ifdef Q_OS_WIN
    // The Microsoft CRT clock counts elapsed wall time.
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!::GetProcessTimes(::GetCurrentProcess(), &created, &exited, &kernel, &user))
        return std::nullopt;
    const auto ticks = [](const FILETIME& time) {
        return (quint64(time.dwHighDateTime) << 32) | time.dwLowDateTime;
    };
    // FILETIME counts 100 ns units.
    return static_cast<double>(ticks(kernel) + ticks(user)) / 10'000;
#else
    const auto ticks = std::clock();
    if (ticks == static_cast<std::clock_t>(-1))
        return std::nullopt;
    return 1000.0 * static_cast<double>(ticks) / CLOCKS_PER_SEC;
#endif
}

} // namespace faifocode::testing
