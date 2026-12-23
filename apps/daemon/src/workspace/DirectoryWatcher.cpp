#include "workspace/DirectoryWatcher.h"

#include "core/PathLinks.h"

#include <QFile>
#include <QHash>
#include <QSet>

#if defined(Q_OS_LINUX)
#include <QSocketNotifier>

#include <array>
#include <cerrno>
#include <cstddef>
#include <utility>

#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#include <QFileInfo>
#include <QFileSystemWatcher>
#endif

#if defined(Q_OS_MACOS)
#include <QDateTime>
#include <QDirIterator>
#include <QElapsedTimer>

#include <sys/stat.h>
#endif

namespace faifocode::daemon {
namespace {

int budget = DirectoryWatcher::maximumDirectories;
int watched = 0;

#if defined(Q_OS_LINUX)

constexpr std::uint32_t watchedEvents = IN_MODIFY | IN_ATTRIB | IN_CREATE | IN_DELETE |
                                        IN_MOVED_FROM | IN_MOVED_TO | IN_DELETE_SELF |
                                        IN_MOVE_SELF | IN_ONLYDIR | IN_EXCL_UNLINK;

bool sameFolder(const QString& first, const QString& second) {
    struct stat a{};
    struct stat b{};
    return ::stat(QFile::encodeName(first).constData(), &a) == 0 &&
           ::stat(QFile::encodeName(second).constData(), &b) == 0 && a.st_dev == b.st_dev &&
           a.st_ino == b.st_ino;
}

class InotifyWatcher final : public DirectoryWatcher {
  public:
    InotifyWatcher() : descriptor_(inotify_init1(IN_NONBLOCK | IN_CLOEXEC)) {
        if (descriptor_ < 0)
            return;
        auto* notifier = new QSocketNotifier(descriptor_, QSocketNotifier::Read, this);
        connect(notifier, &QSocketNotifier::activated, this, [this] { readEvents(); });
    }

    ~InotifyWatcher() override {
        returnBudget(static_cast<int>(byPath_.size()));
        if (descriptor_ >= 0)
            ::close(descriptor_);
    }

    Added add(const QString& directory) override {
        if (byPath_.contains(directory))
            return Added::Yes;
        if (descriptor_ < 0 || !takeBudget())
            return Added::Limit;
        const int watch =
            inotify_add_watch(descriptor_, QFile::encodeName(directory).constData(), watchedEvents);
        if (watch < 0) {
            const int reason = errno;
            returnBudget(1);
            return reason == ENOSPC || reason == ENOMEM ? Added::Limit : Added::Missing;
        }
        // One inode has one watch. Paths that still lead to it share the watch; one it had before
        // it moved would keep getting its events.
        auto& paths = byWatch_[watch];
        const auto known = paths;
        for (const auto& path : known)
            if (!sameFolder(path, directory)) {
                paths.remove(path);
                byPath_.remove(path);
                linked_.remove(path);
                returnBudget(1);
            }
        paths.insert(directory);
        byPath_.insert(directory, watch);
        if (path_links::resolvedPath(directory) != directory)
            linked_.insert(directory);
        return Added::Yes;
    }

    void remove(const QString& directory) override {
        const auto found = byPath_.constFind(directory);
        if (found == byPath_.cend())
            return;
        const int watch = *found;
        byPath_.erase(found);
        linked_.remove(directory);
        returnBudget(1);
        const auto paths = byWatch_.find(watch);
        paths->remove(directory);
        if (!paths->isEmpty())
            return; // Another path leads to the same folder.
        byWatch_.erase(paths);
        inotify_rm_watch(descriptor_, watch);
    }

    bool contains(const QString& directory) const override { return byPath_.contains(directory); }
    QStringList directories() const override { return byPath_.keys(); }
    void setFiles(const QStringList&) override {}

  private:
    // A folder that was renamed took its subfolders along; their old paths mean nothing now.
    // Says whether any of them was watched.
    bool removeTree(const QString& directory) { return removeTree(directory, byPath_.keys()); }
    bool removeTree(const QString& directory, const QStringList& paths) {
        const QString below = directory + '/';
        bool removed = false;
        for (const auto& path : paths)
            if (path == directory || path.startsWith(below)) {
                remove(path);
                removed = true;
            }
        return removed;
    }

    // The dropped events may say that a folder was replaced: its path would then stay tied to the
    // inode that is gone. Adding a watch again answers with the same number for the same inode.
    void renewWatches() {
        const auto previous = std::exchange(byWatch_, {});
        returnBudget(static_cast<int>(byPath_.size()));
        auto paths = std::exchange(byPath_, {}).keys();
        linked_.clear();
        if (renewHooks_.order)
            renewHooks_.order(paths);
        // A folder before those below it. The dropped events may have put a new folder at a path,
        // and nothing reports what is replaced in that one until it is watched.
        paths.sort();
        // A path left out here is no longer contained, so the owner adds it again or learns why
        // it cannot.
        // That goes for a path that leads through a link now: following it is not decided here.
        for (const auto& path : std::as_const(paths)) {
            if (renewHooks_.beforeAdd)
                renewHooks_.beforeAdd();
            if (path_links::resolvedPath(path) == path)
                (void)add(path);
        }
        for (auto it = previous.cbegin(); it != previous.cend(); ++it)
            if (!byWatch_.contains(it.key()))
                inotify_rm_watch(descriptor_, it.key());
    }

    void readEvents() {
        alignas(inotify_event) std::array<char, 64 * 1024> buffer;
        // Bounded, so a storm of events cannot keep the daemon from its other work; the
        // notifier fires again while events remain.
        for (int batch = 0; batch < 16; ++batch) {
            const ssize_t size = ::read(descriptor_, buffer.data(), buffer.size());
            if (size <= 0)
                return;
            for (ssize_t offset = 0; offset < size;) {
                const auto* event = reinterpret_cast<const inotify_event*>(buffer.data() + offset);
                offset += static_cast<ssize_t>(sizeof(inotify_event) + event->len);
                dispatch(*event);
            }
        }
    }

    void dispatch(const inotify_event& event) {
        if ((event.mask & IN_Q_OVERFLOW) != 0) {
            renewWatches();
            emit overflowed();
            return;
        }
        // A copy: what follows may let go of any of them.
        const auto directories = byWatch_.value(event.wd);
        if (directories.isEmpty())
            return; // Removed while its events were still queued.
        if ((event.mask & (IN_IGNORED | IN_DELETE_SELF | IN_MOVE_SELF | IN_UNMOUNT)) != 0) {
            // After a rename the kernel keeps watching the inode under its new name.
            for (const auto& directory : directories) {
                if ((event.mask & IN_MOVE_SELF) != 0)
                    removeTree(directory);
                else
                    remove(directory);
            }
            for (const auto& directory : directories)
                emit lost(directory);
            return;
        }
        if (event.len == 0)
            return; // The directory's own attributes.
        const QString name = QFile::decodeName(event.name);
        const bool isDirectory = (event.mask & IN_ISDIR) != 0;
        const bool listing =
            (event.mask & (IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO)) != 0;
        for (const auto& directory : directories) {
            const QString path = directory + '/' + name;
            // The folder's own IN_MOVE_SELF comes later and finds its watch gone, so say it here.
            // A link that was replaced has no event of its own: the folder it led to is unchanged.
            // Files come and go in thousands, so only the paths through links are looked at then.
            const bool replaced = isDirectory
                                      ? (event.mask & IN_MOVED_FROM) != 0 && removeTree(path)
                                      : listing && removeTree(path, linked_.values());
            if (replaced)
                emit lost(path);
            emit changed(directory, name, listing, isDirectory);
        }
    }

    int descriptor_{-1};
    QHash<QString, int> byPath_;
    // Every watched path that leads to the folder.
    QHash<int, QSet<QString>> byWatch_;
    // The watched paths that pass through a link.
    QSet<QString> linked_;
};

#else

#if defined(Q_OS_MACOS)
// macOS also delivers changes made shortly before a folder was watched. They come within moments,
// later on a busy machine.
constexpr qint64 earlierChangesMs = 10'000;
// Looking at more entries than this costs more than the refresh it may save.
constexpr int maximumComparedEntries = 4'096;

// Says whether the folder and all its entries last changed before `sinceMs`.
bool unchangedSince(const QString& directory, const qint64 sinceMs) {
    const auto before = [sinceMs](const QString& path) {
        struct stat status{};
        if (::lstat(QFile::encodeName(path).constData(), &status) != 0)
            return false;
        const auto& changed = status.st_ctimespec;
        // A file system that keeps whole seconds, or every other one, rounds down.
        const qint64 rounded = changed.tv_nsec == 0 ? 2'000 : 0;
        return qint64{changed.tv_sec} * 1'000 + changed.tv_nsec / 1'000'000 + rounded < sinceMs;
    };
    if (!before(directory))
        return false;
    QDirIterator entries(directory,
                         QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    for (int count = 0; entries.hasNext(); ++count)
        if (count == maximumComparedEntries || !before(entries.next()))
            return false;
    return true;
}
#endif

class QtDirectoryWatcher final : public DirectoryWatcher {
  public:
    QtDirectoryWatcher() {
        connect(&watcher_, &QFileSystemWatcher::directoryChanged, this,
                [this](const QString& directory) {
                    if (!directories_.contains(directory))
                        return;
                    watchFiles(); // A replaced file drops out of the watch list.
                    dropReplaced(directory);
                    if (QFileInfo(directory).isDir() &&
                        path_links::resolvedPath(directory) == directory) {
                        if (!isEarlierChange(directory))
                            emit changed(directory, {}, true, false);
                        return;
                    }
                    removeTree(directory);
                    emit lost(directory);
                });
        connect(&watcher_, &QFileSystemWatcher::fileChanged, this, [this](const QString& file) {
            watchFiles();
            const QFileInfo info(file);
            emit changed(info.path(), info.fileName(), false, false);
        });
    }
    ~QtDirectoryWatcher() override { returnBudget(static_cast<int>(directories_.size())); }

    Added add(const QString& directory) override {
        if (directories_.contains(directory))
            return Added::Yes;
        if (!QFileInfo(directory).isDir())
            return Added::Missing;
        if (!takeBudget())
            return Added::Limit;
        // Qt resolves a path to remove it, so one removed while a link stood there is still listed.
        if (watcher_.directories().contains(directory))
            watcher_.removePath(directory);
        removeFilesBelow(directory);
#if defined(Q_OS_MACOS)
        Start start{QDateTime::currentMSecsSinceEpoch(), {}};
        start.elapsed.start();
        started_.insert(directory, start);
#endif
        if (!watcher_.addPath(directory)) {
#if defined(Q_OS_MACOS)
            started_.remove(directory);
#endif
            returnBudget(1);
            return Added::Limit;
        }
        directories_.insert(directory);
        watchFiles();
        return Added::Yes;
    }
    void remove(const QString& directory) override {
        if (!directories_.remove(directory))
            return;
#if defined(Q_OS_MACOS)
        started_.remove(directory);
#endif
        watcher_.removePath(directory);
        returnBudget(1);
    }
    bool contains(const QString& directory) const override {
        return directories_.contains(directory);
    }
    QStringList directories() const override { return directories_.values(); }
    void setFiles(const QStringList& files) override {
        const auto current = watcher_.files();
        for (const auto& file : current)
            if (!files.contains(file))
                watcher_.removePath(file);
        files_ = files;
        watchFiles();
    }

  private:
#if defined(Q_OS_MACOS)
    struct Start {
        qint64 at{0};
        QElapsedTimer elapsed;
    };

    // Whoever watches a folder reads it afterwards, so a change from before is no news. Once
    // something did change since, every event counts and nothing is compared any more.
    bool isEarlierChange(const QString& directory) {
        const auto start = started_.constFind(directory);
        if (start == started_.cend())
            return false;
        if (!start->elapsed.hasExpired(earlierChangesMs) && unchangedSince(directory, start->at))
            return true;
        started_.erase(start);
        return false;
    }

    QHash<QString, Start> started_;
#else
    bool isEarlierChange(const QString&) { return false; }
#endif

    // What was below a folder that is gone or was replaced is not at those paths any more.
    void removeTree(const QString& directory) {
        const auto paths = directories_.values();
        for (const auto& path : paths)
            if (path == directory || path.startsWith(directory + '/'))
                remove(path);
        removeFilesBelow(directory);
    }

    // A file keeps the watch on the folder it was in. On Windows both share one handle, so a new
    // folder at the same path would go on reporting the old one.
    void removeFilesBelow(const QString& directory) {
        const auto files = watcher_.files();
        for (const auto& file : files)
            if (file.startsWith(directory + '/'))
                watcher_.removePath(file);
    }

    // Qt says nothing about a folder replaced by a link to another one; its parent did change.
    void dropReplaced(const QString& parent) {
        const auto paths = directories_.values();
        for (const auto& path : paths) {
            if (path.left(qMax(1, path.lastIndexOf('/'))) != parent ||
                path_links::resolvedPath(path) == path)
                continue;
            removeTree(path);
            emit lost(path);
        }
    }

    void watchFiles() {
        const auto current = watcher_.files();
        for (const auto& file : std::as_const(files_))
            if (!current.contains(file) && QFileInfo(file).isFile() &&
                path_links::resolvedPath(file) == file)
                (void)watcher_.addPath(file);
    }

    QFileSystemWatcher watcher_;
    QSet<QString> directories_;
    QStringList files_;
};

#endif

} // namespace

std::unique_ptr<DirectoryWatcher> DirectoryWatcher::create() {
#if defined(Q_OS_LINUX)
    return std::make_unique<InotifyWatcher>();
#else
    return std::make_unique<QtDirectoryWatcher>();
#endif
}

void DirectoryWatcher::setBudgetForTest(const int directories) {
    budget = directories > 0 ? directories : maximumDirectories;
}

int DirectoryWatcher::total() { return watched; }

bool DirectoryWatcher::takeBudget() {
    if (watched >= budget)
        return false;
    ++watched;
    return true;
}

void DirectoryWatcher::returnBudget(const int directories) { watched -= directories; }

} // namespace faifocode::daemon
