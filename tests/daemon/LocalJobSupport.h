#pragma once

// Whether this machine can run managed process jobs at all. On Linux they need capabilities an
// administrator grants (ADR 0127), so a test that starts one is skipped, with the reason, where
// the machine lacks them. This asks the kernel and the user manager directly instead of the
// daemon's own probe: a capable machine whose probe fails must still fail its test.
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

#ifdef Q_OS_LINUX
// Runs in a child: the errno of the first namespace step the kernel refuses, or 0.
inline int namespaceRefusal() {
    const auto put = [](const char* path, const QByteArray& text) {
        const int fd = open(path, O_WRONLY | O_CLOEXEC);
        const bool written = fd >= 0 && write(fd, text.constData(), size_t(text.size())) >= 0;
        const int failure = written ? 0 : errno;
        if (fd >= 0)
            close(fd);
        return failure;
    };
    const QByteArray uid = "0 " + QByteArray::number(getuid()) + " 1";
    const QByteArray gid = "0 " + QByteArray::number(getgid()) + " 1";
    const pid_t child = fork();
    if (child < 0)
        return errno;
    if (child == 0) {
        if (unshare(CLONE_NEWUSER) != 0)
            _exit(errno);
        for (const int failure : {put("/proc/self/setgroups", "deny"),
                                  put("/proc/self/uid_map", uid), put("/proc/self/gid_map", gid)})
            if (failure != 0)
                _exit(failure);
        if (unshare(CLONE_NEWNS | CLONE_NEWPID | CLONE_NEWCGROUP) != 0 ||
            mount(nullptr, "/", nullptr, MS_REC | MS_PRIVATE, nullptr) != 0)
            _exit(errno);
        _exit(0);
    }
    int status = 0;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : EIO;
}
#endif

// Empty when managed process jobs can run here; otherwise what the machine lacks.
inline QString missingCapability() {
#ifdef Q_OS_LINUX
    static const QString missing = []() -> QString {
        if (geteuid() == 0)
            return QStringLiteral("the tests run as root, which managed jobs refuse");
        QFile mounts(QStringLiteral("/proc/mounts"));
        if (!mounts.open(QIODevice::ReadOnly) || !mounts.readAll().contains("nsdelegate"))
            return QStringLiteral("cgroup v2 is not mounted with nsdelegate");
        QProcess manager;
        manager.start(QStringLiteral("/usr/bin/systemctl"),
                      {QStringLiteral("--user"), QStringLiteral("show"),
                       QStringLiteral("--property=Version")});
        if (!manager.waitForFinished(10'000) || manager.exitCode() != 0)
            return QStringLiteral("no systemd user manager answers for this account");
        if (const int refused = namespaceRefusal(); refused != 0)
            return QStringLiteral("the kernel refuses unprivileged namespaces: %1 (errno=%2)")
                .arg(QString::fromLocal8Bit(std::strerror(refused)))
                .arg(refused);
        return {};
    }();
    return missing;
#else
    return {};
#endif
}

} // namespace local_jobs

// First statement of a test that starts a process job on this machine. A machine set up for
// these jobs sets FAIFOCODE_REQUIRE_LOCAL_JOBS=1, which turns the skip into a failure.
#define REQUIRE_LOCAL_JOBS()                                                                       \
    do {                                                                                           \
        const QString missing = local_jobs::missingCapability();                                   \
        if (!missing.isEmpty()) {                                                                  \
            const QByteArray reason =                                                              \
                "Managed process jobs cannot run on this machine: " + missing.toUtf8();            \
            if (qEnvironmentVariableIntValue("FAIFOCODE_REQUIRE_LOCAL_JOBS") == 1)                 \
                QFAIL(reason.constData());                                                         \
            QSKIP(reason.constData());                                                             \
        }                                                                                          \
    } while (false)
