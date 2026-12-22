#include "runtime/executor/NativeJobSupervisor.h"
#include "runtime/executor/NativeJobWindows.h"

#include <QScopeGuard>

// The Windows launch gate: the workload is created suspended, put in its own job, identified and
// journaled, and only then resumed. A supervisor death in between ends it with the supervisor's
// job, which it inherited at creation.
namespace faifocode::daemon::executor {
void NativeJobSupervisor::closeLaunchGate() { inheritance_.reset(); }

bool NativeJobSupervisor::prepareLaunchGate(QString* error) {
    workloadJob_ = NativeJobObject::create(error);
    if (!workloadJob_)
        return false;
    inheritance_ = NativeJobInheritance::apply(process_, CREATE_SUSPENDED);
    return true;
}

bool NativeJobSupervisor::completeLaunchGate() {
    const auto pid = process_.processId();
    const HANDLE process = ::OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE |
                                             PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE,
                                         FALSE, DWORD(pid));
    const auto identity = inspect(pid);
    const bool contained = process != nullptr && identity && !identity->zombie && !stopping_ &&
                           inheritance_ && inheritance_->restricted() &&
                           workloadJob_->assign(process) && workloadJob_->contains(process);
    // Held until the workload is resumed, so that its PID keeps naming it.
    const auto close = qScopeGuard([process] {
        if (process != nullptr)
            ::CloseHandle(process);
    });
    if (contained) {
        root_ = identity;
        known_.insert(pid, *identity);
        metadata_.insert("root_identity", identity->json());
        metadata_.insert("executor_stopped", false);
        metadata_.insert("launch_gate_committed", true);
        if (persist() && resumeProcess(process))
            return true;
    }
    // Never resumed, or not completely: end it before it can do anything more.
    workloadJob_->terminate();
    process_.kill();
    return false;
}
} // namespace faifocode::daemon::executor
