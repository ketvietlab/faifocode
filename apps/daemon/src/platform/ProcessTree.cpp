#include "platform/ProcessTree.h"

#include <QObject>
#include <QPointer>
#include <QTimer>

#include <memory>
#include <utility>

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

namespace detail {
bool launchWithBreakaway(const std::function<bool(bool)>& permit, bool& stuck,
                         const std::function<qintptr(quint32)>& launch, QString* error) {
    const auto refuse = [error](const QString& reason) {
        qCritical("%s", qUtf8Printable(reason));
        if (error)
            *error = reason;
        return false;
    };
    // Withdraw a permission an earlier call could not, before granting it again.
    if (stuck && !permit(false))
        return refuse(QStringLiteral("FaifoEngine's job still permits breakaway."));
    stuck = false;
    if (!permit(true))
        return refuse(QStringLiteral("Unable to let a job supervisor leave FaifoEngine's job."));
    HANDLE process = nullptr;
    const auto close = qScopeGuard([&process] {
        if (process != nullptr)
            ::CloseHandle(process);
    });
    bool withdrawn = false;
    {
        const auto withdraw = qScopeGuard([&] { withdrawn = permit(false); });
        process = reinterpret_cast<HANDLE>(launch(CREATE_BREAKAWAY_FROM_JOB));
    }
    if (!withdrawn) {
        stuck = true;
        // The handle CreateProcess returned: a PID could name another process by now.
        if (process != nullptr)
            ::TerminateProcess(process, 1);
        return refuse(QStringLiteral("Unable to withdraw breakaway from FaifoEngine's job."));
    }
    return process != nullptr;
}
} // namespace detail

bool launchOutsideDaemonProcessTree(const std::function<qintptr(quint32)>& launch, QString* error) {
    const std::lock_guard lock(daemonJobLock);
    if (daemonJob == nullptr) { // Nothing of ours to leave.
        const auto process = reinterpret_cast<HANDLE>(launch(0));
        if (process == nullptr)
            return false;
        ::CloseHandle(process);
        return true;
    }
    static bool stuck = false;
    return detail::launchWithBreakaway(permitBreakaway, stuck, launch, error);
}
#else
void attachProcessTree(QProcess*) {}

void killProcessTree(QProcess* process) {
    if (process != nullptr)
        process->kill();
}

bool confineDaemonProcessTree(QString*) { return true; }

bool launchOutsideDaemonProcessTree(const std::function<qintptr(quint32)>& launch, QString*) {
    return launch(0) != 0;
}
#endif

void endProcessInBackground(QProcess* process, QObject* context, std::function<void()> ended) {
    constexpr int graceMs = 500;
    // Queued, because a blocking stop of the same process emits `finished` from inside it.
    const auto finish = [context = QPointer<QObject>(context), ended = std::move(ended),
                         settled = std::make_shared<bool>(false)] {
        if (!context || std::exchange(*settled, true))
            return;
        QMetaObject::invokeMethod(context.data(), ended, Qt::QueuedConnection);
    };
    if (process == nullptr || process->state() == QProcess::NotRunning) {
        finish();
        return;
    }
    auto* watch = new QTimer(context);
    watch->setSingleShot(true);
    const auto settle = [watch = QPointer<QTimer>(watch), finish] {
        if (watch)
            watch->deleteLater();
        finish();
    };
    QObject::connect(process, &QProcess::finished, watch, settle);
    QObject::connect(process, &QObject::destroyed, watch, settle);
    QObject::connect(watch, &QTimer::timeout, watch,
                     [process = QPointer<QProcess>(process), watch, settle,
                      killed = std::make_shared<bool>(false)] {
                         if (!process || std::exchange(*killed, true)) {
                             settle();
                             return;
                         }
                         killProcessTree(process);
                         watch->start(graceMs);
                     });
    watch->start(graceMs);
    process->terminate();
}
} // namespace faifocode::daemon
