#pragma once

#include <QList>
#include <QString>

namespace faifocode {

// A process attached to a terminal device.
struct TerminalProcess final {
    qint64 pid{0};
    qint64 startedMicroseconds{0}; // Since the epoch: with the pid, what tells two processes apart.
    QString name;
    bool foreground{false};    // In the group that reads the keyboard; a pipeline has several.
    bool sessionLeader{false}; // The shell the tab started.

    bool operator==(const TerminalProcess&) const = default;
    // A pid is handed out again after its process ends, and a process may run another program.
    [[nodiscard]] bool isStill(const TerminalProcess& chosen) const {
        return pid == chosen.pid && startedMicroseconds == chosen.startedMicroseconds &&
               name == chosen.name;
    }
};

// The system's processes. Virtual so tests can count the reads and see what is signalled.
class TerminalProcessSystem {
  public:
    virtual ~TerminalProcessSystem() = default;
    [[nodiscard]] static TerminalProcessSystem& instance();

    // The processes on `device`, oldest first. One system call; nothing is read when it is empty.
    [[nodiscard]] virtual QList<TerminalProcess> onTerminal(const QString& device);
    // Returns 0, or the errno of the refusal.
    virtual int sendSignal(qint64 pid, int signal);
};

enum class TerminalSignalResult { Sent, Gone, NotPermitted, Failed };

// Signals `chosen` only when it is still the same process and still on `device`, read again right
// before sending: the user may have looked at a confirmation for minutes.
[[nodiscard]] TerminalSignalResult signalTerminalProcess(TerminalProcessSystem& system,
                                                         const QString& device,
                                                         const TerminalProcess& chosen, int signal);

} // namespace faifocode
