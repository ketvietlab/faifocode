#include "terminal/HostShell.h"

#if defined(Q_OS_LINUX)

#include "terminal/ShellIntegration.h"

#include <QDeadlineTimer>
#include <QFile>
#include <QFileInfo>
#include <QThread>

#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <pwd.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

namespace faifocode::daemon::terminal {
namespace {

constexpr int errorDescriptor = 3;
constexpr long highestScannedDescriptor = 65'536;

QString systemError(const QString& what, const int code) {
    return QStringLiteral("%1: %2").arg(what, QString::fromLocal8Bit(std::strerror(code)));
}

QByteArray procFile(const qint64 pid, const char* name) {
    QFile file(QStringLiteral("/proc/%1/%2").arg(pid).arg(QLatin1String(name)));
    return file.open(QIODevice::ReadOnly) ? file.read(16 * 1024) : QByteArray{};
}

struct ProcessState final {
    qint64 session{0};
    bool exited{true};
};

ProcessState processState(const qint64 pid) {
    const QByteArray stat = procFile(pid, "stat");
    // The name may hold spaces and parentheses; the fields start after the last one.
    const qsizetype close = stat.lastIndexOf(')');
    const QList<QByteArray> fields = stat.mid(close + 2).split(' ');
    if (close < 0 || fields.size() < 4)
        return {};
    return {fields.at(3).toLongLong(), fields.at(0) == "Z" || fields.at(0) == "X"};
}

bool ignoresHangUp(const qint64 pid) {
    const QList<QByteArray> lines = procFile(pid, "status").split('\n');
    for (const QByteArray& line : lines)
        if (line.startsWith("SigIgn:"))
            return (line.mid(7).trimmed().toULongLong(nullptr, 16) >> (SIGHUP - 1) & 1U) != 0;
    return false;
}

// Live processes in the session, in no order.
QList<qint64> sessionMembers(const qint64 session) {
    QList<qint64> result;
    DIR* directory = ::opendir("/proc");
    if (directory == nullptr)
        return {session};
    while (const dirent* entry = ::readdir(directory)) {
        char* end = nullptr;
        const long pid = std::strtol(entry->d_name, &end, 10);
        if (pid <= 0 || *end != '\0')
            continue;
        const ProcessState state = processState(pid);
        if (state.session == session && !state.exited)
            result.append(pid);
    }
    ::closedir(directory);
    return result;
}

// One process of the session, held so that a signal cannot reach another process that got its
// PID: the descriptor is opened first, and the process checked after that.
class Member final {
  public:
    Member(const qint64 pid, const qint64 session)
        : pid_(static_cast<pid_t>(pid)),
          descriptor_(static_cast<int>(::syscall(SYS_pidfd_open, pid_, 0))) {
        // Without pidfd (an old kernel, a seccomp filter) the check right before the signal is
        // all there is.
        if (descriptor_ < 0 && errno == ESRCH)
            return;
        const ProcessState state = processState(pid);
        present_ = state.session == session && !state.exited;
    }
    ~Member() {
        if (descriptor_ >= 0)
            ::close(descriptor_);
    }
    Member(const Member&) = delete;
    Member& operator=(const Member&) = delete;

    [[nodiscard]] bool present() const { return present_; }
    void send(const int signal) const {
        if (!present_)
            return;
        if (descriptor_ >= 0)
            ::syscall(SYS_pidfd_send_signal, descriptor_, signal, nullptr, 0);
        else
            ::kill(pid_, signal);
    }

  private:
    pid_t pid_;
    int descriptor_;
    bool present_{false};
};

struct Account final {
    QByteArray user;
    QByteArray home;
    QByteArray shell;
};

Account account() {
    Account result;
    passwd entry{};
    passwd* found = nullptr;
    std::vector<char> buffer(64 * 1024);
    if (::getpwuid_r(::getuid(), &entry, buffer.data(), buffer.size(), &found) == 0 &&
        found != nullptr) {
        result = {found->pw_name, found->pw_dir, found->pw_shell};
    }
    struct stat info{};
    if (!result.shell.startsWith('/') || ::stat(result.shell.constData(), &info) != 0 ||
        !S_ISREG(info.st_mode) || ::access(result.shell.constData(), X_OK) != 0)
        result.shell = "/bin/sh";
    if (!result.home.startsWith('/'))
        result.home = "/";
    return result;
}

winsize windowSize(const Grid grid) {
    winsize size{};
    size.ws_row = static_cast<unsigned short>(grid.rows);
    size.ws_col = static_cast<unsigned short>(grid.columns);
    return size;
}

struct Descriptor final {
    int value{-1};
    ~Descriptor() {
        if (value >= 0)
            ::close(value);
    }
    int release() { return std::exchange(value, -1); }
};

struct ChildPlan final {
    int terminal;
    int error;
    long descriptors;
    const char* directory;
    const char* shell;
    char* const* arguments;
    char* const* environment;
};

// Between fork and exec in a process with threads: async-signal-safe calls only.
[[noreturn]] void becomeShell(const ChildPlan& plan) {
    const auto fail = [](const int descriptor) {
        const int code = errno;
        [[maybe_unused]] const auto written = ::write(descriptor, &code, sizeof(code));
        ::_exit(127);
    };
    for (int number = 1; number < NSIG; ++number)
        ::signal(number, SIG_DFL);
    ::umask(022);
    if (::setsid() < 0 || ::ioctl(plan.terminal, TIOCSCTTY, 0) != 0)
        fail(plan.error);
    // Above the descriptors about to be replaced, whichever numbers the daemon had free.
    const int terminal = ::fcntl(plan.terminal, F_DUPFD_CLOEXEC, 10);
    const int error = ::fcntl(plan.error, F_DUPFD_CLOEXEC, 10);
    if (terminal < 0 || error < 0)
        fail(plan.error);
    for (int target = 0; target < 3; ++target)
        if (::dup2(terminal, target) < 0)
            fail(error);
    if (::dup3(error, errorDescriptor, O_CLOEXEC) < 0)
        fail(error);
    if (::syscall(SYS_close_range, errorDescriptor + 1, ~0U, 0) != 0)
        for (long descriptor = errorDescriptor + 1; descriptor < plan.descriptors; ++descriptor)
            ::close(static_cast<int>(descriptor));
    if (::chdir(plan.directory) != 0)
        fail(errorDescriptor);
    sigset_t none;
    ::sigemptyset(&none);
    ::sigprocmask(SIG_SETMASK, &none, nullptr);
    ::execve(plan.shell, plan.arguments, plan.environment);
    fail(errorDescriptor);
    ::_exit(127);
}

std::vector<char*> pointers(QList<QByteArray>& values) {
    std::vector<char*> result;
    for (QByteArray& value : values)
        result.push_back(value.data());
    result.push_back(nullptr);
    return result;
}

} // namespace

QList<QByteArray> HostShell::environment(const QByteArray& user, const QByteArray& home,
                                         const QByteArray& shell) {
    QList<QByteArray> result{
        "HOME=" + home,
        "USER=" + user,
        "LOGNAME=" + user,
        "SHELL=" + shell,
        "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin",
        "TERM=xterm-256color",
        "COLORTERM=truecolor",
        "TERM_PROGRAM=FaifoCode",
    };
    bool locale = false;
    static constexpr std::array inherited{"LANG",
                                          "LANGUAGE",
                                          "LC_ALL",
                                          "LC_CTYPE",
                                          "LC_COLLATE",
                                          "LC_MESSAGES",
                                          "LC_MONETARY",
                                          "LC_NUMERIC",
                                          "LC_TIME",
                                          "LC_ADDRESS",
                                          "LC_NAME",
                                          "LC_PAPER",
                                          "LC_TELEPHONE",
                                          "LC_MEASUREMENT",
                                          "LC_IDENTIFICATION",
                                          "DBUS_SESSION_BUS_ADDRESS"};
    for (const char* name : inherited) {
        const QByteArray value = qgetenv(name);
        if (value.isEmpty())
            continue;
        locale = locale || std::strncmp(name, "L", 1) == 0;
        result.append(QByteArray(name) + '=' + value);
    }
    if (!locale)
        result.append("LANG=C.UTF-8");
    QByteArray runtime = qgetenv("XDG_RUNTIME_DIR");
    if (runtime.isEmpty()) {
        const QByteArray standard = "/run/user/" + QByteArray::number(::getuid());
        struct stat info{};
        if (::stat(standard.constData(), &info) == 0 && S_ISDIR(info.st_mode) &&
            info.st_uid == ::getuid())
            runtime = standard;
    }
    if (!runtime.isEmpty())
        result.append("XDG_RUNTIME_DIR=" + runtime);
    return result;
}

bool HostShell::noNewPrivileges() { return ::prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) == 1; }

std::unique_ptr<HostShell> HostShell::start(const QString& directory, const Grid grid,
                                            const bool integrated, QString* error) {
    const auto failed = [error](const QString& what, const int code) {
        *error = systemError(what, code);
        return std::unique_ptr<HostShell>{};
    };
    // Close-on-exec from the start: other threads of the daemon start processes too, and one
    // that inherited the terminal would keep it from hanging up.
    Descriptor controller{::posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC)};
    if (controller.value < 0 || ::grantpt(controller.value) != 0 ||
        ::unlockpt(controller.value) != 0)
        return failed(QStringLiteral("Unable to open a terminal"), errno);
    std::array<char, 128> name{};
    if (const int code = ::ptsname_r(controller.value, name.data(), name.size()); code != 0)
        return failed(QStringLiteral("Unable to open a terminal"), code);
    Descriptor terminal{::open(name.data(), O_RDWR | O_NOCTTY | O_CLOEXEC)};
    if (terminal.value < 0)
        return failed(QStringLiteral("Unable to open a terminal"), errno);
    const winsize size = windowSize(grid);
    ::ioctl(controller.value, TIOCSWINSZ, &size);
    termios attributes{};
    if (::tcgetattr(terminal.value, &attributes) == 0) {
        attributes.c_iflag |= IUTF8; // Backspace removes a character, not a byte.
        ::tcsetattr(terminal.value, TCSANOW, &attributes);
    }
    std::array<int, 2> pipe{-1, -1};
    if (::pipe2(pipe.data(), O_CLOEXEC) != 0)
        return failed(QStringLiteral("Unable to start the shell"), errno);
    Descriptor reading{pipe[0]};
    Descriptor writing{pipe[1]};

    const Account user = account();
    const QByteArray folder = QFile::encodeName(directory);
    // A leading "-" makes it a login shell.
    QList<QByteArray> arguments{'-' + user.shell.mid(user.shell.lastIndexOf('/') + 1)};
    QList<QByteArray> variables = environment(user.user, user.home, user.shell);
    ShellStart scripted;
    if (integrated) {
        // No ZDOTDIR: a login on this host has none before the shell's own files set it.
        scripted = shellStartFor(QFile::decodeName(user.shell), {}, true);
        if (scripted.integrated) {
            arguments = scripted.arguments;
            for (const auto& [variable, value] : scripted.environment)
                variables.append(variable + '=' + value);
        }
    }
    const std::vector<char*> argumentPointers = pointers(arguments);
    const std::vector<char*> variablePointers = pointers(variables);
    const long limit = ::sysconf(_SC_OPEN_MAX);
    const ChildPlan plan{terminal.value,
                         writing.value,
                         limit > 0 ? std::min(limit, highestScannedDescriptor)
                                   : highestScannedDescriptor,
                         folder.constData(),
                         user.shell.constData(),
                         argumentPointers.data(),
                         variablePointers.data()};

    // The daemon's signal handlers must not run in the child before it has reset them.
    sigset_t all;
    sigset_t previous;
    ::sigfillset(&all);
    ::pthread_sigmask(SIG_SETMASK, &all, &previous);
    const pid_t child = ::fork();
    const int forkError = errno;
    if (child == 0)
        becomeShell(plan);
    ::pthread_sigmask(SIG_SETMASK, &previous, nullptr);
    if (child < 0)
        return failed(QStringLiteral("Unable to start the shell"), forkError);

    ::close(writing.release());
    int startError = 0;
    ssize_t count = 0;
    do {
        count = ::read(reading.value, &startError, sizeof(startError)); // Ends at exec.
    } while (count < 0 && errno == EINTR);
    if (count > 0) {
        while (::waitpid(child, nullptr, 0) < 0 && errno == EINTR) {
        }
        return failed(QStringLiteral("Unable to start the shell"), startError);
    }

    std::unique_ptr<HostShell> shell(new HostShell);
    shell->child_ = child;
    shell->path_ = QFile::decodeName(user.shell);
    if (scripted.integrated)
        shell->integration_ = QFileInfo(shell->path_).fileName();
    shell->executable_ = QFile::symLinkTarget(QStringLiteral("/proc/%1/exe").arg(child));
    ::fcntl(controller.value, F_SETFL, ::fcntl(controller.value, F_GETFL, 0) | O_NONBLOCK);
    shell->terminal_ = controller.release();
    shell->exitDescriptor_ = static_cast<int>(::syscall(SYS_pidfd_open, child, 0));
    return shell;
}

HostShell::~HostShell() {
    if (!reaped_)
        endNow({this}, 0);
    if (terminal_ >= 0)
        ::close(terminal_);
    if (exitDescriptor_ >= 0)
        ::close(exitDescriptor_);
}

void HostShell::setGrid(const Grid grid) const {
    const winsize size = windowSize(grid);
    ::ioctl(terminal_, TIOCSWINSZ, &size); // The kernel tells the foreground program.
}

QString HostShell::foregroundProgram() const {
    const pid_t group = ::tcgetpgrp(terminal_);
    return group > 0 ? QString::fromLocal8Bit(procFile(group, "comm").trimmed()) : QString{};
}

std::optional<ShellExit> HostShell::exit() const {
    if (exit_)
        return exit_;
    siginfo_t info{};
    // WNOWAIT: the zombie keeps the session id from being given to another process.
    if (::waitid(P_PID, static_cast<id_t>(child_), &info, WEXITED | WNOHANG | WNOWAIT) != 0 ||
        info.si_pid == 0)
        return std::nullopt;
    if (info.si_code == CLD_EXITED)
        return ShellExit{info.si_status, 0};
    return ShellExit{-1, info.si_status};
}

bool HostShell::busy() const {
    const QList<qint64> members = sessionMembers(child_);
    if (std::any_of(members.begin(), members.end(), [this](qint64 pid) { return pid != child_; }))
        return true;
    return QFile::symLinkTarget(QStringLiteral("/proc/%1/exe").arg(child_)) != executable_;
}

void HostShell::hangUp() const {
    const QList<qint64> members = sessionMembers(child_);
    for (const qint64 pid : members) {
        const Member member(pid, child_);
        member.send(SIGHUP);
        member.send(SIGCONT); // A stopped job would not see the hangup.
    }
}

bool HostShell::endStep(const Ending ending) {
    if (reaped_)
        return true;
    bool waiting = false;
    const QList<qint64> members = sessionMembers(child_);
    for (const qint64 pid : members) {
        const Member member(pid, child_);
        if (!member.present() || (pid != child_ && ignoresHangUp(pid)))
            continue;
        if (ending != Ending::Wait)
            member.send(SIGKILL);
        waiting = waiting || pid == child_ || ending != Ending::Abandon;
    }
    if (waiting)
        return false;
    exit_ = exit();
    if (!exit_)
        return false;
    while (::waitpid(static_cast<pid_t>(child_), nullptr, 0) < 0 && errno == EINTR) {
    }
    reaped_ = true;
    return true;
}

void HostShell::endNow(const QList<HostShell*>& shells, const int graceMs) {
    constexpr int killMs = 1'000;
    for (const HostShell* shell : shells)
        if (!shell->reaped_)
            shell->hangUp();
    const QDeadlineTimer grace(graceMs);
    const QDeadlineTimer limit(graceMs + killMs);
    for (bool over = false; !over;) {
        const auto ending = limit.hasExpired()   ? Ending::Abandon
                            : grace.hasExpired() ? Ending::Kill
                                                 : Ending::Wait;
        over = true;
        for (HostShell* shell : shells)
            over = shell->endStep(ending) && over;
        if (limit.hasExpired())
            return;
        if (!over)
            QThread::msleep(20);
    }
}

} // namespace faifocode::daemon::terminal

#else

namespace faifocode::daemon::terminal {

// Machine terminals are a Linux host's; the app owns the terminals of This Mac.
std::unique_ptr<HostShell> HostShell::start(const QString&, Grid, bool, QString* error) {
    *error = QStringLiteral("Terminals are available on a Linux FaifoEngine only.");
    return {};
}
HostShell::~HostShell() { Q_UNUSED(reaped_) }
void HostShell::setGrid(Grid) const {}
QString HostShell::foregroundProgram() const { return {}; }
std::optional<ShellExit> HostShell::exit() const { return ShellExit{}; }
bool HostShell::busy() const { return false; }
void HostShell::hangUp() const {}
bool HostShell::endStep(Ending) { return true; }
void HostShell::endNow(const QList<HostShell*>&, int) {}
bool HostShell::noNewPrivileges() { return false; }
QList<QByteArray> HostShell::environment(const QByteArray&, const QByteArray&, const QByteArray&) {
    return {};
}

} // namespace faifocode::daemon::terminal

#endif