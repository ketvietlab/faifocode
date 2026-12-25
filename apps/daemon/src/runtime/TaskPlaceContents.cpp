// ADR 0140: what is inside a folder that is to be removed, and its deletion.
#include "runtime/TaskPlaceContents.h"

#include "FolderMounts.h"
#include "GitCommand.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QTemporaryDir>

#ifdef Q_OS_UNIX
#include <fts.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstring>
#include <memory>
#endif

namespace faifocode::daemon::task_places {
namespace {

using faifocode::git::mountRefusal;
using faifocode::git::runGit;

bool isWithin(const QString& path, const QString& folder) {
    return path == folder || path.startsWith(folder + QLatin1Char('/'));
}

QString line(const QByteArray& output) { return QFile::decodeName(output).trimmed(); }

// The repository a checkout belongs to, by its shared Git folder.
QString commonDirectory(const QString& path, QString* error) {
    const auto answer =
        runGit(path, {QStringLiteral("rev-parse"), QStringLiteral("--path-format=absolute"),
                      QStringLiteral("--git-common-dir")});
    *error = answer.error;
    return answer.error.isEmpty() ? QFileInfo(line(answer.output)).canonicalFilePath() : QString{};
}

#ifdef Q_OS_UNIX
struct CloseTree final {
    void operator()(FTS* tree) const { ::fts_close(tree); }
};
using Tree = std::unique_ptr<FTS, CloseTree>;

Tree openTree(const QString& folder, const int options) {
    QByteArray path = QFile::encodeName(folder);
    std::array<char*, 2> roots{path.data(), nullptr};
    return Tree(::fts_open(roots.data(), options | FTS_PHYSICAL | FTS_NOCHDIR, nullptr));
}

QString reason(const int code) { return QString::fromLocal8Bit(std::strerror(code)); }

bool looksBare(const QString& directory) {
    const QDir place(directory);
    return QFileInfo(place.filePath(QStringLiteral("HEAD"))).isFile() &&
           QFileInfo(place.filePath(QStringLiteral("objects"))).isDir() &&
           QFileInfo(place.filePath(QStringLiteral("refs"))).isDir();
}
#endif

QString unread(const QString& path, const QString& error) {
    return QStringLiteral("The repository %1 could not be read: %2").arg(path, error);
}

QString unsaved(const QString& path, const qulonglong commits) {
    return QStringLiteral("%1 has %2 on no remote branch.")
        .arg(path,
             commits == 1 ? QStringLiteral("1 commit") : QStringLiteral("%1 commits").arg(commits));
}

bool hasCommit(const QString& repository, const QString& commit) {
    return !commit.isEmpty() &&
           runGit(repository, {QStringLiteral("cat-file"), QStringLiteral("-e"),
                               commit + QStringLiteral("^{commit}")})
               .error.isEmpty();
}

// Whether the repository at `address` has all of `commits`, named by a ref there or not. It is
// asked from an empty repository: Git asks nobody for what it already has.
bool originHas(const QString& address, const QStringList& commits) {
    const QTemporaryDir empty;
    return empty.isValid() &&
           runGit(empty.path(), {QStringLiteral("init"), QStringLiteral("--quiet"),
                                 QStringLiteral("--bare"), QStringLiteral("--template=")})
               .error.isEmpty() &&
           runGit(empty.path(), {QStringLiteral("remote"), QStringLiteral("add"),
                                 QStringLiteral("--"), QStringLiteral("origin"), address})
               .error.isEmpty() &&
           runGit(empty.path(),
                  QStringList{QStringLiteral("fetch"), QStringLiteral("--quiet"),
                              QStringLiteral("--no-tags"), QStringLiteral("--depth=1"),
                              QStringLiteral("--filter=tree:0"), QStringLiteral("origin")} +
                      commits,
                  300'000)
               .error.isEmpty();
}

// What would be lost with the mirror at `path`. That it is a mirror says only how it was cloned:
// branches can have been made in it since, and they look like its origin's. So the origin is asked.
QString mirrorRefusal(const QString& path, const QString& saved) {
    constexpr int slow = 60'000;
    const auto unchecked = [&](const QString& error) {
        return QStringLiteral("The origin of the mirror %1 could not be checked: %2")
            .arg(path, error);
    };
    const auto origin = runGit(
        path, {QStringLiteral("ls-remote"), QStringLiteral("--quiet"), QStringLiteral("origin")},
        slow);
    if (!origin.error.isEmpty())
        return unchecked(origin.error);
    QSet<QByteArray> there;
    for (const QByteArray& entry : origin.output.split('\n'))
        there.insert(entry.left(entry.indexOf('\t')));
    const auto refs = runGit(path, {QStringLiteral("for-each-ref"),
                                    QStringLiteral("--format=%(objectname) %(refname)")});
    if (!refs.error.isEmpty())
        return unread(path, refs.error);
    QStringList different;
    QStringList pulls;
    for (const QByteArray& entry : refs.output.split('\n')) {
        const QByteArray object = entry.left(entry.indexOf(' '));
        if (!object.isEmpty() && !there.contains(object))
            (entry.contains(" refs/pull/") ? pulls : different).append(QString::fromLatin1(object));
    }
    // HEAD can be detached; without a commit this fails.
    const auto head = runGit(path, {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                                    QStringLiteral("--quiet"), QStringLiteral("HEAD")});
    if (const QByteArray object = head.output.trimmed();
        !object.isEmpty() && !there.contains(object))
        different.append(QString::fromLatin1(object));
    if (different.isEmpty() && pulls.isEmpty())
        return {};
    const auto url = runGit(
        path, {QStringLiteral("remote"), QStringLiteral("get-url"), QStringLiteral("origin")});
    if (!url.error.isEmpty())
        return unchecked(url.error);
    QString address = line(url.output);
    if (const QString local = QDir(path).absoluteFilePath(address); QFileInfo(local).isDir())
        address = local;
    // GitHub replaces its refs of a pull request all the time and no branch names the old ones, but
    // it still has them. One that was made here it does not have.
    if (!pulls.isEmpty() && !originHas(address, pulls))
        different += pulls;
    if (different.isEmpty())
        return {};
    // Older than its origin, or with commits of its own: only the origin's history tells. It is
    // read into a repository beside the mirror that borrows its objects, so the mirror, which may
    // stay, gets no ref it would push.
    const QTemporaryDir directory;
    const QString beside = directory.filePath(QStringLiteral("origin.git"));
    if (!directory.isValid())
        return unchecked(directory.errorString());
    if (const auto made = runGit(directory.path(),
                                 {QStringLiteral("init"), QStringLiteral("--quiet"),
                                  QStringLiteral("--bare"), QStringLiteral("--template="), beside});
        !made.error.isEmpty())
        return unchecked(made.error);
    QFile borrowed(QDir(beside).filePath(QStringLiteral("objects/info/alternates")));
    const QByteArray objects = QFile::encodeName(QDir(path).filePath(QStringLiteral("objects")));
    if (!QDir(beside).mkpath(QStringLiteral("objects/info")) ||
        !borrowed.open(QIODevice::WriteOnly) || borrowed.write(objects + '\n') < 0 ||
        !borrowed.flush())
        return unchecked(borrowed.errorString());
    const auto fetched =
        runGit(beside,
               {QStringLiteral("-c"), QStringLiteral("gc.auto=0"), QStringLiteral("fetch"),
                QStringLiteral("--quiet"), QStringLiteral("--no-tags"),
                QStringLiteral("--no-recurse-submodules"), QStringLiteral("--"), address,
                QStringLiteral("+refs/heads/*:refs/remotes/origin/*")},
               300'000);
    if (!fetched.error.isEmpty())
        return unchecked(fetched.error);
    QStringList known{QStringLiteral("--not"), QStringLiteral("--remotes")};
    if (hasCommit(beside, saved))
        known.append(saved);
    const auto count = runGit(beside,
                              QStringList{QStringLiteral("rev-list"), QStringLiteral("--count")} +
                                  different + known + QStringList{QStringLiteral("--")},
                              slow);
    bool counted = false;
    const auto commits = count.output.trimmed().toULongLong(&counted);
    if (!count.error.isEmpty() || !counted)
        return unread(path, count.error);
    return commits == 0 ? QString{} : unsaved(path, commits);
}

} // namespace

Contents contentsOf(const QString& folder) {
    Contents contents;
#ifdef Q_OS_UNIX
    contents.error = mountRefusal(folder);
    if (!contents.error.isEmpty())
        return contents;
    const Tree tree = openTree(folder, 0);
    if (!tree) {
        contents.error = QStringLiteral("%1 could not be read.").arg(folder);
        return contents;
    }
    dev_t disk{};
    errno = 0;
    while (FTSENT* entry = ::fts_read(tree.get())) {
        const QByteArrayView name(entry->fts_name, static_cast<qsizetype>(entry->fts_namelen));
        const auto path = [&] { return QFile::decodeName(entry->fts_path); };
        switch (entry->fts_info) {
        case FTS_D: {
            if (entry->fts_level == FTS_ROOTLEVEL) {
                disk = entry->fts_statp->st_dev;
            } else if (entry->fts_statp->st_dev != disk) {
                contents.error = QStringLiteral("Another disk is mounted at %1.").arg(path());
                return contents;
            }
            if (name == ".git") {
                contents.checkouts.append(QFileInfo(path()).path());
                ::fts_set(tree.get(), entry, FTS_SKIP);
            } else if (looksBare(path())) {
                contents.bare.append(path());
                ::fts_set(tree.get(), entry, FTS_SKIP);
            }
            break;
        }
        case FTS_F:
        case FTS_SL:
        case FTS_SLNONE:
            if (name == ".git")
                contents.checkouts.append(QFileInfo(path()).path());
            break;
        case FTS_DNR:
        case FTS_ERR:
        case FTS_NS:
            contents.error =
                QStringLiteral("%1 could not be read: %2.").arg(path(), reason(entry->fts_errno));
            return contents;
        default:
            break;
        }
        errno = 0;
    }
    if (errno != 0)
        contents.error = QStringLiteral("%1 could not be read: %2.").arg(folder, reason(errno));
#else
    contents.error = QStringLiteral("%1 could not be read.").arg(folder);
#endif
    return contents;
}

bool isLinkedOutside(const QString& path, const QString& folder) {
    QString error;
    const QString common = commonDirectory(path, &error);
    return !common.isEmpty() && !isWithin(common, folder);
}

QString repositoryRefusal(const QString& path, const bool bare, const QString& folder,
                          const QString& saved) {
    constexpr int slow = 60'000;
    QString error;
    const QString common = commonDirectory(path, &error);
    if (common.isEmpty())
        return unread(path, error);
    const bool outside = !isWithin(common, folder);
    if (!bare) {
        const auto top =
            runGit(path, {QStringLiteral("rev-parse"), QStringLiteral("--show-toplevel")});
        // A `.git` that belongs to nothing makes Git answer for a repository around it.
        if (!top.error.isEmpty() || QFileInfo(line(top.output)).canonicalFilePath() != path)
            return unread(path, top.error.isEmpty() ? QStringLiteral("it is not a checkout.")
                                                    : top.error);
        // Without the repository's filters a fresh checkout would read as changed.
        const auto status = runGit(path,
                                   {QStringLiteral("status"), QStringLiteral("--porcelain=v1"),
                                    QStringLiteral("-z"), QStringLiteral("--untracked-files=all"),
                                    QStringLiteral("--ignore-submodules=none")},
                                   slow, false, git_inspection::Filters::KeptForCleanCheck);
        if (!status.error.isEmpty())
            return unread(path, status.error);
        if (!status.output.isEmpty())
            return QStringLiteral("%1 has uncommitted or untracked changes.").arg(path);
        const auto index = runGit(
            path, {QStringLiteral("ls-files"), QStringLiteral("-v"), QStringLiteral("-z")}, slow);
        if (!index.error.isEmpty())
            return unread(path, index.error);
        for (const QByteArray& entry : index.output.split('\0'))
            // Sparse checkouts skip files too, but one that is there may hold a change.
            if (!entry.isEmpty() &&
                ((entry.front() >= 'a' && entry.front() <= 'z') ||
                 (entry.front() == 'S' &&
                  QFileInfo::exists(QDir(path).filePath(QFile::decodeName(entry.mid(2)))))))
                return QStringLiteral("The index of %1 hides files from change detection.")
                    .arg(path);
    }
    if (!outside) {
        // A repository that goes with the folder takes its stash and its other worktrees along.
        const auto stash =
            runGit(path, {QStringLiteral("for-each-ref"), QStringLiteral("refs/stash")});
        if (!stash.error.isEmpty())
            return unread(path, stash.error);
        if (!stash.output.trimmed().isEmpty())
            return QStringLiteral("%1 has stashed changes.").arg(path);
        const auto worktrees = runGit(path, {QStringLiteral("worktree"), QStringLiteral("list"),
                                             QStringLiteral("--porcelain"), QStringLiteral("-z")});
        if (!worktrees.error.isEmpty())
            return unread(path, worktrees.error);
        for (const QByteArray& entry : worktrees.output.split('\0')) {
            if (!entry.startsWith("worktree "))
                continue;
            const QFileInfo other(QFile::decodeName(entry.mid(9)));
            if (other.exists() && !isWithin(other.canonicalFilePath(), folder))
                return QStringLiteral("%1 holds the repository of the worktree %2.")
                    .arg(path, other.filePath());
        }
        const auto mirror = runGit(path, {QStringLiteral("config"), QStringLiteral("--get"),
                                          QStringLiteral("remote.origin.mirror")});
        if (bare && mirror.output.trimmed() == "true")
            return mirrorRefusal(path, saved);
    }
    // What is known to be elsewhere: remote branches, the merged head, and the commits a shallow
    // clone was cut at, which came from its origin.
    QStringList known{QStringLiteral("--not"), QStringLiteral("--remotes")};
    if (hasCommit(path, saved))
        known.append(saved);
    QFile shallow(QDir(common).filePath(QStringLiteral("shallow")));
    if (shallow.open(QIODevice::ReadOnly) && shallow.size() < 1024 * 1024)
        for (const QByteArray& commit : shallow.readAll().split('\n'))
            if (!commit.isEmpty())
                known.append(QString::fromLatin1(commit));
    QStringList count{QStringLiteral("rev-list"), QStringLiteral("--count")};
    // A linked worktree's branches stay with its repository; only a commit of a detached head
    // would be lost, and the branch it is on is checked the same way.
    if (!outside)
        count << QStringLiteral("--branches") << QStringLiteral("--tags");
    const bool born = runGit(path, {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                                    QStringLiteral("--quiet"), QStringLiteral("HEAD")})
                          .error.isEmpty();
    if (born)
        count << QStringLiteral("HEAD");
    else if (outside)
        return {};
    const auto left = runGit(path, count + known + QStringList{QStringLiteral("--")}, slow);
    bool counted = false;
    const auto commits = left.output.trimmed().toULongLong(&counted);
    if (!left.error.isEmpty() || !counted)
        return unread(path, left.error);
    return commits == 0 ? QString{} : unsaved(path, commits);
}

QString removeLinked(const QString& path) {
    // Again, and not left to Git, which deletes what is in a mount.
    if (const QString mounted = mountRefusal(path); !mounted.isEmpty())
        return mounted;
    QString error;
    const QString common = commonDirectory(path, &error);
    if (common.isEmpty())
        return QStringLiteral("The repository of %1 could not be read: %2").arg(path, error);
    const auto removed = runGit(
        common, {QStringLiteral("worktree"), QStringLiteral("remove"), QStringLiteral("--"), path},
        600'000);
    return removed.error.isEmpty()
               ? QString{}
               : QStringLiteral("git worktree remove failed for %1: %2").arg(path, removed.error);
}

QString deleteTree(const QString& folder) {
#ifdef Q_OS_UNIX
    // Again: it can have been mounted since the folder was read.
    if (const QString mounted = mountRefusal(folder); !mounted.isEmpty())
        return mounted;
    const Tree tree = openTree(folder, FTS_XDEV);
    if (!tree)
        return QStringLiteral("%1 could not be read.").arg(folder);
    QString first;
    const auto failed = [&](const FTSENT* entry, const int code) {
        if (first.isEmpty())
            first = QStringLiteral("%1: %2").arg(QFile::decodeName(entry->fts_path), reason(code));
    };
    while (FTSENT* entry = ::fts_read(tree.get())) {
        switch (entry->fts_info) {
        case FTS_D:
            // Package caches make their folders read-only, which protects what is in them.
            if ((entry->fts_statp->st_mode & S_IRWXU) != S_IRWXU)
                (void)::chmod(entry->fts_accpath, (entry->fts_statp->st_mode & 07777) | S_IRWXU);
            break;
        case FTS_DP:
            if (::rmdir(entry->fts_accpath) != 0)
                failed(entry, errno);
            break;
        case FTS_DNR:
        case FTS_ERR:
        case FTS_NS:
            failed(entry, entry->fts_errno);
            break;
        default:
            if (::unlink(entry->fts_accpath) != 0)
                failed(entry, errno);
        }
    }
    return first;
#else
    Q_UNUSED(folder);
    return QStringLiteral("not supported on this system");
#endif
}

} // namespace faifocode::daemon::task_places
