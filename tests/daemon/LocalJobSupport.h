#pragma once

// Whether this machine can run managed process jobs at all. On Linux they need capabilities an
// administrator grants (ADR 0127), so a test that starts one is skipped, with the reason, where
// the machine lacks them. This asks the kernel and the user manager directly instead of the
// daemon's own probe: a capable machine whose probe fails must still fail its test. A check that
// breaks proves nothing about the machine, so it fails the test instead of skipping it.
#include <QByteArray>
#include <QFile>
#include <QProcess>
#include <QString>
#include <QtTest>

#ifdef Q_OS_LINUX
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sched.h>
#include <sys/mount.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace local_jobs {

struct Answer {
    QString missing; // What the machine lacks.
    QString broken;  // Why a check could not tell.
    bool capable() const { return missing.isEmpty() && broken.isEmpty(); }
};

enum class Verdict { Run, Skip, Fail };

// `required`: this machine is set up for the jobs, so lacking a capability is a failure too.
inline Verdict verdictOf(const Answer& answer, const bool required) {
    if (answer.capable())
        return Verdict::Run;
    return !answer.broken.isEmpty() || required ? Verdict::Fail : Verdict::Skip;
}

inline QByteArray reasonOf(const Answer& answer) {
    return answer.broken.isEmpty()
               ? "Managed process jobs cannot run on this machine: " + answer.missing.toUtf8()
               : "Checking for managed process jobs failed: " + answer.broken.toUtf8();
}

#ifdef Q_OS_LINUX
inline QString errnoText(const int error) {
    return QStringLiteral("%1 (errno=%2)")
        .arg(QString::fromLocal8Bit(std::strerror(error)))
        .arg(error);
}

struct NamespaceStep {
    enum Name : int { Create, Map, Mount } name;
    int error; // 0 once every step passed.
};

// Runs in a forked child: the first step that failed.
inline NamespaceStep enterNamespaces() {
    const QByteArray uid = "0 " + QByteArray::number(getuid()) + " 1";
    const QByteArray gid = "0 " + QByteArray::number(getgid()) + " 1";
    const auto put = [](const char* path, const QByteArray& text) {
        const int fd = open(path, O_WRONLY | O_CLOEXEC);
        const bool written = fd >= 0 && write(fd, text.constData(), size_t(text.size())) >= 0;
        const int failure = written ? 0 : errno;
        if (fd >= 0)
            close(fd);
        return failure;
    };
    if (unshare(CLONE_NEWUSER) != 0)
        return {NamespaceStep::Create, errno};
    for (const int failure : {put("/proc/self/setgroups", "deny"), put("/proc/self/uid_map", uid),
                              put("/proc/self/gid_map", gid)})
        if (failure != 0)
            return {NamespaceStep::Map, failure};
    if (unshare(CLONE_NEWNS | CLONE_NEWPID | CLONE_NEWCGROUP) != 0)
        return {NamespaceStep::Create, errno};
    if (mount(nullptr, "/", nullptr, MS_REC | MS_PRIVATE, nullptr) != 0)
        return {NamespaceStep::Mount, errno};
    return {NamespaceStep::Mount, 0};
}

// The errors with which a kernel denies a step: by policy, or for creating a namespace also
// because it is limited to none or was built without them.
inline bool refusedByKernel(const NamespaceStep& step) {
    if (step.error == EPERM || step.error == EACCES)
        return true;
    return step.name == NamespaceStep::Create && (step.error == ENOSPC || step.error == EUSERS ||
                                                  step.error == EINVAL || step.error == ENOSYS);
}

inline Answer namespaces(NamespaceStep (*steps)() = enterNamespaces,
                         pid_t (*forkChild)() = ::fork) {
    int ends[2];
    if (pipe2(ends, O_CLOEXEC) != 0)
        return {{}, QStringLiteral("no pipe for the namespace check: ") + errnoText(errno)};
    const pid_t child = forkChild();
    if (child == 0) {
        const NamespaceStep step = steps();
        _exit(write(ends[1], &step, sizeof step) == ssize_t(sizeof step) ? 0 : 1);
    }
    const int forkError = errno;
    close(ends[1]);
    if (child < 0) {
        close(ends[0]);
        return {{}, QStringLiteral("the namespace check did not start: ") + errnoText(forkError)};
    }
    NamespaceStep step{};
    ssize_t size = 0;
    while ((size = read(ends[0], &step, sizeof step)) < 0 && errno == EINTR) {
    }
    close(ends[0]);
    int status = 0;
    pid_t reaped = 0;
    while ((reaped = waitpid(child, &status, 0)) < 0 && errno == EINTR) {
    }
    if (reaped != child || size != ssize_t(sizeof step) || !WIFEXITED(status) ||
        WEXITSTATUS(status) != 0)
        return {{},
                QStringLiteral("the namespace check ended without an answer (wait status %1)")
                    .arg(status)};
    if (step.error == 0)
        return {};
    if (refusedByKernel(step))
        return {QStringLiteral("the kernel refuses unprivileged namespaces: ") +
                    errnoText(step.error),
                {}};
    return {{},
            QStringLiteral("the namespace check failed at step %1: %2")
                .arg(int(step.name))
                .arg(errnoText(step.error))};
}

// Runs a command to its end; `broken` is set unless it exited by itself.
struct Finished {
    int code{-1};
    QByteArray output;
    QByteArray errors;
    QString broken;
};
inline Finished finish(const QStringList& command, const QByteArray& input = {}) {
    QProcess process;
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
    process.setProcessEnvironment(environment);
    process.start(command.first(), command.mid(1));
    if (process.waitForStarted(10'000)) {
        process.write(input);
        process.closeWriteChannel();
        process.waitForFinished(15'000);
    }
    Finished result;
    if (process.state() != QProcess::NotRunning || process.exitStatus() != QProcess::NormalExit ||
        process.error() == QProcess::FailedToStart) {
        result.broken =
            QStringLiteral("%1 did not finish: %2").arg(command.first(), process.errorString());
        process.kill();
        process.waitForFinished(1'000);
        return result;
    }
    result.code = process.exitCode();
    result.output = process.readAllStandardOutput().trimmed();
    result.errors = process.readAllStandardError().trimmed();
    return result;
}

inline Answer userManager(const QString& systemctl = QStringLiteral("/usr/bin/systemctl")) {
    if (!QFile::exists(systemctl))
        return {QStringLiteral("systemd is not installed"), {}};
    const auto shown = finish({systemctl, QStringLiteral("--user"), QStringLiteral("show"),
                               QStringLiteral("--property=Version")});
    if (!shown.broken.isEmpty())
        return {{}, shown.broken};
    if (shown.code == 0)
        return {};
    // How systemctl says that no manager listens for this account.
    if (shown.errors.contains("Failed to connect to "))
        return {QStringLiteral("no systemd user manager answers for this account"), {}};
    return {{},
            QStringLiteral("systemctl exited with %1: %2")
                .arg(shown.code)
                .arg(QString::fromUtf8(shown.errors))};
}

// A transient user service with delegation, as the executor starts its supervisor.
inline QStringList delegatedService() {
    return {QStringLiteral("/usr/bin/systemd-run"),
            QStringLiteral("--user"),
            QStringLiteral("--quiet"),
            QStringLiteral("--collect"),
            QStringLiteral("--wait"),
            QStringLiteral("--pipe"),
            QStringLiteral("--property=Type=exec"),
            QStringLiteral("--property=Delegate=yes"),
            QStringLiteral("--property=RuntimeMaxSec=10s")};
}

// Whether a user service may create a cgroup domain below its own and kill it as a whole.
// `launcher` puts the check into such a service; the paths differ only in this header's test.
inline Answer delegatedDomain(const QStringList& launcher = delegatedService(),
                              const QString& hierarchy = QStringLiteral("/sys/fs/cgroup"),
                              const QString& membership = QStringLiteral("/proc/self/cgroup")) {
    // Read from standard input: systemd-run would expand the variables of a command line.
    // Not a raw string, which moc misreads in a header that tests include.
    static const QByteArray script =
        "own=$(sed -n 's/^0:://p' \"$2\") || exit 3\n"
        "domain=\"$1$own\"\n"
        "[ -n \"$own\" ] && [ -e \"$domain/cgroup.procs\" ] || exit 4\n"
        "if ! [ -w \"$domain\" ] || ! [ -w \"$domain/cgroup.procs\" ]; then\n"
        "    echo \"missing=cgroup v2 is not delegated to this account's user services\"\n"
        "    exit 0\n"
        "fi\n"
        "mkdir \"$domain/check\" || exit 5\n"
        "if ! [ -e \"$domain/check/cgroup.kill\" ]; then\n"
        "    answer=\"missing=cgroup v2 offers no cgroup.kill\"\n"
        "elif ! type=$(cat \"$domain/check/cgroup.type\") || [ -z \"$type\" ]; then\n"
        "    answer=\n"
        "elif [ \"$type\" != domain ]; then\n"
        "    answer=\"missing=a delegated cgroup is not a domain\"\n"
        "elif echo 1 > \"$domain/check/cgroup.kill\"; then\n"
        "    answer=capable\n"
        "else\n"
        "    answer=\n"
        "fi\n"
        "rmdir \"$domain/check\" || exit 6\n"
        "[ -n \"$answer\" ] || exit 7\n"
        "echo \"$answer\"\n";
    const auto checked =
        finish(launcher + QStringList{QStringLiteral("/bin/sh"), QStringLiteral("-s"),
                                      QStringLiteral("--"), hierarchy, membership},
               script);
    if (!checked.broken.isEmpty())
        return {{}, checked.broken};
    if (checked.code == 0 && checked.output == "capable")
        return {};
    if (checked.code == 0 && checked.output.startsWith("missing="))
        return {QString::fromUtf8(checked.output.mid(qstrlen("missing="))), {}};
    return {{},
            QStringLiteral("the cgroup check exited with %1: %2")
                .arg(checked.code)
                .arg(QString::fromUtf8(checked.errors))};
}

inline Answer askMachine() {
    if (geteuid() == 0)
        return {QStringLiteral("the tests run as root, which managed jobs refuse"), {}};
    QFile mounts(QStringLiteral("/proc/mounts"));
    if (!mounts.open(QIODevice::ReadOnly))
        return {{}, QStringLiteral("/proc/mounts: ") + mounts.errorString()};
    if (!mounts.readAll().contains("nsdelegate"))
        return {QStringLiteral("cgroup v2 is not mounted with nsdelegate"), {}};
    for (const auto& answer : {userManager(), delegatedDomain(), namespaces()})
        if (!answer.capable())
            return answer;
    return {};
}
#endif

inline Answer machine() {
#ifdef Q_OS_LINUX
    static const Answer answer = askMachine();
    return answer;
#else
    return {};
#endif
}

} // namespace local_jobs

#define REQUIRE_LOCAL_JOBS_GIVEN(given)                                                            \
    do {                                                                                           \
        const local_jobs::Answer answer = (given);                                                 \
        const QByteArray reason = local_jobs::reasonOf(answer);                                    \
        switch (local_jobs::verdictOf(                                                             \
            answer, qEnvironmentVariableIntValue("FAIFOCODE_REQUIRE_LOCAL_JOBS") == 1)) {          \
        case local_jobs::Verdict::Run:                                                             \
            break;                                                                                 \
        case local_jobs::Verdict::Skip:                                                            \
            QSKIP(reason.constData());                                                             \
        case local_jobs::Verdict::Fail:                                                            \
            QFAIL(reason.constData());                                                             \
        }                                                                                          \
    } while (false)

// First statement of a test that starts a process job on this machine. A machine set up for
// these jobs sets FAIFOCODE_REQUIRE_LOCAL_JOBS=1, which turns the skip into a failure.
#define REQUIRE_LOCAL_JOBS() REQUIRE_LOCAL_JOBS_GIVEN(local_jobs::machine())
