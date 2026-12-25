#include "platform/ChildProcessJobs.h"

#include <QTimer>

#include <utility>

#if defined(Q_OS_WIN)
#include <QScopeGuard>
#include <qt_windows.h>

#include <tlhelp32.h>
#endif

namespace faifocode::daemon {
namespace {
#if defined(Q_OS_WIN)
// Shims between a provider sidecar and the CLI it starts add a level or two.
constexpr int maximumDepth = 4;
constexpr int confirmStepMs = 25;
// Under the two seconds the Claude sidecar waits for the answer.
constexpr int confirmLimitMs = 1500;

ULONGLONG createdAt(HANDLE process) {
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!::GetProcessTimes(process, &created, &exited, &kernel, &user))
        return 0;
    return (ULONGLONG(created.dwHighDateTime) << 32) | created.dwLowDateTime;
}

DWORD parentOf(HANDLE snapshot, DWORD pid) {
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = ::Process32FirstW(snapshot, &entry); more;
         more = ::Process32NextW(snapshot, &entry))
        if (entry.th32ProcessID == pid)
            return entry.th32ParentProcessID;
    return 0;
}

// `child` is open, so its PID is its own. Each parent must have started no later than its
// child: a parent PID that was used again names a younger process.
bool descendsFrom(HANDLE child, DWORD pid, DWORD ancestor) {
    const HANDLE snapshot = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return false;
    const auto closeSnapshot = qScopeGuard([snapshot] { ::CloseHandle(snapshot); });
    ULONGLONG younger = createdAt(child);
    for (int depth = 0; depth < maximumDepth && younger != 0; ++depth) {
        pid = parentOf(snapshot, pid);
        if (pid == 0)
            return false;
        const HANDLE parent = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (parent == nullptr)
            return false;
        const ULONGLONG created = createdAt(parent);
        ::CloseHandle(parent);
        if (created == 0 || created > younger)
            return false;
        if (pid == ancestor)
            return true;
        younger = created;
    }
    return false;
}
#endif
} // namespace

ChildProcessJobs::~ChildProcessJobs() { clear(); }

bool ChildProcessJobs::attach(qint64 pid, qint64 ancestor) {
#if defined(Q_OS_WIN)
    if (pid <= 0 || ancestor <= 0)
        return false;
    release(pid);
    const HANDLE process = ::OpenProcess(
        PROCESS_SET_QUOTA | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
        static_cast<DWORD>(pid));
    if (process == nullptr)
        return false;
    const auto closeProcess = qScopeGuard([process] { ::CloseHandle(process); });
    if (!descendsFrom(process, static_cast<DWORD>(pid), static_cast<DWORD>(ancestor)))
        return false;
    const HANDLE job = ::CreateJobObjectW(nullptr, nullptr);
    if (job == nullptr)
        return false;
    if (!::AssignProcessToJobObject(job, process)) {
        ::CloseHandle(job);
        return false;
    }
    jobs_.insert(pid, {job, nextGeneration_++});
    return true;
#else
    Q_UNUSED(pid)
    Q_UNUSED(ancestor)
    return false;
#endif
}

void ChildProcessJobs::terminate(qint64 pid, std::function<void(bool)> done) {
    const auto found = jobs_.constFind(pid);
#if defined(Q_OS_WIN)
    if (found != jobs_.constEnd() && ::TerminateJobObject(found->handle, 1)) {
        confirmEmpty(pid, found->generation, confirmLimitMs, std::move(done));
        return;
    }
#else
    Q_UNUSED(found)
#endif
    QTimer::singleShot(0, this, [done = std::move(done)] { done(false); });
}

void ChildProcessJobs::confirmEmpty(qint64 pid, quint64 generation, int remainingMs,
                                    std::function<void(bool)> done) {
#if defined(Q_OS_WIN)
    // Termination is asynchronous: a process leaves the count once it has ended.
    QTimer::singleShot(
        0, this, [this, pid, generation, remainingMs, done = std::move(done)]() mutable {
            const auto found = jobs_.constFind(pid);
            if (found == jobs_.constEnd() || found->generation != generation)
                return;
            JOBOBJECT_BASIC_ACCOUNTING_INFORMATION information{};
            const bool queried = ::QueryInformationJobObject(
                found->handle, JobObjectBasicAccountingInformation, &information,
                sizeof(information), nullptr);
            if (queried && information.ActiveProcesses == 0) {
                done(true);
                return;
            }
            if (!queried || remainingMs <= 0) {
                done(false);
                return;
            }
            QTimer::singleShot(confirmStepMs, this,
                               [this, pid, generation, remainingMs,
                                done = std::move(done)]() mutable {
                                   confirmEmpty(pid, generation, remainingMs - confirmStepMs,
                                                std::move(done));
                               });
        });
#else
    Q_UNUSED(pid)
    Q_UNUSED(generation)
    Q_UNUSED(remainingMs)
    Q_UNUSED(done)
#endif
}

void ChildProcessJobs::release(qint64 pid) {
    const auto found = jobs_.find(pid);
    if (found == jobs_.end())
        return;
#if defined(Q_OS_WIN)
    ::CloseHandle(found->handle);
#endif
    jobs_.erase(found);
}

void ChildProcessJobs::clear() {
    while (!jobs_.isEmpty())
        release(jobs_.constBegin().key());
}
} // namespace faifocode::daemon
