// ADR 0140: what is inside a folder that is to be removed, and its deletion.
#include "runtime/TaskPlaceContents.h"

#include "GitCommand.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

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

} // namespace

Contents contentsOf(const QString& folder) {
    Contents contents;
#ifdef Q_OS_UNIX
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
    const auto unread = [&](const QString& error) {
        return QStringLiteral("The repository %1 could not be read: %2").arg(path, error);
    };
    QString error;
    const QString common = commonDirectory(path, &error);
    if (common.isEmpty())
        return unread(error);
    const bool outside = !isWithin(common, folder);
    if (!bare) {
        const auto top =
            runGit(path, {QStringLiteral("rev-parse"), QStringLiteral("--show-toplevel")});
        // A `.git` that belongs to nothing makes Git answer for a repository around it.
        if (!top.error.isEmpty() || QFileInfo(line(top.output)).canonicalFilePath() != path)
            return unread(top.error.isEmpty() ? QStringLiteral("it is not a checkout.")
                                              : top.error);
        const auto status = runGit(path,
                                   {QStringLiteral("status"), QStringLiteral("--porcelain=v1"),
                                    QStringLiteral("-z"), QStringLiteral("--untracked-files=all"),
                                    QStringLiteral("--ignore-submodules=none")},
                                   slow);
        if (!status.error.isEmpty())
            return unread(status.error);
        if (!status.output.isEmpty())
            return QStringLiteral("%1 has uncommitted or untracked changes.").arg(path);
        const auto index = runGit(
            path, {QStringLiteral("ls-files"), QStringLiteral("-v"), QStringLiteral("-z")}, slow);
        if (!index.error.isEmpty())
            return unread(index.error);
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
            return unread(stash.error);
        if (!stash.output.trimmed().isEmpty())
            return QStringLiteral("%1 has stashed changes.").arg(path);
        const auto worktrees = runGit(path, {QStringLiteral("worktree"), QStringLiteral("list"),
                                             QStringLiteral("--porcelain"), QStringLiteral("-z")});
        if (!worktrees.error.isEmpty())
            return unread(worktrees.error);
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
            return {}; // Every ref in it is a copy of its origin's.
    }
    // What is known to be elsewhere: remote branches, the merged head, and the commits a shallow
    // clone was cut at, which came from its origin.
    QStringList known{QStringLiteral("--not"), QStringLiteral("--remotes")};
    if (!saved.isEmpty() && runGit(path, {QStringLiteral("cat-file"), QStringLiteral("-e"),
                                          saved + QStringLiteral("^{commit}")})
                                .error.isEmpty())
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
    const auto unsaved = runGit(path, count + known + QStringList{QStringLiteral("--")}, slow);
    bool counted = false;
    const auto commits = unsaved.output.trimmed().toULongLong(&counted);
    if (!unsaved.error.isEmpty() || !counted)
        return unread(unsaved.error);
    if (commits != 0)
        return QStringLiteral("%1 has %2 on no remote branch.")
            .arg(path, commits == 1 ? QStringLiteral("1 commit")
                                    : QStringLiteral("%1 commits").arg(commits));
    return {};
}

QString removeLinked(const QString& path) {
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
