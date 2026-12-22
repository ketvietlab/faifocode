#include "core/PathLinks.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>

#ifdef Q_OS_WIN
#include <algorithm>
#include <array>
#include <filesystem>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

#include <fcntl.h>
#include <io.h>
#include <windows.h>
#include <winioctl.h>
#endif

namespace faifocode::path_links {
namespace {

#ifdef Q_OS_WIN

constexpr DWORD shareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

// Win32 reads a name the way Qt opens it: the extended prefix only past MAX_PATH. Without it
// there a deep junction would look like a missing entry and be walked through.
std::wstring nativeEntry(const QString& path) {
    QString native = QDir::toNativeSeparators(QDir::cleanPath(QFileInfo(path).absoluteFilePath()));
    if (native.size() >= MAX_PATH - 12 && !native.startsWith(QLatin1String("\\\\?\\"))) {
        native = native.startsWith(QLatin1String("\\\\"))
                     ? QStringLiteral("\\\\?\\UNC\\") + native.mid(2)
                     : QStringLiteral("\\\\?\\") + native;
    }
    return native.toStdWString();
}

class Handle final {
  public:
    Handle(const std::wstring& path, DWORD access, DWORD disposition, DWORD flags)
        : handle_(
              CreateFileW(path.c_str(), access, shareAll, nullptr, disposition, flags, nullptr)) {}
    ~Handle() {
        if (valid())
            CloseHandle(handle_);
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    [[nodiscard]] bool valid() const { return handle_ != INVALID_HANDLE_VALUE; }
    [[nodiscard]] HANDLE get() const { return handle_; }

  private:
    HANDLE handle_;
};

// The path of what `handle` has open. Empty when the system cannot name it. With `storedOnly` the
// names are the ones on disk, never the spellings that were used to open it.
QString handlePath(const HANDLE handle, const bool storedOnly = false) {
    std::array<wchar_t, 32'768> buffer{};
    const auto capacity = static_cast<DWORD>(buffer.size());
    // Some volumes and servers cannot name a file every way; take the first that works.
    for (const DWORD form :
         {FILE_NAME_NORMALIZED | VOLUME_NAME_DOS, FILE_NAME_OPENED | VOLUME_NAME_DOS,
          FILE_NAME_NORMALIZED | VOLUME_NAME_GUID}) {
        if (storedOnly && (form & FILE_NAME_OPENED) != 0)
            continue;
        const DWORD length = GetFinalPathNameByHandleW(handle, buffer.data(), capacity, form);
        if (length == 0 || length >= capacity)
            continue;
        QString name = QString::fromWCharArray(buffer.data(), static_cast<int>(length));
        if (name.startsWith(QLatin1String("\\\\?\\UNC\\")))
            name = QStringLiteral("\\\\") + name.mid(8);
        else if (name.startsWith(QLatin1String("\\\\?\\")) && name.size() > 5 && name[5] == u':')
            name = name.mid(4);
        return QDir::cleanPath(QDir::fromNativeSeparators(name));
    }
    return {};
}

// The entry itself, a link included, rather than what it leads to.
constexpr DWORD entryItself = FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT;

// Zero when `entry` is not a reparse point. A reparse point whose tag cannot be read counts as
// a junction: refusing or unlinking it is safe, walking through it is not.
DWORD reparseTag(const std::wstring& entry) {
    const DWORD attributes = GetFileAttributesW(entry.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_REPARSE_POINT))
        return 0;
    const Handle handle(entry, FILE_READ_ATTRIBUTES, OPEN_EXISTING, entryItself);
    FILE_ATTRIBUTE_TAG_INFO information{};
    if (!handle.valid() || !GetFileInformationByHandleEx(handle.get(), FileAttributeTagInfo,
                                                         &information, sizeof information))
        return IO_REPARSE_TAG_MOUNT_POINT;
    return information.ReparseTag;
}

// Copies the reparse data as it is, which keeps a junction's target and needs no privilege.
bool copyReparsePoint(const std::wstring& source, const std::wstring& destination) {
    std::vector<char> data(MAXIMUM_REPARSE_DATA_BUFFER_SIZE);
    DWORD size = 0;
    {
        const Handle from(source, FILE_READ_ATTRIBUTES, OPEN_EXISTING, entryItself);
        if (!from.valid() ||
            !DeviceIoControl(from.get(), FSCTL_GET_REPARSE_POINT, nullptr, 0, data.data(),
                             static_cast<DWORD>(data.size()), &size, nullptr))
            return false;
    }
    const bool folder = GetFileAttributesW(source.c_str()) & FILE_ATTRIBUTE_DIRECTORY;
    if (folder && !CreateDirectoryW(destination.c_str(), nullptr))
        return false;
    bool made = false;
    {
        const Handle to(destination, GENERIC_WRITE, folder ? OPEN_EXISTING : CREATE_NEW,
                        entryItself);
        DWORD written = 0;
        made = to.valid() && DeviceIoControl(to.get(), FSCTL_SET_REPARSE_POINT, data.data(), size,
                                             nullptr, 0, &written, nullptr);
        if (!to.valid() && !folder)
            return false; // Nothing was created; do not remove what has this name.
    }
    if (!made) {
        if (folder)
            RemoveDirectoryW(destination.c_str());
        else
            DeleteFileW(destination.c_str());
    }
    return made;
}

#endif

// Removes the link, never its target.
bool removeLink(const QString& path) {
#ifdef Q_OS_WIN
    const std::wstring entry = nativeEntry(path);
    const DWORD attributes = GetFileAttributesW(entry.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES)
        return false;
    if (attributes & FILE_ATTRIBUTE_READONLY)
        SetFileAttributesW(entry.c_str(), attributes & ~DWORD(FILE_ATTRIBUTE_READONLY));
    return (attributes & FILE_ATTRIBUTE_DIRECTORY) ? RemoveDirectoryW(entry.c_str())
                                                   : DeleteFileW(entry.c_str());
#else
    return QFile::remove(path);
#endif
}

bool removeFile(const QString& path) {
    if (QFile::remove(path))
        return true;
    // Windows keeps a read-only file, such as a Git object, until it is writable.
    const auto permissions = QFile::permissions(path);
    return !(permissions & QFile::WriteUser) &&
           QFile::setPermissions(path, permissions | QFile::WriteUser) && QFile::remove(path);
}

} // namespace

bool isLink(const QString& path) {
#ifdef Q_OS_WIN
    return !path.isEmpty() && IsReparseTagNameSurrogate(reparseTag(nativeEntry(path)));
#else
    return QFileInfo(path).isSymLink();
#endif
}

QString resolvedPath(const QString& path) {
#ifdef Q_OS_WIN
    if (path.isEmpty())
        return {};
    const Handle handle(nativeEntry(path), 0, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS);
    if (!handle.valid())
        return {};
    return handlePath(handle.get());
#else
    return QFileInfo(path).canonicalFilePath();
#endif
}

bool resolvesInside(const QString& path, const QString& folder) {
    const QString target = resolvedPath(path);
    const QString root = resolvedPath(folder);
    return !target.isEmpty() && !root.isEmpty() &&
           (target == root ||
            target.startsWith(root.endsWith(u'/') ? root : root + QLatin1Char('/')));
}

bool openForReading(QFile& file, const QString& path) {
#ifdef Q_OS_WIN
    // QFile keeps no descriptor for a file it opens by name, so there is nothing to ask later.
    const HANDLE handle =
        CreateFileW(nativeEntry(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return false;
    const int descriptor =
        _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_RDONLY | _O_BINARY);
    if (descriptor < 0) {
        CloseHandle(handle);
        return false;
    }
    if (!file.open(descriptor, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
        _close(descriptor);
        return false;
    }
    return true;
#else
    file.setFileName(path);
    return file.open(QIODevice::ReadOnly);
#endif
}

QString openedPath(const QFile& file) {
#ifdef Q_OS_WIN
    const intptr_t handle = file.handle() < 0 ? -1 : _get_osfhandle(file.handle());
    return handle == -1 ? QString{} : handlePath(reinterpret_cast<HANDLE>(handle), true);
#else
    Q_UNUSED(file);
    return {};
#endif
}

QString entryPath(const QString& path) {
#ifdef Q_OS_WIN
    const Handle handle(nativeEntry(path), 0, OPEN_EXISTING, entryItself);
    return handle.valid() ? handlePath(handle.get(), true) : QString{};
#else
    Q_UNUSED(path);
    return {};
#endif
}

bool removeRecursively(const QString& path) {
    // An empty path would name the working directory.
    if (path.isEmpty())
        return false;
    const QString target = QDir::cleanPath(path);
    if (isLink(target))
        return removeLink(target);
    const QFileInfo entry(target);
    if (!entry.exists())
        return true;
    if (!entry.isDir())
        return removeFile(target);
    bool removed = true;
    {
        QDirIterator entries(target,
                             QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
        while (entries.hasNext())
            removed = removeRecursively(entries.next()) && removed;
    }
    return removed && QDir().rmdir(target);
}

bool copyLink(const QString& source, const QString& destination) {
#ifdef Q_OS_WIN
    const std::wstring from = nativeEntry(source);
    const std::wstring to = nativeEntry(destination);
    if (reparseTag(from) != IO_REPARSE_TAG_SYMLINK)
        return copyReparsePoint(from, to);
    // Writing a symbolic link's reparse data needs a privilege; creating the link may not.
    std::error_code error;
    std::filesystem::copy_symlink(from, to, error);
    return !error;
#else
    return QFile::link(QFileInfo(source).symLinkTarget(), destination);
#endif
}

} // namespace faifocode::path_links
