#include "workspace/OwnerTrash.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QUrl>

namespace faifocode::daemon {

#if defined(Q_OS_LINUX)
namespace {

constexpr auto ownerOnly = QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner;

// Refuses a link in place of the folder, which would send the file somewhere else.
bool ownFolder(const QString& path) {
    if (!QFileInfo::exists(path) && !QDir().mkdir(path, ownerOnly))
        return false;
    const QFileInfo folder(path);
    return folder.isDir() && !folder.isSymLink();
}

} // namespace

bool copyFileToTrash(const QString& path, const QString& dataHome,
                     const std::function<bool()>& unchanged) {
    const QFileInfo source(path);
    if (!source.isSymLink() && !source.isFile())
        return false;
    const QString trash = dataHome + QStringLiteral("/Trash");
    if (!QDir().mkpath(dataHome) || !ownFolder(trash) || !ownFolder(trash + "/files") ||
        !ownFolder(trash + "/info"))
        return false;

    // The information file reserves the name, as the specification asks.
    QString name = source.fileName();
    QFile info;
    for (int attempt = 2; attempt < 1000; ++attempt) {
        const QFileInfo taken(trash + "/files/" + name);
        info.setFileName(trash + "/info/" + name + ".trashinfo");
        if (!taken.exists() && !taken.isSymLink() &&
            info.open(QIODevice::WriteOnly | QIODevice::NewOnly))
            break;
        name = QStringLiteral("%1.%2").arg(source.fileName()).arg(attempt);
    }
    if (!info.isOpen())
        return false;
    const QByteArray record =
        "[Trash Info]\nPath=" + QUrl::toPercentEncoding(path, "/") + "\nDeletionDate=" +
        QDateTime::currentDateTime().toString("yyyy-MM-ddTHH:mm:ss").toLatin1() + '\n';
    const bool recorded = info.write(record) == record.size() && info.flush();
    info.close();

    const QString target = trash + "/files/" + name;
    const bool copied = recorded && (source.isSymLink() ? QFile::link(source.readSymLink(), target)
                                                        : QFile::copy(path, target));
    if (copied && unchanged() && QFile::remove(path))
        return true;
    if (copied)
        QFile::remove(target);
    info.remove();
    return false;
}
#endif

bool moveFileToTrash(const QString& path, const std::function<bool()>& unchanged) {
    if (QFile::moveToTrash(path))
        return true;
#if defined(Q_OS_LINUX)
    return copyFileToTrash(
        path, QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation), unchanged);
#else
    return false;
#endif
}

} // namespace faifocode::daemon
