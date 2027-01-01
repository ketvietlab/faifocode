#include "workspace/PinnedWorktree.h"

#include "workspace/ReadOnlyWorkspaceFileAccess.h"

#include <QFile>
#include <QFileInfo>
#include <QStringList>

#include <utility>

#if defined(Q_OS_UNIX)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace faifocode::daemon {

PinnedWorktree::PinnedWorktree(QString root, const int directory)
    : root_(std::move(root)), directory_(directory) {}

PinnedWorktree::~PinnedWorktree() {
#if defined(Q_OS_UNIX)
    if (directory_ >= 0)
        ::close(directory_);
#endif
}

std::shared_ptr<const PinnedWorktree> PinnedWorktree::open(const QString& canonicalRoot) {
    int directory = -1;
#if defined(Q_OS_UNIX)
    directory = ::open(QFile::encodeName(canonicalRoot).constData(),
                       O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (directory < 0)
        return {};
#endif
    const std::shared_ptr<const PinnedWorktree> pinned(
        new PinnedWorktree(canonicalRoot, directory));
    // Checked after opening: a folder above the worktree may have become a link meanwhile.
    return pinned->inPlace() ? pinned : nullptr;
}

bool PinnedWorktree::inPlace() const {
    if (root_.isEmpty() || QFileInfo(root_).canonicalFilePath() != root_)
        return false;
#if defined(Q_OS_UNIX)
    struct stat held{};
    struct stat named{};
    return ::fstat(directory_, &held) == 0 &&
           ::lstat(QFile::encodeName(root_).constData(), &named) == 0 &&
           held.st_dev == named.st_dev && held.st_ino == named.st_ino;
#else
    return QFileInfo(root_).isDir();
#endif
}

bool PinnedWorktree::read(const QString& relativePath, const qint64 maximumBytes,
                          QByteArray* bytes) const {
    const QStringList segments = relativePath.split(u'/', Qt::SkipEmptyParts);
    if (segments.contains(QStringLiteral("..")))
        return false;
    QFile file;
    qint64 size = 0;
#if defined(Q_OS_UNIX)
    const int directory = ::fcntl(directory_, F_DUPFD_CLOEXEC, 0);
    if (directory < 0)
        return false;
    const auto opened =
        workspace_file_access::openBeneathDirectory(directory, segments, &file, &size);
#else
    const auto opened = workspace_file_access::openBeneath(root_, relativePath, &file, &size);
#endif
    if (opened != workspace_file_access::OpenResult::Opened || size > maximumBytes)
        return false;
    *bytes = file.read(maximumBytes + 1);
    return bytes->size() <= maximumBytes && file.error() == QFileDevice::NoError;
}

bool PinnedWorktree::readSingleLink(const QString& relativePath, const qint64 maximumBytes,
                                    QByteArray* bytes, QByteArray* stamp, bool* oversized,
                                    bool* missing) const {
    if (oversized)
        *oversized = false;
    if (missing)
        *missing = false;
#if defined(Q_OS_UNIX)
    if (!inPlace() || workspace_file_access::relativeClean(relativePath) != relativePath)
        return false;
    const int directory = ::fcntl(directory_, F_DUPFD_CLOEXEC, 0);
    if (directory < 0)
        return false;
    QFile file;
    qint64 size = 0;
    const auto result = workspace_file_access::openBeneathDirectory(
        directory, relativePath.split(u'/'), &file, &size, stamp, true);
    if (result != workspace_file_access::OpenResult::Opened) {
        if (missing && result == workspace_file_access::OpenResult::Missing)
            *missing = inPlace();
        return false;
    }
#if defined(Q_OS_MACOS)
    if (workspace_file_access::openedPath(file) != root_ + u'/' + relativePath)
        return false;
#endif
    if (size > maximumBytes) {
        if (oversized)
            *oversized = true;
        return false;
    }
    *bytes = file.read(maximumBytes + 1);
    struct stat status{};
    return bytes->size() == size && file.error() == QFileDevice::NoError &&
           ::fstat(file.handle(), &status) == 0 && status.st_nlink == 1 &&
           (status.st_mode & 0444) && inPlace();
#else
    Q_UNUSED(relativePath);
    Q_UNUSED(maximumBytes);
    Q_UNUSED(bytes);
    Q_UNUSED(stamp);
    return false;
#endif
}

} // namespace faifocode::daemon
