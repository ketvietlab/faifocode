#pragma once

#include "terminal/TerminalHistory.h"

#include <QByteArray>
#include <QList>
#include <QString>

#include <memory>
#include <optional>

namespace faifocode::daemon::terminal {

struct ShellExit final {
    int code{-1};  // -1 when a signal ended it.
    int signal{0}; // 0 when it exited by itself.
};

// One login shell on a pseudo-terminal of this host, and the processes in its session. Linux
// only; elsewhere start() fails. It never waits, except in endNow().
class HostShell final {
  public:
    // `integrated` asks for the scripts that make the shell mark its prompts and commands.
    static std::unique_ptr<HostShell> start(const QString& directory, Grid grid, bool integrated,
                                            QString* error);
    ~HostShell();
    HostShell(const HostShell&) = delete;
    HostShell& operator=(const HostShell&) = delete;

    [[nodiscard]] QString path() const { return path_; }
    // The shell whose script was loaded, such as "bash"; "none" without one.
    [[nodiscard]] QString integration() const { return integration_; }
    [[nodiscard]] qint64 processId() const noexcept { return child_; }
    // The PTY's controlling end, non-blocking.
    [[nodiscard]] int terminal() const noexcept { return terminal_; }
    // Becomes readable when the shell exits; -1 where the kernel has no pidfd.
    [[nodiscard]] int exitDescriptor() const noexcept { return exitDescriptor_; }

    void setGrid(Grid grid) const;
    // The program that has the terminal now, or empty.
    [[nodiscard]] QString foregroundProgram() const;
    // Set once the shell has exited, although it stays unreaped until endStep() is through.
    [[nodiscard]] std::optional<ShellExit> exit() const;
    // Whether the session holds a process besides the shell, or the shell became another
    // program through exec.
    [[nodiscard]] bool busy() const;

    // SIGHUP to every process in the terminal's session.
    void hangUp() const;
    enum class Ending { Wait, Kill, Abandon };
    // Whether the session is over and the shell reaped. Kill sends SIGKILL to what is left,
    // except processes that ignore SIGHUP (nohup); Abandon no longer waits for processes that
    // even SIGKILL has not ended. The shell itself is always waited for.
    [[nodiscard]] bool endStep(Ending ending);
    // Ends all of them and waits for it, a little over `graceMs` at most. For a daemon that stops.
    static void endNow(const QList<HostShell*>& shells, int graceMs);

    // Whether this daemon's service forbids gaining privileges, so that sudo cannot work.
    [[nodiscard]] static bool noNewPrivileges();
    // The shell's whole environment: an allowlist, never what the daemon was started with.
    [[nodiscard]] static QList<QByteArray>
    environment(const QByteArray& user, const QByteArray& home, const QByteArray& shell);

  private:
    HostShell() = default;

    QString path_;
    QString integration_{QStringLiteral("none")};
    QString executable_;
    qint64 child_{-1};
    int terminal_{-1};
    int exitDescriptor_{-1};
    bool reaped_{false};
    std::optional<ShellExit> exit_;
};

} // namespace faifocode::daemon::terminal
