#include "platform/ProcessTree.h"

#include <QObject>

#if defined(Q_OS_WIN)
#include <QScopeGuard>
#include <mutex>
#include <qt_windows.h>
#endif

namespace faifocode::daemon {
#if defined(Q_OS_WIN)
namespace {
HANDLE createKillOnCloseJob() {
    HANDLE job = ::CreateJobObjectW(nullptr, nullptr);
    if (job == nullptr)
        return nullptr;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!::SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits,
                                   sizeof(limits))) {
        ::CloseHandle(job);
        return nullptr;
    }
    return job;
}

constexpr auto jobName = "faifocode-process-job";

// The daemon's own job; null until confineDaemonProcessTree succeeded.
HANDLE daemonJob = nullptr;
std::mutex daemonJobLock;

bool permitBreakaway(bool permitted) {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags =
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | (permitted ? DWORD(JOB_OBJECT_LIMIT_BREAKAWAY_OK) : 0);
    return ::SetInformationJobObject(daemonJob, JobObjectExtendedLimitInformation, &limits,
                                     sizeof(limits)) != FALSE;
}

// Child of the QProcess, so the job handle closes (killing leftovers) with it.
class ProcessJob final : public QObject {
  public:
    explicit ProcessJob(QProcess* process) : QObject(process), process_(process) {
        setObjectName(QLatin1String(jobName));
        job_ = createKillOnCloseJob();
        connect(process, &QProcess::started, this, [this] { assign(); });
        connect(process, &QProcess::finished, this, [this] { terminate(); });
    }
    ~ProcessJob() override {
        if (job_ != nullptr)
            ::CloseHandle(job_);
    }
    void terminate() {
        if (job_ != nullptr)
            ::TerminateJobObject(job_, 1);
    }

  private:
    void assign() {
        const qint64 pid = process_->processId();
        if (job_ == nullptr || pid <= 0)
            return;
        HANDLE handle =
            ::OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, static_cast<DWORD>(pid));
        if (handle == nullptr)
            return;
        // Fails when the process is already in a job that forbids nesting (pre-Windows 8);
        // the daemon-wide job still covers it then.
        ::AssignProcessToJobObject(job_, handle);
        ::CloseHandle(handle);
    }
    QProcess* process_;
    HANDLE job_{nullptr};
};

ProcessJob* findJob(QProcess* process) {
    // ProcessJob has no Q_OBJECT, so it is found by name as a plain QObject.
    return static_cast<ProcessJob*>(
        process->findChild<QObject*>(QLatin1String(jobName), Qt::FindDirectChildrenOnly));
}
} // namespace

void attachProcessTree(QProcess* process) {
    if (process != nullptr && findJob(process) == nullptr)
        new ProcessJob(process);
}

void killProcessTree(QProcess* process) {
    if (process == nullptr)
        return;
    if (auto* job = findJob(process))
        job->terminate();
    process->kill();
}

bool confineDaemonProcessTree(QString* error) {
    // Intentionally never closed: the handle's lifetime is the daemon's.
    static HANDLE job = createKillOnCloseJob();
    if (job == nullptr || !::AssignProcessToJobObject(job, ::GetCurrentProcess())) {
        if (error)
            *error = QStringLiteral("Unable to place FaifoEngine in a kill-on-close job object.");
        return false;
    }
    const std::lock_guard lock(daemonJobLock);
    daemonJob = job;
    return true;
}

bool launchOutsideDaemonProcessTree(const std::function<qint64(quint32)>& launch, QString* error) {
    const std::lock_guard lock(daemonJobLock);
    if (daemonJob == nullptr) // Nothing of ours to leave.
        return launch(0) != 0;
    const auto refuse = [error](const QString& reason) {
        qCritical("%s", qUtf8Printable(reason));
        if (error)
            *error = reason;
        return false;
    };
    // Withdraw a permission an earlier call could not, before granting it again.
    static bool stuck = false;
    if (stuck && !permitBreakaway(false))
        return refuse(QStringLiteral("FaifoEngine's job still permits breakaway."));
    stuck = false;
    if (!permitBreakaway(true))
        return refuse(QStringLiteral("Unable to let a job supervisor leave FaifoEngine's job."));
    qint64 pid = 0;
    bool withdrawn = false;
    {
        const auto withdraw = qScopeGuard([&withdrawn] { withdrawn = permitBreakaway(false); });
        pid = launch(CREATE_BREAKAWAY_FROM_JOB);
    }
    if (!withdrawn) {
        stuck = true;
        if (pid > 0)
            if (const HANDLE process = ::OpenProcess(PROCESS_TERMINATE, FALSE, DWORD(pid))) {
                ::TerminateProcess(process, 1);
                ::CloseHandle(process);
            }
        return refuse(QStringLiteral("Unable to withdraw breakaway from FaifoEngine's job."));
    }
    return pid != 0;
}
#else
void attachProcessTree(QProcess*) {}

void killProcessTree(QProcess* process) {
    if (process != nullptr)
        process->kill();
}

bool confineDaemonProcessTree(QString*) { return true; }

bool launchOutsideDaemonProcessTree(const std::function<qint64(quint32)>& launch, QString*) {
    return launch(0) != 0;
}
#endif
} // namespace faifocode::daemon
