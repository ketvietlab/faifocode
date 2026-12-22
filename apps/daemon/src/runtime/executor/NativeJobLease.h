#pragma once

#include <QtGlobal>
#include <functional>

namespace faifocode::daemon::executor {
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
inline constexpr qint64 NativeJobLeaseMs = 15000;
#else
inline constexpr qint64 NativeJobLeaseMs = 5000;
#endif
// After the daemon signalled a lost executor's processes, how long it waits for them to
// exit before declaring the loss unverified, so a normal stop does not raise needs_attention.
inline constexpr qint64 NativeJobRecoverySettleMs = 3500;

// Milliseconds since the clock was started; the supervisor's lease and the client's silence
// window are measured with it. On Windows the time the machine slept is left out: the monotonic
// clock counts through sleep there, so both sides would find the other silent on wake, before
// either had a chance to say anything.
using NativeJobLeaseClock = std::function<qint64()>;
[[nodiscard]] NativeJobLeaseClock startNativeJobLeaseClock();
} // namespace faifocode::daemon::executor
