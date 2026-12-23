#include "workspace/OwnerWorkspaceWatch.h"

#include "core/PathLinks.h"
#include "workspace/DirectoryWatcher.h"
#include "workspace/PathSteps.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFuture>
#include <QJsonArray>
#include <QPromise>
#include <QThreadPool>

#include <algorithm>
#include <utility>

#ifdef Q_OS_UNIX
#include <sys/stat.h>
#endif

namespace faifocode::daemon {
namespace {

// File times can be this coarse. An entry written so shortly before it was read could change again
// without a trace, so its state is not trusted.
constexpr qint64 coarsestFileTimeMs = 2'000;
// What the window read and does not watch yet; it asks within moments, for a few entries.
constexpr qsizetype maximumReadStates = 4'096;

QString limitMessage() {
    return QStringLiteral("This machine has no file watches left (inotify limit). Use Refresh to "
                          "see changes, or raise fs.inotify.max_user_watches and "
                          "fs.inotify.max_user_instances there.");
}

QJsonObject failed(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}

// Tells an entry from another one put in its place; empty where the system has no such number.
QByteArray inode(const QString& path) {
#ifdef Q_OS_UNIX
    struct stat status{};
    if (::stat(QFile::encodeName(path).constData(), &status) == 0)
        return QByteArray::number(quint64(status.st_dev)) + ':' +
               QByteArray::number(quint64(status.st_ino));
#else
    Q_UNUSED(path)
#endif
    return {};
}

QString parentOf(const QString& path) { return path.left(qMax(1, path.lastIndexOf('/'))); }

bool inside(const QString& path, const QString& root) {
    return path == root || path.startsWith(root.endsWith('/') ? root : root + '/');
}

// The entries that lead elsewhere in `now` than in `before`, or in only one of them anywhere.
QSet<QString> movedEntries(const QHash<QString, QSet<QString>>& before,
                           const QHash<QString, QSet<QString>>& now) {
    QSet<QString> moved;
    for (auto it = before.cbegin(); it != before.cend(); ++it)
        moved.unite(it.value() - now.value(it.key()));
    for (auto it = now.cbegin(); it != now.cend(); ++it)
        moved.unite(it.value() - before.value(it.key()));
    return moved;
}

} // namespace

OwnerWorkspaceWatch::OwnerWorkspaceWatch(QObject* parent) : QObject(parent) {
    flushTimer_.setSingleShot(true);
    connect(&flushTimer_, &QTimer::timeout, this, &OwnerWorkspaceWatch::flush);
}

OwnerWorkspaceWatch::~OwnerWorkspaceWatch() = default;

bool OwnerWorkspaceWatch::handles(const QString& type) {
    return type == QStringLiteral("fs.watch") || type == QStringLiteral("fs.unwatch");
}

bool OwnerWorkspaceWatch::reads(const QString& type, const QJsonObject& payload) {
    // Every part of one file has the same revision, so the last one stands for the whole read.
    return type == QStringLiteral("fs.read") || type == QStringLiteral("fs.list") ||
           (type == QStringLiteral("fs.read_part") && !payload.contains("length"));
}

QByteArray OwnerWorkspaceWatch::entryState(const QString& path) {
    const QFileInfo entry(path);
    // A file moved into place keeps its old modification time; its metadata time is new.
    const auto changed = entry.fileTime(QFileDevice::FileMetadataChangeTime);
    if (!QDir::isAbsolutePath(path) || !entry.exists() || !changed.isValid())
        return {};
    // Another entry at the same path may have the same size and times.
    return path_links::resolvedPath(path).toUtf8() + '-' + inode(path) + '-' +
           QByteArray::number(entry.size()) + '-' +
           QByteArray::number(entry.lastModified().toMSecsSinceEpoch()) + '-' +
           QByteArray::number(changed.toMSecsSinceEpoch());
}

void OwnerWorkspaceWatch::rememberRead(const QString& path, const QByteArray& state) {
    const auto changed = state.mid(state.lastIndexOf('-') + 1).toLongLong();
    if (state.isEmpty() || QDateTime::currentMSecsSinceEpoch() - changed < coarsestFileTimeMs) {
        readStates_.remove(path);
        return;
    }
    // Forgetting is safe: an entry without a state is read once more.
    if (readStates_.size() >= maximumReadStates)
        readStates_.clear();
    readStates_.insert(path, state);
}

int OwnerWorkspaceWatch::watchedDirectories() const {
    return watcher_ ? static_cast<int>(watcher_->directories().size()) : 0;
}

QJsonObject OwnerWorkspaceWatch::handle(const QString& type, const QJsonObject& payload,
                                        const QStringList& roots) {
    if (type == QStringLiteral("fs.unwatch")) {
        clear();
        return {{"ok", true}};
    }
    return watch(payload, roots);
}

QJsonObject OwnerWorkspaceWatch::watch(const QJsonObject& payload, const QStringList& roots) {
    const auto directories = payload.value("directories").toArray();
    const auto files = payload.value("files").toArray();
    if (directories.size() > maximumShownDirectories || files.size() > maximumFiles) {
        clear();
        return failed("watch_limit", "Too many folders or files are open to watch them all. Use "
                                     "Refresh to see changes.");
    }
    access_ = OwnerWorkspaceFiles(roots);
    // An entry outside the checkouts, or one that is gone, is left out: the rest still counts.
    const auto previousShown = shown_;
    const auto previousFiles = files_;
    const auto previousDirectoryRequest = std::exchange(requestedDirectories_, {});
    const auto previousFileRequest = std::exchange(requestedFiles_, {});
    for (const auto& value : directories)
        requestedDirectories_.append(value.toString());
    for (const auto& value : files)
        requestedFiles_.append(value.toString());
    resolveShown();
    // A window that reads everything after this reply needs no second reason to.
    const bool reread = payload.value("reread").toBool();
    // Entries this request adds. Their folder may be watched already for something else.
    QSet<QString> fresh;
    // One it keeps may lead elsewhere since, which followPaths() can no longer tell after this.
    const auto compare = [&fresh, reread](const auto& before, const auto& now,
                                          const QStringList& requestedBefore,
                                          const QStringList& requested, QSet<QString>& changed) {
        const QSet<QString> known(requestedBefore.cbegin(), requestedBefore.cend());
        const QSet<QString> wanted(requested.cbegin(), requested.cend());
        for (const auto& entry : movedEntries(before, now))
            if (wanted.contains(entry))
                (known.contains(entry) && !reread ? changed : fresh).insert(entry);
        if (reread)
            return;
        // One it adds that leads nowhere inside may have done so when the window read it.
        QSet<QString> leadingInside;
        for (const auto& entries : now)
            leadingInside.unite(entries);
        changed.unite(wanted - known - leadingInside);
    };
    compare(previousShown, shown_, previousDirectoryRequest, requestedDirectories_,
            changedDirectories_);
    compare(previousFiles, files_, previousFileRequest, requestedFiles_, changedFiles_);

    if (!changedDirectories_.isEmpty() || !changedFiles_.isEmpty())
        schedule();

    QString root;
    if (payload.value("git").toBool()) {
        const QString supplied = payload.value("path").toString();
        const QString canonical = QFileInfo(supplied).canonicalFilePath();
        // As git.run: only a registered checkout, by its own path.
        if (roots.contains(canonical) && QDir::cleanPath(supplied) == canonical &&
            OwnerWorkspaceFiles::rootInPlace(canonical))
            root = canonical;
    }
    if (root != root_) {
        clearGit();
        root_ = root;
    }
    if (!watcher_) {
        if (shown_.isEmpty() && files_.isEmpty() && stepDirectories_.isEmpty() && root_.isEmpty())
            return {{"ok", true}, {"directories", 0}, {"files", 0}, {"git", false}};
        watcher_ = DirectoryWatcher::create();
        connect(watcher_.get(), &DirectoryWatcher::changed, this, &OwnerWorkspaceWatch::changed);
        connect(watcher_.get(), &DirectoryWatcher::lost, this, &OwnerWorkspaceWatch::lost);
        connect(watcher_.get(), &DirectoryWatcher::overflowed, this,
                &OwnerWorkspaceWatch::everythingChanged);
    }
    if (!arm(fresh)) {
        clear();
        return failed("watch_limit", limitMessage());
    }
    if (!reread)
        reportChangedSinceRead(fresh);
    for (const auto& path : std::as_const(fresh))
        readStates_.remove(path);
    if (!root_.isEmpty() && gitState_ == GitState::Off)
        scan();
    return {{"ok", true},
            {"directories", shown_.size()},
            {"files", files_.size()},
            {"git", !root_.isEmpty()}};
}

void OwnerWorkspaceWatch::resolveShown() {
    shown_.clear();
    files_.clear();
    fileDirectories_.clear();
    ways_.clear();
    steps_.clear();
    stepDirectories_.clear();
    touchedSteps_.clear();
    resolveAgain_ = false;
    // Entries share most of their folders.
    QHash<QString, bool> insideCheckout;
    const auto resolve = [&](const QString& entry) {
        const Way way{access_.resolvedInside(entry), pathSteps(entry)};
        for (const auto& step : way.steps) {
            // What is above the checkouts is not watched.
            const auto directory = parentOf(step);
            auto known = insideCheckout.find(directory);
            if (known == insideCheckout.end())
                known =
                    insideCheckout.insert(directory, !access_.resolvedInside(directory).isEmpty());
            if (!*known)
                continue;
            steps_.insert(step);
            stepDirectories_.insert(directory);
        }
        ways_.insert(entry, way);
        return way.target;
    };
    for (const auto& entry : std::as_const(requestedDirectories_))
        if (const auto path = resolve(entry); !path.isEmpty())
            shown_[path].insert(entry);
    for (const auto& entry : std::as_const(requestedFiles_))
        // A file is watched through its folder, which has to be inside as well.
        if (const auto path = resolve(entry);
            !path.isEmpty() && !access_.resolvedInside(parentOf(path)).isEmpty()) {
            files_[path].insert(entry);
            fileDirectories_.insert(parentOf(path));
        }
}

bool OwnerWorkspaceWatch::moved(const QString& entry) const {
    const auto way = ways_.value(entry);
    return access_.resolvedInside(entry) != way.target || pathSteps(entry) != way.steps;
}

bool OwnerWorkspaceWatch::pathsMoved() const {
    return std::any_of(ways_.keyBegin(), ways_.keyEnd(),
                       [this](const auto& entry) { return moved(entry); });
}

bool OwnerWorkspaceWatch::pathsMoved(const QSet<QString>& steps) const {
    if (steps.isEmpty())
        return false;
    for (auto it = ways_.cbegin(); it != ways_.cend(); ++it)
        if (std::any_of(it->steps.cbegin(), it->steps.cend(),
                        [&steps](const auto& step) { return steps.contains(step); }) &&
            moved(it.key()))
            return true;
    return false;
}

void OwnerWorkspaceWatch::followPaths() {
    const auto previousShown = shown_;
    const auto previousFiles = files_;
    resolveShown();
    // One that leads out of the checkouts now is reported too: the window shows what was there.
    changedDirectories_.unite(movedEntries(previousShown, shown_));
    changedFiles_.unite(movedEntries(previousFiles, files_));
}

void OwnerWorkspaceWatch::clear() {
    clearGit();
    root_.clear();
    requestedDirectories_.clear();
    requestedFiles_.clear();
    resolveShown();
    changedDirectories_.clear();
    changedFiles_.clear();
    flushTimer_.stop();
    waiting_.invalidate();
    // Closes the inotify instance too. Deferred: this may run inside one of its signals.
    if (watcher_) {
        watcher_->disconnect(this);
        for (const auto& directory : watcher_->directories())
            watcher_->remove(directory);
        watcher_.release()->deleteLater();
    }
}

void OwnerWorkspaceWatch::clearGit() {
    ++generation_;
    gitState_ = GitState::Off;
    gitDirectory_.clear();
    worktree_.clear();
    scanning_ = false;
    rescan_ = false;
    gitChanged_ = false;
}

bool OwnerWorkspaceWatch::arm(const QSet<QString>& fresh) {
    if (beforeArm_)
        beforeArm_();
    QSet<QString> needed = fileDirectories_ + stepDirectories_;
    for (auto it = shown_.cbegin(); it != shown_.cend(); ++it)
        needed.insert(it.key());
    QSet<QString> added;
    const auto addAll = [this, &added](const QSet<QString>& directories) {
        QStringList missing;
        for (const auto& directory : directories)
            if (!watcher_->contains(directory))
                missing.append(directory);
        // A folder before those in it: one that is moved meanwhile is then reported by the folder
        // that holds it, instead of being watched at its new place under the old path.
        missing.sort();
        for (const auto& directory : std::as_const(missing)) {
            if (beforeAdd_)
                beforeAdd_();
            if (!leadsInside(directory))
                continue;
            const auto outcome = watcher_->add(directory);
            if (outcome == DirectoryWatcher::Added::Limit)
                return false;
            if (outcome == DirectoryWatcher::Added::Yes)
                added.insert(directory);
        }
        return true;
    };
    for (;;) {
        QSet<QString> git;
        QStringList files = files_.keys();
        if (!gitDirectory_.isEmpty()) {
            // Every commit, checkout and reset appends to the reflog, also one that leaves HEAD
            // unchanged.
            git = {gitDirectory_, gitDirectory_ + QStringLiteral("/logs")};
            files.append(gitDirectory_ + QStringLiteral("/logs/HEAD"));
        }
        for (const auto& directory : watcher_->directories())
            if (!needed.contains(directory) && !git.contains(directory) &&
                !worktree_.contains(directory))
                watcher_->remove(directory);
        watcher_->setFiles(files);
        if (addAll(needed) && addAll(git) && addAll(worktree_))
            break;
        // What the window shows goes first, then the Git directory, then the checkout's other
        // folders. The last of them gives way.
        if (worktree_.isEmpty()) {
            if (gitDirectory_.isEmpty())
                return false;
            gitDirectory_.clear();
        }
        setGitState(GitState::Limited, limitMessage());
    }
    // Changes made while these were not watched were not reported.
    for (const auto& directory : std::as_const(added))
        for (const auto& path : shown_.value(directory))
            if (!fresh.contains(path))
                changedDirectories_.insert(path);
    for (auto it = files_.cbegin(); it != files_.cend(); ++it)
        if (added.contains(parentOf(it.key())))
            for (const auto& path : it.value())
                if (!fresh.contains(path))
                    changedFiles_.insert(path);
    // Something on the way may have been replaced before its folder was watched.
    resolveAgain_ = resolveAgain_ || (!added.isEmpty() && pathsMoved());
    if (resolveAgain_ || !changedDirectories_.isEmpty() || !changedFiles_.isEmpty())
        schedule();
    return true;
}

bool OwnerWorkspaceWatch::leadsInside(const QString& directory) const {
    return path_links::resolvedPath(directory) == directory ||
           !access_.resolvedInside(directory).isEmpty();
}

void OwnerWorkspaceWatch::reportChangedSinceRead(const QSet<QString>& fresh) {
    const auto collect = [this, &fresh](const QHash<QString, QSet<QString>>& entries,
                                        QSet<QString>& changed) {
        for (const auto& paths : entries)
            for (const auto& path : paths) {
                if (!fresh.contains(path))
                    continue;
                const auto known = readStates_.value(path);
                if (known.isEmpty() || known != entryState(path))
                    changed.insert(path);
            }
    };
    collect(shown_, changedDirectories_);
    collect(files_, changedFiles_);
    if (!changedDirectories_.isEmpty() || !changedFiles_.isEmpty())
        schedule();
}

void OwnerWorkspaceWatch::setGitState(const GitState state, const QString& message) {
    if (state != GitState::Watching)
        worktree_.clear();
    if (gitState_ == state)
        return;
    gitState_ = state;
    const QString name = state == GitState::Watching  ? QStringLiteral("watching")
                         : state == GitState::Limited ? QStringLiteral("limited")
                                                      : QStringLiteral("unavailable");
    emit notice(QStringLiteral("fs.watch.state"),
                {{"path", root_}, {"state", name}, {"message", message}});
}

void OwnerWorkspaceWatch::scan() {
    if (gitState_ == GitState::Off)
        gitState_ = GitState::Scanning;
    rescan_ = false;
    scanning_ = true;
    const auto promise = std::make_shared<QPromise<WorktreeDirectories>>();
    promise->future().then(this,
                           [this, generation = generation_](const WorktreeDirectories& found) {
                               if (generation == generation_)
                                   scanned(found);
                           });
    // Its own small pool: a large checkout must not hold back the daemon's other work.
    static QThreadPool pool;
    pool.setMaxThreadCount(1);
    pool.start([promise, root = root_] {
        promise->start();
        promise->addResult(worktreeDirectories(root, maximumWorktreeDirectories));
        promise->finish();
    });
}

void OwnerWorkspaceWatch::scanned(const WorktreeDirectories& result) {
    scanning_ = false;
    // A later scan that fails, for example while Git rewrites the checkout, keeps what is known.
    // A link in the checkout's place is no checkout to keep.
    if (!result.ok && gitState_ == GitState::Watching && OwnerWorkspaceFiles::rootInPlace(root_))
        return;
    gitDirectory_ = result.gitDirectory;
    const auto previous = std::exchange(worktree_, {});
    if (result.ok && !result.tooMany)
        worktree_ = QSet<QString>(result.directories.cbegin(), result.directories.cend());
    const bool grew = std::any_of(worktree_.cbegin(), worktree_.cend(),
                                  [&previous](const auto& d) { return !previous.contains(d); });
    const bool first = gitState_ == GitState::Scanning;
    if (!arm()) {
        const QString root = root_;
        clear();
        emit notice(QStringLiteral("fs.watch.state"),
                    {{"path", root}, {"state", "limited"}, {"message", limitMessage()}});
        return;
    }
    if (result.tooMany)
        setGitState(GitState::Limited,
                    QStringLiteral("This checkout has too many folders to watch. Use Refresh "
                                   "Status to see changes to files that are not open."));
    else if (!result.ok)
        setGitState(GitState::Unavailable,
                    QStringLiteral("The checkout could not be watched. Use Refresh Status to see "
                                   "changes."));
    else if (gitState_ == GitState::Scanning)
        setGitState(GitState::Watching, {});
    // Files may have changed before their folders were watched.
    if (first || grew) {
        gitChanged_ = true;
        schedule();
    }
    // So may folders inside them. The scan that finds none ends this.
    rescan_ = rescan_ || (grew && gitState_ == GitState::Watching);
    if (rescan_)
        schedule();
}

void OwnerWorkspaceWatch::changed(const QString& directory, const QString& name, const bool listing,
                                  const bool isDirectory) {
    const QString path = directory + '/' + name;
    bool relevant = false;
    if (listing && !name.isEmpty() && steps_.contains(path)) {
        touchedSteps_.insert(path);
        relevant = true;
    }
    if (listing && name.isEmpty() && stepDirectories_.contains(directory)) {
        for (const auto& step : std::as_const(steps_))
            if (parentOf(step) == directory)
                touchedSteps_.insert(step);
        relevant = true;
    }
    if (listing) {
        if (const auto found = shown_.constFind(directory); found != shown_.cend()) {
            changedDirectories_.unite(*found);
            relevant = true;
        }
        // A folder that was removed and made again has to be watched again, also when nothing
        // else about this one matters (Git's logs folder).
        relevant = relevant || isDirectory;
    }
    if (fileDirectories_.contains(directory)) {
        for (auto it = files_.cbegin(); it != files_.cend(); ++it) {
            if (name.isEmpty() ? parentOf(it.key()) != directory : it.key() != path)
                continue;
            changedFiles_.unite(it.value());
            gitChanged_ = gitChanged_ || (!root_.isEmpty() && inside(it.key(), root_));
            relevant = true;
        }
    }
    if (!gitDirectory_.isEmpty()) {
        static const QSet<QString> state{QStringLiteral("HEAD"), QStringLiteral("index"),
                                         QStringLiteral("FETCH_HEAD"),
                                         QStringLiteral("MERGE_HEAD")};
        const bool reflog = directory == gitDirectory_ + QStringLiteral("/logs") &&
                            (name.isEmpty() || name == QStringLiteral("HEAD"));
        if (reflog || (directory == gitDirectory_ && (name.isEmpty() || state.contains(name)))) {
            gitChanged_ = true;
            relevant = true;
        }
    }
    if (worktree_.contains(directory) && name != QStringLiteral(".git")) {
        gitChanged_ = true;
        relevant = true;
        rescan_ = rescan_ || name.isEmpty() || (listing && isDirectory) ||
                  name == QStringLiteral(".gitignore");
    }
    if (relevant)
        schedule();
}

void OwnerWorkspaceWatch::lost(const QString& directory) {
    for (const auto& step : std::as_const(steps_))
        if (inside(step, directory))
            touchedSteps_.insert(step);
    for (auto it = shown_.cbegin(); it != shown_.cend(); ++it)
        if (inside(it.key(), directory))
            changedDirectories_.unite(it.value());
    for (auto it = files_.cbegin(); it != files_.cend(); ++it)
        if (inside(it.key(), directory))
            changedFiles_.unite(it.value());
    if (worktree_.contains(directory)) {
        gitChanged_ = true;
        rescan_ = true;
    }
    schedule();
}

void OwnerWorkspaceWatch::everythingChanged() {
    for (const auto& paths : std::as_const(shown_))
        changedDirectories_.unite(paths);
    for (const auto& paths : std::as_const(files_))
        changedFiles_.unite(paths);
    gitChanged_ = !root_.isEmpty();
    resolveAgain_ = !steps_.isEmpty();
    // Also while a scan runs: it may have passed a folder before the change that was missed.
    rescan_ = gitState_ == GitState::Watching || gitState_ == GitState::Scanning;
    schedule();
}

void OwnerWorkspaceWatch::schedule() {
    if (!waiting_.isValid())
        waiting_.start();
    const qint64 remaining = longestDelayMs - waiting_.elapsed();
    flushTimer_.start(static_cast<int>(std::clamp<qint64>(remaining, 0, quietMs)));
}

void OwnerWorkspaceWatch::flush() {
    waiting_.invalidate();
    if (ready_ && !ready_()) {
        schedule();
        return;
    }
    if (resolveAgain_ || pathsMoved(touchedSteps_))
        followPaths();
    touchedSteps_.clear();
    // Folders that were removed and made again, as a branch switch does.
    if (watcher_ && !arm()) {
        const QString root = root_;
        clear();
        emit notice(QStringLiteral("fs.watch.state"),
                    {{"path", root}, {"state", "limited"}, {"message", limitMessage()}});
        return;
    }
    const auto directories = std::exchange(changedDirectories_, {});
    const auto files = std::exchange(changedFiles_, {});
    const bool git = std::exchange(gitChanged_, false);
    // arm() may have scheduled what this flush now sends.
    flushTimer_.stop();
    waiting_.invalidate();
    if (resolveAgain_)
        schedule();
    // One scan at a time; scanned() comes back here when more changed meanwhile.
    if (rescan_ && !scanning_ && gitState_ == GitState::Watching)
        scan();
    if (directories.isEmpty() && files.isEmpty() && !git)
        return;
    emit notice(QStringLiteral("fs.changed"),
                {{"path", root_},
                 {"directories", QJsonArray::fromStringList(directories.values())},
                 {"files", QJsonArray::fromStringList(files.values())},
                 {"git", git}});
}

} // namespace faifocode::daemon
