#include "runtime/executor/NativeJobLease.h"
#include "runtime/executor/NativeJobSupervisor.h"
#include "runtime/executor/NativeJobWindows.h"

#include <QCoreApplication>
#include <csignal>

// Windows tracks the workload's tree as a job object: membership and emptiness come from the
// kernel, and ending the job ends every member at once.
namespace faifocode::daemon::executor {
void NativeJobSupervisor::refreshKnown() {
    // The recorded root is evidence only; the job defines the tree.
    if (!root_ || !known_.contains(root_->pid))
        return;
    const auto current = inspect(root_->pid);
    if (!current || current->birth != root_->birth || current->zombie) {
        known_.remove(root_->pid);
        persist();
    }
}

bool NativeJobSupervisor::verifyGroupEmpty() {
    return !workloadJob_ || workloadJob_->activeProcesses() == 0;
}

// There is no request to stop on Windows: every signal ends the whole job.
void NativeJobSupervisor::signalKnown(int) {
    if (workloadJob_ && !verifyGroupEmpty() && !workloadJob_->terminate()) {
        cleanupError_ = true;
        metadata_.insert("cleanup_issue", "job_terminate_failed");
    }
}

void NativeJobSupervisor::tick() {
    refreshKnown();
    const bool stopped = process_.state() == QProcess::NotRunning && verifyGroupEmpty();
    if (finalized_) {
        if (stopped != metadata_.value("executor_stopped").toBool()) {
            metadata_.insert("executor_stopped", stopped);
            persist();
            send("update", metadata_);
        }
        if (stopped && leaseNow() - lastPulse_ >= NativeJobLeaseMs)
            QCoreApplication::quit();
        return;
    }
    if (leaseOrChannelExpired())
        requestStop("interrupted");
    if (deadline_ > 0 && clock_.elapsed() >= deadline_)
        requestStop("timed_out");
    // What is left once the root exited, such as a compiler server, ends with the job.
    if (stopping_ || rootExited_)
        signalKnown(SIGTERM);
    if (rootExited_ && !stopped && finishCleanupAt_ == 0)
        finishCleanupAt_ = clock_.elapsed() + 3000;
    if (stopped && (rootExited_ || stopping_)) {
        finish();
    } else if (finishCleanupAt_ > 0 && clock_.elapsed() >= finishCleanupAt_) {
        cleanupError_ = true;
        metadata_.insert("cleanup_issue", "job_survived_cleanup");
        finish();
    }
}
} // namespace faifocode::daemon::executor
