// ADR 0140: the folders a task gets beside its repository, and how one is told from another.
#include "runtime/TaskPlaceFolders.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStorageInfo>
#include <QUuid>

#ifdef Q_OS_UNIX
#include <sys/stat.h>
#include <unistd.h>
#endif
#ifdef Q_OS_MACOS
#include <sys/attr.h>
#endif
#ifdef Q_OS_LINUX
#include <sys/vfs.h>
#endif

#include <array>
#include <cstring>

namespace faifocode::daemon::task_places {
namespace {

// A folder with nothing but the marker of an earlier attempt can be taken again.
bool isUnused(const QString& folder) {
    const QStringList entries = QDir(folder).entryList(QDir::AllEntries | QDir::Hidden |
                                                       QDir::System | QDir::NoDotAndDotDot);
    return entries.isEmpty() || entries == QStringList{markerFile};
}

QString makeFolder(const QString& path, const QString& marker) {
    const QFileInfo found(path);
    if (found.exists() || found.isSymLink()) {
        if (!found.isSymLink() && found.isDir() && markerIn(path) == marker)
            return {};
        if (found.isSymLink() || !found.isDir() || !isUnused(path))
            return QStringLiteral("%1 already exists.").arg(path);
    } else if (!QDir().mkdir(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner)) {
        return QStringLiteral("%1 could not be made.").arg(path);
    }
    QSaveFile file(QDir(path).filePath(markerFile));
    const QJsonObject content{
        {QStringLiteral("marker"), marker},
        {QStringLiteral("note"),
         QStringLiteral("FaifoCode made this folder for one team task and removes it after the "
                        "task's merge.")}};
    if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(content).toJson()) < 0 ||
        !file.commit())
        return QStringLiteral("%1 could not be written.").arg(path);
    return {};
}

} // namespace

QString volumeOf(const QString& path) {
#if defined(Q_OS_MACOS)
    // getattrlist answers for the volume at its mount point only.
    const QByteArray root = QFile::encodeName(QStorageInfo(path).rootPath());
    attrlist wanted{};
    wanted.bitmapcount = ATTR_BIT_MAP_COUNT;
    wanted.volattr = ATTR_VOL_INFO | ATTR_VOL_UUID;
    struct __attribute__((packed)) {
        quint32 size;
        std::array<unsigned char, 16> uuid;
    } answer{};
    if (root.isEmpty() ||
        ::getattrlist(root.constData(), &wanted, &answer, sizeof(answer), 0) != 0 ||
        answer.size < sizeof(answer))
        return {};
    const QUuid uuid =
        QUuid::fromRfc4122(QByteArrayView(reinterpret_cast<const char*>(answer.uuid.data()), 16));
    return uuid.isNull() ? QString{} : uuid.toString(QUuid::WithoutBraces);
#elif defined(Q_OS_LINUX)
    const QString device =
        QFileInfo(QString::fromLocal8Bit(QStorageInfo(path).device())).canonicalFilePath();
    if (device.startsWith(QStringLiteral("/dev/"))) {
        const QDir ids(QStringLiteral("/dev/disk/by-uuid"));
        for (const QFileInfo& id : ids.entryInfoList(QDir::Files | QDir::System))
            if (id.canonicalFilePath() == device)
                return id.fileName();
    }
    // Containers do not show the disk. Where this number changes with the device, a folder only
    // stops being recognized, which keeps it.
    struct statfs facts{};
    if (::statfs(QFile::encodeName(path).constData(), &facts) != 0)
        return {};
    std::array<quint32, 2> id{};
    static_assert(sizeof(facts.f_fsid) == sizeof(id));
    std::memcpy(id.data(), &facts.f_fsid, sizeof(id));
    return id[0] == 0 && id[1] == 0
               ? QString{}
               : QStringLiteral("fs-%1-%2").arg(id[0], 0, 16).arg(id[1], 0, 16);
#else
    Q_UNUSED(path);
    return {};
#endif
}

teams::places::Identity identityOf(const QString& path) {
#ifdef Q_OS_UNIX
    struct stat facts{};
    if (::lstat(QFile::encodeName(path).constData(), &facts) != 0 || !S_ISDIR(facts.st_mode))
        return {};
    return {.volume = volumeOf(path), .file = QString::number(facts.st_ino)};
#else
    Q_UNUSED(path);
    return {};
#endif
}

QString nearestExisting(const QString& path) {
    QString place = QDir::cleanPath(path);
    while (!QFileInfo::exists(place)) {
        const QString above = QFileInfo(place).path();
        if (above == place)
            return {};
        place = above;
    }
    return place;
}

QString repositoryAround(const QString& folder) {
    for (QString place = QFileInfo(folder).canonicalFilePath(); !place.isEmpty();) {
        const QFileInfo git(QDir(place).filePath(QStringLiteral(".git")));
        if (git.exists() || git.isSymLink())
            return place;
        const QString above = QFileInfo(place).path();
        if (above == place)
            break;
        place = above;
    }
    return {};
}

teams::places::Made make(const QString& repository, const QString& name, const QString& marker) {
#ifndef Q_OS_UNIX
    Q_UNUSED(repository);
    Q_UNUSED(name);
    Q_UNUSED(marker);
    return {};
#else
    const auto refuse = [](const QString& error) {
        teams::places::Made none;
        none.error = error;
        return none;
    };
    const QString root = QFileInfo(repository).canonicalFilePath();
    const QString parent = root.isEmpty() ? QString{} : QFileInfo(root).path();
    if (parent.isEmpty() || parent == root)
        return refuse(QStringLiteral("%1 has no folder beside it.").arg(repository));
    if (const QString around = repositoryAround(parent); !around.isEmpty())
        return refuse(QStringLiteral("%1 is inside the repository %2.").arg(parent, around));
    const QString all = QDir(parent).filePath(QStringLiteral(".faifocode-tasks"));
    const QFileInfo known(all);
    if (known.isSymLink() || (known.exists() && !known.isDir()))
        return refuse(QStringLiteral("%1 is not a folder.").arg(all));
    if (!known.exists() && !QDir().mkdir(all))
        return refuse(QStringLiteral("%1 could not be made.").arg(all));
    teams::places::Made made;
    made.marker = marker.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : marker;
    made.path = QDir(all).filePath(name);
    made.logs = made.path + QStringLiteral("-logs");
    for (const QString& folder : {made.path, made.logs})
        if (const QString error = makeFolder(folder, made.marker); !error.isEmpty())
            return refuse(error);
    made.pathIdentity = identityOf(made.path);
    made.logsIdentity = identityOf(made.logs);
    return made;
#endif
}

bool isMade(const QString& path, const teams::places::Identity& identity, const QString& marker) {
    return !marker.isEmpty() && identity.known() && identityOf(path) == identity &&
           markerIn(path) == marker;
}

QString markerIn(const QString& folder) {
    const QFileInfo info(QDir(folder).filePath(markerFile));
    QFile file(info.filePath());
    if (info.isSymLink() || !info.isFile() || info.size() > 4096 || !file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll())
        .object()
        .value(QStringLiteral("marker"))
        .toString();
}

} // namespace faifocode::daemon::task_places
