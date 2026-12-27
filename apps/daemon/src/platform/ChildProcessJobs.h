#pragma once

#include <QHash>
#include <QObject>

#include <functional>

namespace faifocode::daemon {
// Job Objects for processes a provider sidecar started, so that one of them and everything it
// started can be ended without ending the sidecar. A process stays in its job after the shell
// between them has exited. The jobs do not end their processes when closed: only terminate()
// does. Windows only; elsewhere nothing is attached.
class ChildProcessJobs final : public QObject {
  public:
    explicit ChildProcessJobs(QObject* parent = nullptr) : QObject(parent) {}
    ~ChildProcessJobs() override;

    // Puts `pid` in a job of its own. False unless it is a running descendant of `ancestor`,
    // so a PID that now names another process is never taken.
    bool attach(qint64 pid, qint64 ancestor);
    // Ends every process in the job of `pid`. `done` runs once from the event loop: true when
    // the job holds no process, false when there is no job or processes remain after a short
    // wait. It does not run when the job is released or cleared first.
    void terminate(qint64 pid, std::function<void(bool)> done);
    // Forgets the job of `pid`; what runs in it keeps running.
    void release(qint64 pid);
    void clear();

  private:
    void confirmEmpty(qint64 pid, quint64 generation, int remainingMs,
                      std::function<void(bool)> done);
    struct Job {
        void* handle{nullptr};
        quint64 generation{0};
    };
    QHash<qint64, Job> jobs_;
    quint64 nextGeneration_{1};
};
} // namespace faifocode::daemon
