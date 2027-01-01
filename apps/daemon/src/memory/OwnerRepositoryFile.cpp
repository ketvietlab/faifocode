#include "memory/OwnerRepositoryFile.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>

#if defined(Q_OS_UNIX)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace faifocode::daemon::repository_facts {
namespace {
constexpr qint64 maximumBytes = 4 * 1024 * 1024;

bool safeFile(QFile& file) {
#if defined(Q_OS_UNIX)
    struct stat status{};
    return ::fstat(file.handle(), &status) == 0 && S_ISREG(status.st_mode) &&
           status.st_uid == ::geteuid() && !(status.st_mode & 0077) && status.st_nlink == 1;
#else
    Q_UNUSED(file);
    return false;
#endif
}
} // namespace

OwnerRepositoryFile::OwnerRepositoryFile(QString path) : path_(std::move(path)) {}

std::optional<QJsonObject> OwnerRepositoryFile::read() const {
    if (path_.isEmpty())
        return temporary_;
    const QFileInfo info(path_);
    if (info.isSymLink())
        return {};
    if (!info.exists())
        return QJsonObject{};
#if defined(Q_OS_UNIX)
    const int handle = ::open(QFile::encodeName(path_).constData(),
                              O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (handle < 0)
        return {};
    QFile file;
    if (!file.open(handle, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
        ::close(handle);
        return {};
    }
#else
    QFile file(path_);
    if (!file.open(QIODevice::ReadOnly))
        return {};
#endif
    if (!safeFile(file))
        return {};
    const auto data = file.read(maximumBytes + 1);
    const auto document = QJsonDocument::fromJson(data);
    if (data.size() > maximumBytes || !document.isObject())
        return {};
    return document.object();
}

bool OwnerRepositoryFile::write(const QJsonObject& document) {
    if (path_.isEmpty()) {
        temporary_ = document;
        return true;
    }
    const auto data = QJsonDocument(document).toJson(QJsonDocument::Compact);
    if (data.size() > maximumBytes || QFileInfo(path_).isSymLink())
        return false;
    QSaveFile file(path_);
    return file.open(QIODevice::WriteOnly) &&
           file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) &&
           file.write(data) == data.size() && file.commit();
}

} // namespace faifocode::daemon::repository_facts
