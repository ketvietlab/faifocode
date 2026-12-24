#include "SidebarRepository.h"

#include "core/PathLinks.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

#ifdef Q_OS_MACOS
#include <fcntl.h>
#include <sys/param.h>
#include <unistd.h>
#endif

#ifdef Q_OS_WIN
#include <qt_windows.h>

#include <string>
#endif

namespace faifocode {
namespace {

#ifdef Q_OS_WIN
// A path on a drive of this computer, not a network share or a mapped drive: reading it never
// waits for a server.
bool onLocalDrive(const QString& path) {
    if (path.size() < 3 || !path[0].isLetter() || path[1] != u':' || path[2] != u'/')
        return false;
    const wchar_t root[] = {wchar_t(path[0].unicode()), L':', L'\\', L'\0'};
    const UINT type = GetDriveTypeW(root);
    return type == DRIVE_FIXED || type == DRIVE_REMOVABLE || type == DRIVE_RAMDISK;
}

DWORD entryAttributes(const QString& path) {
    QString native = QDir::toNativeSeparators(path);
    if (native.size() >= MAX_PATH)
        native.prepend(QLatin1String("\\\\?\\"));
    return GetFileAttributesW(reinterpret_cast<const wchar_t*>(native.utf16()));
}

// The path Windows reports for an existing entry: no links, long names, the case on disk. Empty
// if it cannot be opened.
QString reportedPath(const QString& path) {
    const QString native = QDir::toNativeSeparators(path);
    const HANDLE handle = CreateFileW(reinterpret_cast<const wchar_t*>(native.utf16()), 0,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return {};
    std::wstring finalPath(32768, L'\0');
    const DWORD length = GetFinalPathNameByHandleW(handle, finalPath.data(),
                                                   DWORD(finalPath.size()), FILE_NAME_NORMALIZED);
    CloseHandle(handle);
    if (length == 0 || length >= finalPath.size())
        return {};
    QString actual = QString::fromWCharArray(finalPath.data(), qsizetype(length));
    if (actual.startsWith(QLatin1String("\\\\?\\UNC\\")))
        actual.replace(0, 8, QLatin1String("\\\\"));
    else if (actual.startsWith(QLatin1String("\\\\?\\")))
        actual.remove(0, 4);
    return QDir::fromNativeSeparators(actual);
}

// Takes the letter case from disk, name by name. A name that differs in more than case, such as
// a short 8.3 name, stays as written.
QString withDiskCase(const QString& path) {
    QStringList names = path.split(u'/');
    const QStringList actual = reportedPath(path).split(u'/');
    if (actual.size() != names.size())
        return path;
    for (qsizetype i = 0; i < names.size(); ++i) {
        if (names[i].compare(actual[i], Qt::CaseInsensitive) == 0)
            names[i] = actual[i];
    }
    return names.join(u'/');
}
#endif

QString canonicalRepositoryDirectory(const QString& path) {
#ifdef Q_OS_MACOS
    // realpath can retain the caller's spelling on a case-insensitive volume.
    const int descriptor =
        ::open(QFile::encodeName(path).constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (descriptor >= 0) {
        char actualPath[MAXPATHLEN];
        const int result = ::fcntl(descriptor, F_GETPATH, actualPath);
        ::close(descriptor);
        if (result == 0)
            return QFile::decodeName(actualPath);
    }
#elif defined(Q_OS_WIN)
    // NTFS also answers to any letter case and canonicalFilePath keeps the caller's. Only the
    // case is taken from disk: a mapped drive or a short name stays as the caller wrote it.
    const QString actual = reportedPath(path);
    if (actual.compare(path, Qt::CaseInsensitive) == 0)
        return actual;
#endif
    return path;
}

} // namespace

QString followJunctions(const QString& path) {
#ifdef Q_OS_WIN
    if (!onLocalDrive(path))
        return path;
    // One component at a time, so the system never follows a link that has not been read here:
    // it could lead to a server and wait for it.
    QString current = path;
    qsizetype end = 3;
    qsizetype targetEnd = 0; // Up to here `current` comes from a junction and must exist.
    qsizetype missing = 0;   // Characters at the end of `current` that name nothing.
    int followed = 0;
    while (end < current.size()) {
        qsizetype slash = current.indexOf(u'/', end);
        if (slash < 0)
            slash = current.size();
        const QString prefix = current.left(slash);
        const DWORD attributes = entryAttributes(prefix);
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            if (slash <= targetEnd)
                return path; // The junction leads nowhere.
            missing = current.size() - end;
            break;
        }
        if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) {
            const QFileInfo entry(prefix);
            if (entry.isJunction()) {
                const QString target = QDir::cleanPath(entry.junctionTarget());
                // The limit ends a junction that leads back to itself.
                if (++followed > 32 || !onLocalDrive(target))
                    return path;
                targetEnd = target.size() + qMax<qsizetype>(0, targetEnd - slash);
                current = target + current.mid(slash);
                end = 3;
                continue;
            }
            // A symbolic link or volume mount point is left as written. Other reparse points,
            // such as cloud placeholders, are the folders themselves.
            if (path_links::isLink(prefix))
                return path;
        }
        end = slash + 1;
    }
    if (followed == 0)
        return path;
    // The result must name the directory the caller's path does.
    const auto identity = [](const QString& existing) {
        const QString directory = existing.size() < 3 ? existing + u'/' : existing;
        return path_links::resolvedPath(directory);
    };
    const QString written = identity(path.left(path.size() - missing));
    if (written.isEmpty() ||
        written.compare(identity(current.left(current.size() - missing)), Qt::CaseInsensitive) != 0)
        return path;
    // What exists takes the case on disk, so it matches a key read from there.
    const qsizetype known = current.size() - (missing > 0 ? missing + 1 : 0);
    return known > 3 ? withDiskCase(current.left(known)) + current.mid(known) : current;
#else
    return path;
#endif
}

QStringList followJunctions(const QStringList& paths) {
    QStringList result;
    result.reserve(paths.size());
    for (const auto& path : paths)
        result.append(followJunctions(path));
    result.removeDuplicates();
    return result;
}

QString followGitDirectory(const QString& path) {
    const QFileInfo directory(path);
    if (directory.fileName() == QLatin1String(".git"))
        return QDir(followJunctions(directory.absolutePath())).filePath(QStringLiteral(".git"));
    return followJunctions(path);
}

std::optional<QString> discoverSidebarRepository(const QString& path) {
    const QFileInfo origin(path);
    if (!origin.isDir() || !origin.isReadable())
        return std::nullopt;
    const auto canonicalOrigin = origin.canonicalFilePath();
    if (canonicalOrigin.isEmpty())
        return std::nullopt;
    QDir directory(followJunctions(canonicalOrigin));
    // No Git process on the session-create path. A linked checkout's commondir is durable
    // evidence of its repository, while the absence of .git through the ancestors is no-repo.
    do {
        if (QFileInfo(directory.filePath(QStringLiteral("HEAD"))).isFile() &&
            QFileInfo(directory.filePath(QStringLiteral("objects"))).isDir())
            return canonicalRepositoryDirectory(directory.absolutePath());
        const QFileInfo dotGit(directory.filePath(QStringLiteral(".git")));
        if (dotGit.isDir())
            return canonicalRepositoryDirectory(directory.absolutePath());
        if (dotGit.exists() || dotGit.isSymLink()) {
            QFile pointer(dotGit.filePath());
            if (!dotGit.isFile() || pointer.size() > 4096 || !pointer.open(QIODevice::ReadOnly))
                return std::nullopt;
            const auto line = QString::fromUtf8(pointer.readLine()).trimmed();
            if (!line.startsWith(QLatin1String("gitdir:")))
                return std::nullopt;
            const QDir gitDirectory(directory.absoluteFilePath(line.mid(7).trimmed()));
            QFile common(gitDirectory.filePath(QStringLiteral("commondir")));
            if (common.exists()) {
                if (common.size() > 4096 || !common.open(QIODevice::ReadOnly))
                    return std::nullopt;
                const auto commonPath = QString::fromUtf8(common.readLine()).trimmed();
                if (commonPath.isEmpty())
                    return std::nullopt;
                const QFileInfo root(gitDirectory.absoluteFilePath(commonPath));
                if (!root.isDir())
                    return std::nullopt;
                const auto canonical = followGitDirectory(root.canonicalFilePath());
                if (canonical.isEmpty())
                    return std::nullopt;
                return canonicalRepositoryDirectory(QFileInfo(canonical).fileName() ==
                                                            QLatin1String(".git")
                                                        ? QFileInfo(canonical).absolutePath()
                                                        : canonical);
            }
            // A non-linked checkout may keep its Git directory elsewhere.
            if (QFileInfo(gitDirectory.filePath(QStringLiteral("HEAD"))).isFile())
                return canonicalRepositoryDirectory(directory.absolutePath());
            return std::nullopt;
        }
    } while (directory.cdUp());
    return QStringLiteral("");
}

QString sidebarRepositoryKey(const QString& path) {
    if (path.isEmpty())
        return {};
    if (const auto repository = discoverSidebarRepository(path);
        repository && !repository->isEmpty())
        return *repository;
    const QFileInfo file(path);
    const auto canonical = file.canonicalFilePath();
    return followJunctions(
        QDir::cleanPath(canonical.isEmpty() ? file.absoluteFilePath() : canonical));
}

QString teamSidebarRepository(const std::optional<QString>& placement, const QString& repository) {
    if (!placement)
        return repository;
    if (placement->isEmpty() || QFileInfo::exists(*placement) || !QFileInfo(repository).isDir())
        return *placement;
    return repository;
}

QString teamSidebarRepository(const QJsonObject& team) {
    const auto placement = team.value(QStringLiteral("sidebar_repository"));
    return teamSidebarRepository(placement.isString() ? std::optional(placement.toString())
                                                      : std::nullopt,
                                 team.value(QStringLiteral("repository")).toString());
}

} // namespace faifocode
