#include "SidebarRepository.h"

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
    const QString native = QDir::toNativeSeparators(path);
    const HANDLE handle = CreateFileW(reinterpret_cast<const wchar_t*>(native.utf16()), 0,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle != INVALID_HANDLE_VALUE) {
        std::wstring finalPath(32768, L'\0');
        const DWORD length = GetFinalPathNameByHandleW(
            handle, finalPath.data(), DWORD(finalPath.size()), FILE_NAME_NORMALIZED);
        CloseHandle(handle);
        if (length > 0 && length < finalPath.size()) {
            QString actual = QString::fromWCharArray(finalPath.data(), qsizetype(length));
            if (actual.startsWith(QLatin1String("\\\\?\\UNC\\")))
                actual.replace(0, 8, QLatin1String("\\\\"));
            else if (actual.startsWith(QLatin1String("\\\\?\\")))
                actual.remove(0, 4);
            actual = QDir::fromNativeSeparators(actual);
            if (actual.compare(path, Qt::CaseInsensitive) == 0)
                return actual;
        }
    }
#endif
    return path;
}

} // namespace

std::optional<QString> discoverSidebarRepository(const QString& path) {
    const QFileInfo origin(path);
    if (!origin.isDir() || !origin.isReadable())
        return std::nullopt;
    const auto canonicalOrigin = origin.canonicalFilePath();
    if (canonicalOrigin.isEmpty())
        return std::nullopt;
    QDir directory(canonicalOrigin);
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
                const auto canonical = root.canonicalFilePath();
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
    return QDir::cleanPath(canonical.isEmpty() ? file.absoluteFilePath() : canonical);
}

} // namespace faifocode
