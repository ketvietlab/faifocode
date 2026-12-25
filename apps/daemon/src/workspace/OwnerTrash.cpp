#include "workspace/OwnerTrash.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QUrl>

#if defined(Q_OS_LINUX)
#include <QUuid>

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <filesystem>
#include <optional>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
#endif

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

// The name reserved in a Trash for one item; its information file is already written.
struct TrashSlot {
    QString target;
    QString info;
};

std::optional<TrashSlot> reserveSlot(const QString& path, const QString& dataHome) {
    const QString trash = dataHome + QStringLiteral("/Trash");
    // A folder is never copied into itself.
    if ((trash + '/').startsWith(path + '/') || !QDir().mkpath(dataHome) || !ownFolder(trash) ||
        !ownFolder(trash + "/files") || !ownFolder(trash + "/info"))
        return std::nullopt;

    // The information file reserves the name, as the specification asks.
    const QString original = QFileInfo(path).fileName();
    QString name = original;
    QFile info;
    for (int attempt = 2; attempt < 1000; ++attempt) {
        const QFileInfo taken(trash + "/files/" + name);
        info.setFileName(trash + "/info/" + name + ".trashinfo");
        if (!taken.exists() && !taken.isSymLink() &&
            info.open(QIODevice::WriteOnly | QIODevice::NewOnly))
            break;
        name = QStringLiteral("%1.%2").arg(original).arg(attempt);
    }
    if (!info.isOpen())
        return std::nullopt;
    const QByteArray record =
        "[Trash Info]\nPath=" + QUrl::toPercentEncoding(path, "/") + "\nDeletionDate=" +
        QDateTime::currentDateTime().toString("yyyy-MM-ddTHH:mm:ss").toLatin1() + '\n';
    const bool recorded = info.write(record) == record.size() && info.flush();
    info.close();
    if (!recorded) {
        info.remove();
        return std::nullopt;
    }
    return TrashSlot{trash + "/files/" + name, info.fileName()};
}

bool copyEntry(const QString& from, const QString& to) {
    const QFileInfo source(from);
    return source.isSymLink() ? QFile::link(source.readSymLink(), to) : QFile::copy(from, to);
}

// Renames without replacing anything that has the new name.
bool renameFree(const QString& from, const QString& to) {
    const QByteArray source = QFile::encodeName(from);
    const QByteArray target = QFile::encodeName(to);
    if (::renameat2(AT_FDCWD, source.constData(), AT_FDCWD, target.constData(), RENAME_NOREPLACE) ==
        0)
        return true;
    // Some network filesystems do not know the flag.
    struct stat state{};
    return (errno == EINVAL || errno == ENOSYS) && ::lstat(target.constData(), &state) != 0 &&
           errno == ENOENT && ::rename(source.constData(), target.constData()) == 0;
}

// The item being moved, or one below it, parents before children. The path is relative to the
// item, so that a tree can be compared after the item was renamed.
struct TreeEntry {
    std::filesystem::path path;
    mode_t mode{};
    ino_t inode{};
    nlink_t links{};
    off_t size{};
    timespec modified{};
    timespec changed{};

    bool operator==(const TreeEntry& other) const {
        return path == other.path && mode == other.mode && inode == other.inode &&
               size == other.size && modified.tv_sec == other.modified.tv_sec &&
               modified.tv_nsec == other.modified.tv_nsec &&
               changed.tv_sec == other.changed.tv_sec && changed.tv_nsec == other.changed.tv_nsec;
    }
};

TreeEntry entryOf(const std::filesystem::path& path, const struct stat& state) {
    return {path,          state.st_mode, state.st_ino, state.st_nlink,
            state.st_size, state.st_mtim, state.st_ctim};
}

// Whether an entry at `path` is still what was copied, while its tree is being removed.
bool stillCopied(const TreeEntry& copied, const std::filesystem::path& path) {
    struct stat state{};
    if (::lstat(path.c_str(), &state) != 0)
        return false;
    auto now = entryOf(copied.path, state);
    // Removing its children changed a folder. It is removed only when empty, so what matters is
    // that it is the same folder.
    if (S_ISDIR(copied.mode))
        return now.mode == copied.mode && now.inode == copied.inode;
    // Renaming the item itself, or removing another name of the same file, changes this time.
    if (copied.links > 1 || copied.path == ".")
        now.changed = copied.changed;
    return now == copied;
}

struct Tree {
    std::vector<TreeEntry> entries;
    QString problem;
};

// Lists everything that would be copied and removed. A folder that cannot be read, or emptied,
// is a problem here rather than halfway through the removal.
Tree readTree(const QString& root, const TrashLimits& limits) {
    namespace fs = std::filesystem;
    const QString refused =
        QStringLiteral("The item holds something that cannot be moved to the Trash.");
    Tree tree;
    qint64 bytes = 0;
    dev_t device{};
    const fs::path top(QFile::encodeName(root).toStdString());
    const auto add = [&](const fs::path& path) {
        struct stat state{};
        if (::lstat(path.c_str(), &state) != 0)
            return false;
        if (tree.entries.empty())
            device = state.st_dev;
        const bool folder = S_ISDIR(state.st_mode);
        if (state.st_dev != device ||
            !(folder || S_ISREG(state.st_mode) || S_ISLNK(state.st_mode)) ||
            (S_ISREG(state.st_mode) && ::access(path.c_str(), R_OK) != 0) ||
            (folder && ::access(path.c_str(), R_OK | W_OK | X_OK) != 0))
            return false;
        bytes += folder ? 0 : static_cast<qint64>(state.st_size);
        tree.entries.push_back(entryOf(path.lexically_relative(top), state));
        return true;
    };
    if (::access(top.parent_path().c_str(), W_OK | X_OK) != 0 || !add(top)) {
        tree.problem = refused;
        return tree;
    }
    std::error_code error;
    if (S_ISDIR(tree.entries.front().mode)) {
        for (fs::recursive_directory_iterator item(top, error), end; !error && item != end;
             item.increment(error)) {
            if (!add(item->path())) {
                tree.problem = refused;
                return tree;
            }
            if (static_cast<qint64>(tree.entries.size()) > limits.entries || bytes > limits.bytes)
                break;
        }
    }
    if (error)
        tree.problem = refused;
    else if (static_cast<qint64>(tree.entries.size()) > limits.entries || bytes > limits.bytes)
        tree.problem = QStringLiteral("The item is too large to move to the Trash, which is on "
                                      "another disk of this machine.");
    return tree;
}

} // namespace

bool copyFileToTrash(const QString& path, const QString& dataHome,
                     const std::function<bool()>& mayRemove) {
    const QFileInfo source(path);
    if (!source.isSymLink() && !source.isFile())
        return false;
    const auto slot = reserveSlot(path, dataHome);
    if (!slot)
        return false;
    const bool copied = copyEntry(path, slot->target);
    if (copied && mayRemove() && QFile::remove(path))
        return true;
    if (copied)
        QFile::remove(slot->target);
    QFile::remove(slot->info);
    return false;
}

QString copyItemToTrash(const QString& path, const QString& dataHome, const TrashLimits& limits,
                        const std::function<void()>& beforeRemoval,
                        const std::function<void(const QString&)>& beforeEntry) {
    const Tree tree = readTree(path, limits);
    if (!tree.problem.isEmpty())
        return tree.problem;
    const auto slot = reserveSlot(path, dataHome);
    if (!slot)
        return QStringLiteral("The item could not be moved to the Trash.");

    const auto below = [](const QString& root, const TreeEntry& entry) {
        return entry.path == "." ? root : root + '/' + QFile::decodeName(entry.path.c_str());
    };
    const auto dropCopy = [&] {
        if (QFileInfo(slot->target).isDir() && !QFileInfo(slot->target).isSymLink())
            QDir(slot->target).removeRecursively();
        else
            QFile::remove(slot->target);
        QFile::remove(slot->info);
    };
    bool copied = true;
    for (const auto& entry : tree.entries) {
        copied = S_ISDIR(entry.mode) ? QDir().mkdir(below(slot->target, entry), ownerOnly)
                                     : copyEntry(below(path, entry), below(slot->target, entry));
        if (!copied)
            break;
    }
    if (copied && beforeRemoval)
        beforeRemoval();
    const QString changed =
        QStringLiteral("The item changed while it was moved to the Trash. Try again.");
    const bool same = copied && readTree(path, limits).entries == tree.entries;
    // Out of the way first, so that nothing written to the old path lands in what is removed.
    const QString aside = QFileInfo(path).path() + "/.faifocode-trash-" +
                          QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (!same || !renameFree(path, aside)) {
        dropCopy();
        return copied && !same ? changed
                               : QStringLiteral("The item could not be moved to the Trash.");
    }

    for (const auto& entry : tree.entries)
        if (S_ISDIR(entry.mode))
            ::chmod(QFile::encodeName(below(slot->target, entry)).constData(), entry.mode & 0777);
    // Children first, and only what was copied: a file added meanwhile keeps its folder. A program
    // that had a file open still writes to it, so each one is compared right before it goes.
    size_t removed = 0;
    bool kept = true;
    for (auto entry = tree.entries.rbegin(); entry != tree.entries.rend(); ++entry) {
        const QString item = below(aside, *entry);
        if (beforeEntry)
            beforeEntry(item);
        const std::filesystem::path itemPath(QFile::encodeName(item).toStdString());
        kept = stillCopied(*entry, itemPath);
        std::error_code error;
        if (!kept || !std::filesystem::remove(itemPath, error))
            break;
        ++removed;
    }
    if (removed == tree.entries.size())
        return {};

    // What is left goes back to its name, unless something new has taken it.
    const QString place =
        renameFree(aside, path)
            ? QString()
            : QStringLiteral(" It is now named \"%1\".").arg(QFileInfo(aside).fileName());
    if (removed == 0) {
        dropCopy();
        return (kept ? QStringLiteral("The item could not be moved to the Trash.") : changed) +
               place;
    }
    // Once something is gone from the original, the complete copy is the only one left of it.
    return (kept ? QStringLiteral("Part of the folder could not be removed and was kept. The Trash "
                                  "has a complete copy of it.")
                 : QStringLiteral("The folder changed while it was moved to the Trash, so the rest "
                                  "of it was kept. The Trash has a complete copy from before the "
                                  "change.")) +
           place;
}
#endif

bool moveFileToTrash(const QString& path, const std::function<bool()>& mayRemove) {
    if (QFile::moveToTrash(path))
        return true;
#if defined(Q_OS_LINUX)
    return copyFileToTrash(
        path, QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation), mayRemove);
#else
    return false;
#endif
}

QString moveItemToTrash(const QString& path) {
    if (QFile::moveToTrash(path))
        return {};
#if defined(Q_OS_LINUX)
    return copyItemToTrash(
        path, QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation), {});
#else
    return QStringLiteral("The item could not be moved to the Trash.");
#endif
}

} // namespace faifocode::daemon
