#pragma once

#include <QtGlobal>

#if defined(Q_OS_WIN)
#include <QProcess>
#include <QString>
#include <QStringList>
#include <memory>
#include <optional>
#include <qt_windows.h>

// The Windows mechanisms of the job executor: job objects, the owner-only job directory, the
// control pipe's server and the launch of a suspended workload.
namespace faifocode::daemon::executor {
// A kill-on-close job object that permits no breakaway. Its handle is not inheritable, so the
// members are ended when this object is destroyed or its process dies.
class NativeJobObject final {
  public:
    static std::unique_ptr<NativeJobObject> create(QString* error);
    ~NativeJobObject();
    NativeJobObject(const NativeJobObject&) = delete;
    NativeJobObject& operator=(const NativeJobObject&) = delete;
    [[nodiscard]] bool assign(HANDLE process) const;
    [[nodiscard]] bool contains(HANDLE process) const;
    bool terminate() const;
    // nullopt when the job cannot be queried; never read as empty.
    [[nodiscard]] std::optional<int> activeProcesses() const;

  private:
    explicit NativeJobObject(HANDLE handle) : handle_(handle) {}
    HANDLE handle_;
};

// True when `path` has a protected access list whose entries all allow the current user only,
// and this user (or the token's default owner) owns it.
[[nodiscard]] bool privateToCurrentUser(const QString& path);

// True when the connected named pipe `pipe` is served by process `pid`.
[[nodiscard]] bool pipeServedBy(qintptr pipe, qint64 pid);

// Starts `process` with `creationFlags` and with its standard handles as the only handles it
// inherits. Keep the returned object until start() returned; restricted() is false when the
// restriction could not be applied, in which case nothing was inherited at all and the process
// must not be let run.
class NativeJobInheritance final {
  public:
    static std::shared_ptr<NativeJobInheritance> apply(QProcess& process, DWORD creationFlags);
    ~NativeJobInheritance();
    [[nodiscard]] bool restricted() const { return restricted_; }

  private:
    void prepare(QProcess::CreateProcessArguments* arguments);
    STARTUPINFOEXW startup_{};
    QByteArray attributes_;
    HANDLE handles_[3]{};
    bool restricted_{false};
};

// Starts `program` detached, with a console of its own, `creationFlags` and none of this
// process's handles. Returns its process handle, which the caller closes, or null.
[[nodiscard]] HANDLE startDetachedProcess(const QString& program, const QStringList& arguments,
                                          const QString& workingDirectory, DWORD creationFlags,
                                          QString* error);

// Resumes thread `thread` only when it belongs to process `owner`: a thread ID is reused once
// its thread ended.
[[nodiscard]] bool resumeThreadOf(DWORD thread, DWORD owner);

// Resumes a process created suspended. The open `process` keeps its PID from being reused.
[[nodiscard]] bool resumeProcess(HANDLE process);
} // namespace faifocode::daemon::executor
#endif
