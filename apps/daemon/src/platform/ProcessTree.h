#pragma once

#include <QProcess>
#include <functional>

namespace faifocode::daemon {
// Provider CLIs start helpers of their own (shell wrappers, MCP servers, node workers).
// On Windows QProcess::kill() ends only the root process, so every provider process is
// placed in a Job Object: killing the tree ends the helpers too, and closing the job (the
// daemon exiting or the QProcess being destroyed) ends whatever is left. Other platforms keep
// the plain QProcess behaviour, so these functions are safe to call everywhere.

// Tie `process` to a private job. Call once, right after construction; the process is
// assigned to the job as soon as it starts, and the remaining members are ended when the root
// exits. The window between CreateProcess and assignment is not covered: a grandchild spawned
// in those first microseconds escapes (documented in docs/daemon-architecture.md).
void attachProcessTree(QProcess* process);

// Ends `process` and, on Windows, everything started inside its job.
void killProcessTree(QProcess* process);

// Ends `process` as a blocking stop would, without holding the event loop: asks it to end, kills
// it when it has not after 500 ms, and gives that another 500 ms. `ended` runs once from
// `context`'s event loop, also when the process was destroyed meanwhile; the caller reads whether
// the process still runs. Nothing runs once `context` is gone.
void endProcessInBackground(QProcess* process, QObject* context, std::function<void()> ended);

// Makes the daemon itself a member of a kill-on-close job, so every child it ever started is
// ended when the daemon dies, including when it is killed. No-op off Windows.
bool confineDaemonProcessTree(QString* error = nullptr);

// Runs `launch` so that the process it creates is not a member of the daemon's kill-on-close job
// and survives a daemon restart. `launch` adds `creationFlags` to the one CreateProcess call it
// makes and returns the new process's handle, or 0 when it failed; the handle becomes this
// function's, which closes it. The job permits breakaway only for the duration of this call.
// False when the launch failed, or when breakaway could not be withdrawn again, in which case the
// new process is ended and later calls are refused until it can be. Off Windows, and when the
// daemon is not in a job of its own, `launch` runs with no flags; off Windows its result only
// says whether it succeeded.
bool launchOutsideDaemonProcessTree(const std::function<qintptr(quint32 creationFlags)>& launch,
                                    QString* error);

#if defined(Q_OS_WIN)
namespace detail {
// The breakaway window of launchOutsideDaemonProcessTree with the job's limit passed in, so
// that a permission that cannot be withdrawn can be tested. `permit` sets whether the job
// permits breakaway; `stuck` remembers a failed withdrawal between calls.
bool launchWithBreakaway(const std::function<bool(bool permitted)>& permit, bool& stuck,
                         const std::function<qintptr(quint32 creationFlags)>& launch,
                         QString* error);
} // namespace detail
#endif
} // namespace faifocode::daemon
