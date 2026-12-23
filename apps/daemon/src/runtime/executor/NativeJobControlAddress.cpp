#include "runtime/executor/NativeJobControlAddress.h"

#include <QCryptographicHash>
#include <QFileInfo>

#if defined(Q_OS_WIN)
#include <qt_windows.h>
#else
#include <cerrno>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace faifocode::daemon::executor {
namespace {
QString jobHash(const QString& directory, const QString& lease) {
    return QString::fromLatin1(QCryptographicHash::hash(directory.toUtf8() + '\0' + lease.toUtf8(),
                                                        QCryptographicHash::Sha256)
                                   .toHex()
                                   .left(40));
}
} // namespace

#if defined(Q_OS_WIN)
QString controlAddress(const QString& directory, const QString& lease) {
    return QStringLiteral(R"(\\.\pipe\faifocode-job-)") + jobHash(directory, lease);
}

bool ensureControlDirectory(QString*) { return true; }

bool controlAddressExists(const QString& address) {
    // Waits for a free instance without connecting; only a missing pipe reports "not found".
    return ::WaitNamedPipeW(reinterpret_cast<LPCWSTR>(address.utf16()), 1) ||
           ::GetLastError() != ERROR_FILE_NOT_FOUND;
}
#else
namespace {
QString controlDirectory() {
#ifdef Q_OS_MACOS
    return QStringLiteral("/private/tmp/faifocode-jobs-%1").arg(geteuid());
#else
    return QStringLiteral("/tmp/faifocode-jobs-%1").arg(geteuid());
#endif
}
} // namespace

QString controlAddress(const QString& directory, const QString& lease) {
    return controlDirectory() + '/' + jobHash(directory, lease) + ".sock";
}

bool controlAddressExists(const QString& address) { return QFileInfo::exists(address); }

bool ensureControlDirectory(QString* error) {
    const auto path = controlDirectory().toLocal8Bit();
    if (mkdir(path.constData(), 0700) != 0 && errno != EEXIST) {
        if (error)
            *error = "Unable to create the private executor control directory.";
        return false;
    }
    struct stat status{};
    if (lstat(path.constData(), &status) != 0 || !S_ISDIR(status.st_mode) ||
        status.st_uid != geteuid() || (status.st_mode & 0077) != 0) {
        if (error)
            *error = "The executor control directory is not private or has an unexpected owner.";
        return false;
    }
    return true;
}
#endif
} // namespace faifocode::daemon::executor
