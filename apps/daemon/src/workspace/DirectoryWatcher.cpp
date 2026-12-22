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
#include <unistd.h>
#else
#include <QFileInfo>
#include <QFileSystemWatcher>
#endif

namespace faifocode::daemon {
namespace {

int budget = DirectoryWatcher::maximumDirectories;
int watched = 0;

#if defined(Q_OS_LINUX)

constexpr std::uint32_t watchedEvents = IN_MODIFY | IN_ATTRIB | IN_CREATE | IN_DELETE |
                                        IN_MOVED_FROM | IN_MOVED_TO | IN_DELETE_SELF |
                                        IN_MOVE_SELF | IN_ONLYDIR | IN_EXCL_UNLINK;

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
        // One inode has one watch: a directory that moved would keep events under its old path.
        if (const QString previous = byWatch_.value(watch); !previous.isEmpty()) {
            byPath_.remove(previous);
            returnBudget(1);
        }
        byPath_.insert(directory, watch);
        byWatch_.insert(watch, directory);
        return Added::Yes;
    }

    void remove(const QString& directory) override {
        const auto found = byPath_.constFind(directory);
        if (found == byPath_.cend())
            return;
        const int watch = *found;
        inotify_rm_watch(descriptor_, watch);
        forget(watch);
    }

    bool contains(const QString& directory) const override { return byPath_.contains(directory); }
    QStringList directories() const override { return byPath_.keys(); }
    void setFiles(const QStringList&) override {}

  private:
    void forget(const int watch) {
        const QString directory = byWatch_.take(watch);
        if (!directory.isEmpty() && byPath_.remove(directory))
            returnBudget(1);
    }

    // A folder that was renamed took its subfolders along; their old paths mean nothing now.
    // Says whether any of them was watched.
    bool removeTree(const QString& directory) {
        const QString below = directory + '/';
        const auto paths = byPath_.keys();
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
        const auto paths = std::exchange(byPath_, {}).keys();
        // A path left out here is no longer contained, so the owner adds it again or learns why
        // it cannot.
        // That goes for a path that leads through a link now: following it is not decided here.
        for (const auto& path : paths)
            if (path_links::resolvedPath(path) == path)
                (void)add(path);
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
        const QString directory = byWatch_.value(event.wd);
        if (directory.isEmpty())
            return; // Removed while its events were still queued.
        if ((event.mask & (IN_IGNORED | IN_DELETE_SELF | IN_MOVE_SELF | IN_UNMOUNT)) != 0) {
            // After a rename the kernel keeps watching the inode under its new name.
            if ((event.mask & IN_MOVE_SELF) != 0)
                removeTree(directory);
            forget(event.wd);
            emit lost(directory);
            return;
        }
        if (event.len == 0)
            return; // The directory's own attributes.
        const QString name = QFile::decodeName(event.name);
        // The folder's own IN_MOVE_SELF comes later and finds its watch gone, so say it here.
        if ((event.mask & IN_MOVED_FROM) != 0 && (event.mask & IN_ISDIR) != 0 &&
            removeTree(directory + '/' + name))
            emit lost(directory + '/' + name);
        const bool listing =
            (event.mask & (IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO)) != 0;
        emit changed(directory, name, listing, (event.mask & IN_ISDIR) != 0);
    }

    int descriptor_{-1};
    QHash<QString, int> byPath_;
    QHash<int, QString> byWatch_;
};

#else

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
                        emit changed(directory, {}, true, false);
                        return;
                    }
                    remove(directory);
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
        if (!watcher_.addPath(directory)) {
            returnBudget(1);
            return Added::Limit;
        }
        directories_.insert(directory);
        return Added::Yes;
    }
    void remove(const QString& directory) override {
        if (!directories_.remove(directory))
            return;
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
    // Qt says nothing about a folder replaced by a link to another one; its parent did change.
    void dropReplaced(const QString& parent) {
        const auto paths = directories_.values();
        for (const auto& path : paths) {
            if (path.left(qMax(1, path.lastIndexOf('/'))) != parent ||
                path_links::resolvedPath(path) == path)
                continue;
            for (const auto& below : paths)
                if (below == path || below.startsWith(path + '/'))
                    remove(below);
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
