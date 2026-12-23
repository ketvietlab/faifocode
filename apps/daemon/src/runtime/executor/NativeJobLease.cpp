#include "runtime/executor/NativeJobLease.h"

#include <QElapsedTimer>

#if defined(Q_OS_WIN)
#include <qt_windows.h>
#endif

namespace faifocode::daemon::executor {
NativeJobLeaseClock startNativeJobLeaseClock() {
#if defined(Q_OS_WIN)
    const auto awake = [] {
        ULONGLONG hundredNanoseconds = 0;
        ::QueryUnbiasedInterruptTime(&hundredNanoseconds);
        return qint64(hundredNanoseconds / 10000);
    };
    return [awake, origin = awake()] { return awake() - origin; };
#else
    QElapsedTimer timer;
    timer.start();
    return [timer] { return timer.elapsed(); };
#endif
}
} // namespace faifocode::daemon::executor
