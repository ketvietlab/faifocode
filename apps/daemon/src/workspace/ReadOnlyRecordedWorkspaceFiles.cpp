#include "workspace/ReadOnlyWorkspaceFileAccess.h"
#include "workspace/ReadOnlyWorkspaceFiles.h"
#include "workspace/WorkspaceExposure.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTemporaryDir>

#include <algorithm>
#include <iterator>

#if defined(Q_OS_WIN)
#include <QtCore/qt_windows.h>
#include <fcntl.h>
#include <io.h>
#endif

namespace faifocode::daemon {

using workspace_file_access::failure;
using workspace_file_access::isGitSegment;
using workspace_file_access::openBeneath;
using workspace_file_access::OpenResult;
using workspace_file_access::readTextFile;

QString ReadOnlyWorkspaceFiles::recordedFileSelector(const QString& path) {
    if (path.isEmpty() || path.size() > 4096 || !QDir::isAbsolutePath(path) ||
        path.startsWith("//") || path.contains(u'\\') || path.contains(u'\0') ||
        path.endsWith("/."))
        return {};
    // Only interior dot components are inert. Do not let cleanPath erase a parent
    // step (which may follow a symlink) or repair a malformed selector.
    auto components = path.split(u'/');
    components.removeAll(QStringLiteral("."));
    const auto normalized = components.join(u'/');
    if (normalized.startsWith("//") || QDir::cleanPath(normalized) != normalized ||
        workspace_exposure::isSecretPath(normalized))
        return {};
    const auto segments = normalized.split(u'/', Qt::SkipEmptyParts);
    if (std::any_of(segments.cbegin(), segments.cend(), isGitSegment))
        return {};
#if defined(Q_OS_WIN)
    // Accept only drive paths, with no device namespace, alternate stream, or Win32 alias.
    static const QRegularExpression drive(QStringLiteral("^[A-Za-z]:/[^:]+$"));
    if (!drive.match(normalized).hasMatch() ||
        std::any_of(segments.cbegin(), segments.cend(), [](const QString& segment) {
            return segment.endsWith(u'.') || segment.endsWith(u' ');
        }))
        return {};
#endif
#if defined(Q_OS_MACOS)
    // These root-owned aliases are part of macOS. Never resolve a user-controlled
    // alias into a new selector, including any symlink underneath these directories.
    if (normalized.startsWith("/tmp/") || normalized.startsWith("/var/"))
        return QStringLiteral("/private") + normalized;
#endif
    return normalized;
}

QString ReadOnlyWorkspaceFiles::canonicalRecordedFile(const QString& path) {
    const QString selector = recordedFileSelector(path);
    if (selector.isEmpty())
        return {};
#if defined(Q_OS_WIN)
    constexpr auto sensitivity = Qt::CaseInsensitive;
#else
    constexpr auto sensitivity = Qt::CaseSensitive;
#endif
    const QFileInfo info(path);
    const QString canonical = info.canonicalFilePath();
    return !canonical.isEmpty() && canonical.compare(selector, sensitivity) == 0 && info.isFile()
               ? canonical
               : QString{};
}

QJsonObject ReadOnlyWorkspaceFiles::readRecordedFile(const QString& path,
                                                     const QString& viewerDirectory) {
    if (path.isEmpty() || canonicalRecordedFile(path) != path)
        return failure(QStringLiteral("resource_context_unknown"));
    const QFileInfo info(path);
    // Retain the workspace ignore and secret rules for files in another checkout.
    for (QDir folder(info.absolutePath());;) {
        if (QFileInfo::exists(folder.filePath(".git"))) {
            const ReadOnlyWorkspaceFiles workspace({.rootPath = folder.absolutePath()});
            if (const auto denied = workspace.exposureError(folder.relativeFilePath(path));
                !denied.isEmpty())
                return failure(denied);
            break;
        }
        if (!folder.cdUp())
            break;
    }
    QFile source;
    qint64 size = 0;
#if defined(Q_OS_UNIX)
    // Start at the filesystem root so every component is opened without following links.
    if (openBeneath(QStringLiteral("/"), path.mid(1), &source, &size) != OpenResult::Opened)
        return failure(QStringLiteral("permission_denied"));
#elif defined(Q_OS_WIN)
    const QString native = QDir::toNativeSeparators(path);
    const HANDLE handle = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()), GENERIC_READ,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                      FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return failure(QStringLiteral("permission_denied"));
    wchar_t finalPath[4096];
    BY_HANDLE_FILE_INFORMATION facts{};
    const DWORD length = GetFinalPathNameByHandleW(handle, finalPath, std::size(finalPath),
                                                   FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    const QString expected = QStringLiteral("\\\\?\\") + native;
    if (length == 0 || length >= std::size(finalPath) ||
        QString::fromWCharArray(finalPath, length).compare(expected, Qt::CaseInsensitive) != 0 ||
        GetFileType(handle) != FILE_TYPE_DISK || !GetFileInformationByHandle(handle, &facts) ||
        (facts.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
        CloseHandle(handle);
        return failure(QStringLiteral("permission_denied"));
    }
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_RDONLY | _O_BINARY);
    if (fd < 0) {
        CloseHandle(handle);
        return failure(QStringLiteral("permission_denied"));
    }
    if (!source.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
        _close(fd);
        return failure(QStringLiteral("permission_denied"));
    }
    size = source.size();
#else
    return failure(QStringLiteral("unavailable"));
#endif
    if (!viewerDirectory.isEmpty()) {
        // The OS viewer receives a private copy made from the checked descriptor.
        // This leaves the original outside the viewer's save or replace operations.
        constexpr qint64 maxViewerBytes = 128 * 1024 * 1024;
        if (size > maxViewerBytes)
            return failure(QStringLiteral("oversized"));
        QTemporaryDir preview(QDir(viewerDirectory).filePath("viewer-XXXXXX"));
        if (!preview.isValid())
            return failure(QStringLiteral("unavailable"));
        QFile copy(preview.filePath(info.fileName()));
        if (!copy.open(QIODevice::WriteOnly | QIODevice::NewOnly))
            return failure(QStringLiteral("unavailable"));
        qint64 copied = 0;
        while (!source.atEnd()) {
            const auto bytes = source.read(1024 * 1024);
            if (bytes.isEmpty())
                return failure(QStringLiteral("unavailable"));
            copied += bytes.size();
            if (copied > maxViewerBytes)
                return failure(QStringLiteral("oversized"));
            if (copy.write(bytes) != bytes.size())
                return failure(QStringLiteral("unavailable"));
        }
        if (source.error() != QFileDevice::NoError || !copy.flush())
            return failure(QStringLiteral("unavailable"));
        copy.close();
        preview.setAutoRemove(false);
        return {{"ok", true}, {"path", info.fileName()}, {"viewer_copy", copy.fileName()}};
    }
    auto result = readTextFile(source, size, info.fileName());
    if (!result.contains("error_code"))
        result.insert("ok", true);
    return result;
}

} // namespace faifocode::daemon
