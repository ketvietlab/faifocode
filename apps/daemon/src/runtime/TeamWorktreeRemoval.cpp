// ADR 0114 §10: the size of a worktree and its removal, off the session runtime's event loop.
#include "runtime/TeamWorktreeRemoval.h"

#include "LinkedWorktreeRemoval.h"
#include "ProcessEnvironment.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QThreadPool>

#include <algorithm>
#include <memory>

#ifdef Q_OS_UNIX
#include <sys/stat.h>
#endif

namespace faifocode::daemon::team_git {
namespace {

struct GitAnswer final {
    bool ok{false};
    QString output;
    QString error;
};

GitAnswer git(const QString& directory, const QStringList& arguments, const int timeoutMs) {
    QProcess process;
    process.setWorkingDirectory(directory);
    auto environment = tool_locations::processEnvironment();
    for (const auto& key : environment.keys())
        if (key.startsWith(QLatin1String("GIT_")))
            environment.remove(key);
    process.setProcessEnvironment(environment);
    process.start(QStringLiteral("git"), arguments);
    if (!process.waitForFinished(timeoutMs)) {
        // Also false when git never ran, such as in a folder that is gone.
        if (process.error() == QProcess::FailedToStart)
            return {.ok = false,
                    .output = {},
                    .error =
                        QFileInfo(directory).isDir()
                            ? QStringLiteral("git could not be started.")
                            : QStringLiteral("the folder %1 is not available.").arg(directory)};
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

namespace {

// A team's cleanup and a repository removal run on different pools. `git worktree remove` and
// `git worktree prune` of one repository must not overlap; those of different ones may.
class RemovalLock final {
  public:
    explicit RemovalLock(const QString& repository) {
        static QMutex guard;
        static QHash<QString, std::shared_ptr<QMutex>> locks;
        const auto canonical = QFileInfo(repository).canonicalFilePath();
        {
            const QMutexLocker locker(&guard);
            auto& lock = locks[canonical.isEmpty() ? repository : canonical];
            if (!lock)
                lock = std::make_shared<QMutex>();
            lock_ = lock;
        }
        lock_->lock();
    }
    ~RemovalLock() { lock_->unlock(); }
    Q_DISABLE_COPY_MOVE(RemovalLock)

  private:
    std::shared_ptr<QMutex> lock_;
};

QString worktreeRemovalRefusal(const QString& path,
                               const faifocode::git::ProcessFolders& processes) {
    const QFileInfo info(path);
    if (!info.isDir() || QDir::cleanPath(info.canonicalFilePath()) != path)
        return QStringLiteral("The worktree is missing or its path changed.");
    if (QFileInfo(QDir(path).filePath(QStringLiteral(".git"))).isDir())
        return QStringLiteral("%1 is a repository's main checkout, which is never removed.")
            .arg(path);
    return faifocode::git::linkedWorktreeRefusal(path, faifocode::git::IgnoredFiles::Keep,
                                                 processes);
}

} // namespace

void checkWorktreeRemovals(QList<Checkout>& checkouts) {
    if (std::ranges::none_of(checkouts,
                             [](const auto& checkout) { return checkout.keepReason.isEmpty(); }))
        return;
    const auto processes = faifocode::git::processFolders();
    // Each check waits on git, so a few at once finish a repository with many worktrees sooner.
    QThreadPool checks;
    checks.setMaxThreadCount(4);
    for (auto& checkout : checkouts)
        if (checkout.keepReason.isEmpty())
            checks.start([&checkout, &processes] {
                checkout.keepReason = worktreeRemovalRefusal(checkout.path, processes);
            });
    checks.waitForDone();
}

QString removeCheckedWorktree(const QString& repository, const Checkout& checkout) {
    const RemovalLock lock(repository);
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
    // Repository removal keeps ignored files.
    return faifocode::git::removeLinkedWorktree(repository, checkout.path);
}

QString pruneWorktrees(const QString& repository) {
    const RemovalLock lock(repository);
    const auto pruned = git(repository, {"worktree", "prune"}, 5000);
    if (!pruned.ok)
        return QStringLiteral("The worktree was removed, but git worktree prune failed: %1")
            .arg(pruned.error);
    return {};
}

QString removeWorktree(const QString& repository, const QString& worktree, const QString& identity,
                       const faifocode::git::VerifiedMergedHead& merged) {
    const QFileInfo info(worktree);
    if (info.canonicalFilePath().isEmpty() || info.isSymLink())
        return QStringLiteral("The worktree is missing or its path changed.");
    // The dedicated team cleanup also removes ignored build files. Repository removal keeps them.
    return faifocode::git::removeLinkedWorktree(repository, worktree, identity,
                                                faifocode::git::IgnoredFiles::Remove, merged);
}

void removeInBackground(QThreadPool& pool, QObject* receiver, const QString& repository,
                        const QString& worktree, std::function<void(const QString&)> done,
                        const QString& identity, const faifocode::git::VerifiedMergedHead& merged,
                        bool reconcileMissing) {
    pool.start([receiver = QPointer<QObject>(receiver), repository, worktree, identity, merged,
                reconcileMissing, done = std::move(done)]() mutable {
        QString error;
        {
            const RemovalLock lock(repository);
            error = reconcileMissing ? faifocode::git::reconcileMissingLinkedWorktree(
                                           repository, worktree, identity, merged)
                                     : removeWorktree(repository, worktree, identity, merged);
        }
        if (!receiver)
            return;
        QMetaObject::invokeMethod(
            receiver.data(), [done = std::move(done), error = std::move(error)] { done(error); },
            Qt::QueuedConnection);
    });
}

} // namespace faifocode::daemon::team_git
