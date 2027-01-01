#include "memory/LocalRepositoryScope.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocalSocket>

#if defined(Q_OS_UNIX)
#include <cerrno>
#include <sys/socket.h>
#include <unistd.h>
#endif
#if defined(Q_OS_MACOS)
#include <libproc.h>
#include <sys/un.h>
#endif

namespace faifocode::daemon::repository_facts {
namespace {

[[maybe_unused]] bool ownerProgram(const QString& executable, const qint64 pid) {
    if (executable.isEmpty())
        return false;
    if (pid == QCoreApplication::applicationPid())
        return executable == QFileInfo(QCoreApplication::applicationFilePath()).canonicalFilePath();
    const QDir location(QCoreApplication::applicationDirPath());
    const QStringList allowed{"faifoctl", "FaifoCode", "faifocode-pro", "../MacOS/FaifoCode",
                              "../desktop/FaifoCode.app/Contents/MacOS/FaifoCode"};
    for (const auto& relative : allowed)
        if (executable == QFileInfo(location.filePath(relative)).canonicalFilePath())
            return true;
    return false;
}

} // namespace

QByteArray localOwnerPeer(const QLocalSocket& socket) {
    if (socket.state() != QLocalSocket::ConnectedState || socket.socketDescriptor() < 0)
        return {};
#if defined(Q_OS_UNIX)
    const int fd = int(socket.socketDescriptor());
    char peek{};
    const auto available = ::recv(fd, &peek, 1, MSG_PEEK | MSG_DONTWAIT);
    if (available == 0 || (available < 0 && errno != EAGAIN && errno != EWOULDBLOCK))
        return {};
#endif
#if defined(Q_OS_MACOS)
    uid_t uid{};
    gid_t gid{};
    pid_t pid{};
    socklen_t pidSize = sizeof(pid);
    if (::getpeereid(fd, &uid, &gid) != 0 || uid != ::geteuid() ||
        ::getsockopt(fd, SOL_LOCAL, LOCAL_PEERPID, &pid, &pidSize) != 0 || pid <= 0)
        return {};
    char path[PROC_PIDPATHINFO_MAXSIZE]{};
    struct proc_bsdinfo info{};
    if (::proc_pidpath(pid, path, sizeof(path)) <= 0 ||
        ::proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &info, sizeof(info)) != sizeof(info) ||
        !ownerProgram(QFile::decodeName(path), pid))
        return {};
    return QByteArray::number(uid) + ':' + QByteArray::number(pid) + ':' +
           QByteArray::number(qulonglong(info.pbi_start_tvsec)) + ':' +
           QByteArray::number(qulonglong(info.pbi_start_tvusec));
#elif defined(Q_OS_LINUX)
    struct ucred credentials{};
    socklen_t size = sizeof(credentials);
    if (::getsockopt(int(socket.socketDescriptor()), SOL_SOCKET, SO_PEERCRED, &credentials,
                     &size) != 0 ||
        credentials.uid != ::geteuid() || credentials.pid <= 0)
        return {};
    const QString process = "/proc/" + QString::number(credentials.pid);
    const QString target = QFileInfo(process + "/exe").symLinkTarget();
    QFile stat(process + "/stat");
    if (!ownerProgram(target, credentials.pid) || !stat.open(QIODevice::ReadOnly))
        return {};
    const QByteArray raw = stat.read(8192);
    const auto closing = raw.lastIndexOf(')');
    const auto fields = raw.mid(closing + 2).split(' ');
    if (closing < 0 || fields.size() <= 19)
        return {};
    return QByteArray::number(credentials.uid) + ':' + QByteArray::number(credentials.pid) + ':' +
           fields[19];
#else
    return {};
#endif
}

} // namespace faifocode::daemon::repository_facts
