// ADR 0114 §10: the size of a worktree and its removal, off the session runtime's event loop.
#include "runtime/TeamWorktreeRemoval.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QThreadPool>

#include <algorithm>

#ifdef Q_OS_UNIX
#include <sys/stat.h>
#endif

namespace ketplus::daemon::team_git {
namespace {

struct GitAnswer final {
    bool ok{false};
    QString output;
    QString error;
};

GitAnswer git(const QString& directory, const QStringList& arguments, const int timeoutMs) {
    QProcess process;
    process.setWorkingDirectory(directory);
    auto environment = QProcessEnvironment::systemEnvironment();
    for (const auto& key : environment.keys())
        if (key.startsWith(QLatin1String("GIT_")))
            environment.remove(key);
    process.setProcessEnvironment(environment);
    process.start(QStringLiteral("git"), arguments);
    if (!process.waitForFinished(timeoutMs)) {
        process.kill();
        process.waitForFinished(1000);
        return {.ok = false, .output = {}, .error = QStringLiteral("git did not answer in time.")};
    }
    const QString error = QString::fromUtf8(process.readAllStandardError()).trimmed();
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
        return {.ok = false,
                .output = {},
                .error = error.isEmpty() ? QStringLiteral("git failed.") : error};
    return {.ok = true, .output = QString::fromUtf8(process.readAllStandardOutput()), .error = {}};
}

} // namespace

// The bytes the folder takes on disk, without following links out of it.
qint64 sizeOnDisk(const QString& folder) {
    qint64 total = 0;
    QDirIterator files(folder, QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                       QDirIterator::Subdirectories);
    while (files.hasNext()) {
        const QString path = files.next();
#ifdef Q_OS_UNIX
        struct stat status{};
        if (::lstat(QFile::encodeName(path).constData(), &status) == 0) {
            total += static_cast<qint64>(status.st_blocks) * 512;
            continue;
        }
#endif
        total += QFileInfo(path).size();
    }
    return total;
}

QList<Checkout> repositoryCheckouts(const QString& repository, QString* error) {
    const auto listed = git(repository, {"worktree", "list", "--porcelain", "-z"}, 5000);
    QList<Checkout> result;
    if (!listed.ok) {
        *error = QStringLiteral("Unable to list the repository's worktrees: %1").arg(listed.error);
        return result;
    }
    for (const auto& field : listed.output.split(QChar(u'\0'), Qt::SkipEmptyParts)) {
        if (field.startsWith(QLatin1String("worktree "))) {
            result.append({QDir::cleanPath(field.mid(9)), {}, {}});
        } else if (!result.isEmpty()) {
            auto& checkout = result.last();
            if (field.startsWith(QLatin1String("HEAD ")))
                checkout.head = field.mid(5);
            else if (field == "locked" || field.startsWith(QLatin1String("locked ")))
                checkout.keepReason = QStringLiteral("Git has locked this worktree.");
            else if (field == "prunable" || field.startsWith(QLatin1String("prunable ")))
                checkout.keepReason = QStringLiteral("The worktree's registration is stale.");
        }
    }
    if (result.isEmpty() || QFileInfo(result.first().path).canonicalFilePath() != repository) {
        *error = QStringLiteral("Select the repository's main checkout.");
        return {};
    }
    result.first().keepReason = QStringLiteral("Main checkout.");
    return result;
}

static QString checkWorktreeForRemoval(const QString& path, const bool keepIgnoredFiles) {
    const QFileInfo info(path);
    if (!info.isDir() || QDir::cleanPath(info.canonicalFilePath()) != path)
        return QStringLiteral("The worktree is missing or its path changed.");
    if (QFileInfo(QDir(path).filePath(QStringLiteral(".git"))).isDir())
        return QStringLiteral("%1 is a repository's main checkout, which is never removed.")
            .arg(path);
    const int timeoutMs = keepIgnoredFiles ? 5000 : 15000;
    QStringList statusArgs{
        "--no-optional-locks", "-c", "core.fsmonitor=false",  "status",
        "--porcelain=v1",      "-z", "--untracked-files=all", "--ignore-submodules=none"};
    if (keepIgnoredFiles)
        statusArgs.append("--ignored=matching");
    const auto status = git(path, statusArgs, timeoutMs);
    if (!status.ok)
        return QStringLiteral("The worktree could not be read: %1").arg(status.error);
    if (!status.output.isEmpty()) {
        const auto entries = status.output.split(QChar(u'\0'), Qt::SkipEmptyParts);
        if (std::ranges::any_of(entries, [](const auto& entry) { return entry.startsWith("!! "); }))
            return QStringLiteral("The worktree contains ignored files.");
        return QStringLiteral("The worktree has uncommitted or untracked changes (%1). Commit or "
                              "discard them, then remove it again.")
            .arg(entries.size() == 1 ? QStringLiteral("1 file")
                                     : QStringLiteral("%1 files").arg(entries.size()));
    }
    const auto index = git(path, {"ls-files", "-v", "-z"}, timeoutMs);
    if (!index.ok)
        return QStringLiteral("The worktree's index could not be checked: %1").arg(index.error);
    for (const auto& entry : index.output.split(QChar(u'\0'), Qt::SkipEmptyParts))
        if (entry.front().isLower() || entry.front() == QLatin1Char('S'))
            return QStringLiteral("The index hides changes to some files.");
    const auto unpushed = git(
        path, {"--no-optional-locks", "rev-list", "--count", "HEAD", "--not", "--remotes", "--"},
        timeoutMs);
    bool countValid = false;
    const auto commits = unpushed.output.trimmed().toLongLong(&countValid);
    if (!unpushed.ok || !countValid)
        return QStringLiteral("Its commits could not be compared with the remote branches: %1")
            .arg(unpushed.error);
    if (commits > 0)
        return QStringLiteral("The worktree has %1 on no remote branch. Push them, then remove it "
                              "again.")
            .arg(commits == 1 ? QStringLiteral("1 commit")
                              : QStringLiteral("%1 commits").arg(commits));
    return {};
}

QString worktreeRemovalRefusal(const QString& path) {
    return checkWorktreeForRemoval(path, /*keepIgnoredFiles=*/true);
}

QString removeCheckedWorktree(const QString& repository, const Checkout& checkout) {
    QString error;
    const auto current = repositoryCheckouts(repository, &error);
    if (!error.isEmpty())
        return error;
    const auto found = std::find_if(current.cbegin(), current.cend(),
                                    [&](const auto& item) { return item.path == checkout.path; });
    if (found == current.cend() || found->head != checkout.head)
        return QStringLiteral("The worktree changed after it was reviewed.");
    if (!found->keepReason.isEmpty())
        return found->keepReason;
    if (const auto refusal = worktreeRemovalRefusal(checkout.path); !refusal.isEmpty())
        return refusal;
    const auto removed =
        git(repository, {"-c", "core.fsmonitor=false", "worktree", "remove", "--", checkout.path},
            120000);
    return removed.ok ? QString{}
                      : QStringLiteral("git worktree remove failed: %1").arg(removed.error);
}

QString pruneWorktrees(const QString& repository) {
    const auto pruned = git(repository, {"worktree", "prune"}, 5000);
    if (!pruned.ok)
        return QStringLiteral("The worktree was removed, but git worktree prune failed: %1")
            .arg(pruned.error);
    return {};
}

QString removeWorktree(const QString& repository, const QString& worktree) {
    const QFileInfo info(worktree);
    const QString path = info.canonicalFilePath();
    if (path.isEmpty() || info.isSymLink())
        return QStringLiteral("The worktree is missing or its path changed.");
    // The dedicated team cleanup also removes ignored build files. Repository removal keeps them.
    if (const auto refusal = checkWorktreeForRemoval(path, /*keepIgnoredFiles=*/false);
        !refusal.isEmpty())
        return refusal;
    // An absolute path never reads as an option.
    const GitAnswer removed =
        git(repository, {QStringLiteral("worktree"), QStringLiteral("remove"), path}, 120000);
    if (!removed.ok)
        return QStringLiteral("git worktree remove failed: %1").arg(removed.error);
    return pruneWorktrees(repository);
}

void removeInBackground(QThreadPool& pool, QObject* receiver, const QString& repository,
                        const QString& worktree, std::function<void(const QString&)> done) {
    pool.start([receiver = QPointer<QObject>(receiver), repository, worktree,
                done = std::move(done)]() mutable {
        QString error = removeWorktree(repository, worktree);
        if (!receiver)
            return;
        QMetaObject::invokeMethod(
            receiver.data(), [done = std::move(done), error = std::move(error)] { done(error); },
            Qt::QueuedConnection);
    });
}

} // namespace ketplus::daemon::team_git
