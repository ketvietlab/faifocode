// ADR 0114 §10: the size of a worktree and its removal, off the session runtime's event loop.
#include "runtime/TeamWorktreeRemoval.h"

#include "LinkedWorktreeRemoval.h"
#include "ProcessEnvironment.h"
#include "runtime/WorktreeAddition.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QThreadPool>

#include <algorithm>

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

// What a changed file holds now: nothing when it is deleted or is a folder.
bool addContent(QCryptographicHash& mark, const QString& path) {
    const QFileInfo info(path);
    if (info.isSymLink()) {
        mark.addData(info.readSymLink().toUtf8() + '\0');
        return true;
    }
    if (!info.isFile())
        return true;
    QFile file(path);
    QCryptographicHash content(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !content.addData(&file))
        return false;
    mark.addData(content.result());
    return true;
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
    // What is checked here still holds when the worktree goes.
    const RepositoryWrite write(repository);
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
    const RepositoryWrite write(repository);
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
        const auto remove = [&] {
            // The checks and the removal are one step to the team's other Git, and to a
            // repository removal, which runs on another pool.
            const RepositoryWrite write(repository);
            return reconcileMissing ? faifocode::git::reconcileMissingLinkedWorktree(
                                          repository, worktree, identity, merged)
                                    : removeWorktree(repository, worktree, identity, merged);
        };
        QString error = remove();
        if (!receiver)
            return;
        QMetaObject::invokeMethod(
            receiver.data(), [done = std::move(done), error = std::move(error)] { done(error); },
            Qt::QueuedConnection);
    });
}

namespace {

// The registration of `worktree` in `repository`: why it cannot be removed, or empty.
QString registrationBlock(const QString& repository, const QString& worktree) {
    const auto listed = git(repository, {"worktree", "list", "--porcelain", "-z"}, 5000);
    if (!listed.ok)
        return QStringLiteral("The repository's worktrees could not be read: %1").arg(listed.error);
    bool main = true;
    bool found = false;
    for (const auto& field : listed.output.split(QChar(u'\0'), Qt::SkipEmptyParts)) {
        if (field.startsWith(QLatin1String("worktree "))) {
            if (found)
                break;
            found = QFileInfo(field.mid(9)).canonicalFilePath() == worktree;
            if (found && main)
                return QStringLiteral("It is the repository's main checkout.");
            main = false;
        } else if (found && (field == "locked" || field.startsWith(QLatin1String("locked ")))) {
            return QStringLiteral("Git has locked this worktree.");
        }
    }
    return found ? QString{} : QStringLiteral("It is not a worktree of this repository.");
}

} // namespace

WorktreeFacts readWorktree(const QString& repository, const QString& worktree,
                           const faifocode::git::ProcessFolders* processes) {
    WorktreeFacts facts;
    facts.sizeBytes = sizeOnDisk(worktree);
    const auto unreadable = [&facts](const QString& error) {
        facts.blocked = QStringLiteral("The worktree could not be read: %1").arg(error);
        return facts;
    };
    facts.blocked = registrationBlock(repository, worktree);
    if (!facts.blocked.isEmpty())
        return facts;
    const auto head = git(worktree, {"rev-parse", "HEAD"}, 5000);
    if (!head.ok)
        return unreadable(head.error);
    // Fails on a detached head, which has no branch.
    const auto branch = git(worktree, {"symbolic-ref", "--short", "-q", "HEAD"}, 5000);
    if (branch.ok)
        facts.branch = branch.output.trimmed();
    const auto status = git(worktree,
                            {"status", "--porcelain=v1", "-z", "--no-renames",
                             "--untracked-files=all", "--ignore-submodules=none"},
                            30000);
    if (!status.ok)
        return unreadable(status.error);
    const auto index = git(worktree, {"ls-files", "-v", "-s", "-z"}, 30000);
    if (!index.ok)
        return unreadable(index.error);
    const auto submodules = git(worktree, {"submodule", "status"}, 30000);
    if (!submodules.ok)
        return unreadable(submodules.error);
    const auto unpushed =
        git(worktree, {"rev-list", "--count", "HEAD", "--not", "--remotes", "--"}, 30000);
    bool counted = false;
    facts.unpushed = unpushed.output.trimmed().toInt(&counted);
    if (!unpushed.ok || !counted)
        return unreadable(unpushed.error);

    QCryptographicHash mark(QCryptographicHash::Sha256);
    mark.addData(head.output.toUtf8());
    mark.addData(facts.branch.toUtf8());
    // Ended with NUL, so that neither field runs into the next one.
    mark.addData(QByteArray::number(facts.unpushed) + '\0');
    // The staged blobs: a file staged anew leaves its status line as it was.
    mark.addData(index.output.toUtf8());
    bool nested = false;
    for (const auto& entry : status.output.split(QChar(u'\0'), Qt::SkipEmptyParts)) {
        ++facts.uncommitted;
        // Every untracked file is listed, so a folder here is a repository of its own, whose
        // history would go unseen.
        nested = nested || entry.endsWith(u'/');
        mark.addData(entry.toUtf8() + '\0');
        if (!addContent(mark, QDir(worktree).filePath(entry.mid(3))))
            return unreadable(QStringLiteral("%1 could not be read.").arg(entry.mid(3)));
    }
    facts.mark = QString::fromLatin1(mark.result().toHex());

    const auto entries = index.output.split(QChar(u'\0'), Qt::SkipEmptyParts);
    if (std::ranges::any_of(entries, [](const QString& entry) {
            return entry.front() == u'S' || entry.front().isLower();
        }))
        facts.blocked = QStringLiteral("Its index hides files from change detection.");
    const auto modules = submodules.output.split(u'\n', Qt::SkipEmptyParts);
    if (std::ranges::any_of(modules, [](const QString& line) { return !line.startsWith(u'-'); }))
        facts.blocked = QStringLiteral("It has a checked-out submodule.");
    if (nested)
        facts.blocked = QStringLiteral("It holds another repository.");
    if (facts.branch.isEmpty() && facts.unpushed > 0)
        facts.blocked = QStringLiteral("Its commits are on no branch and would be lost.");
    if (facts.blocked.isEmpty() && processes != nullptr) {
        const auto standing = faifocode::git::processesIn(worktree, *processes);
        if (!standing.checked)
            facts.blocked = QStringLiteral("The processes using it could not be checked.");
        else if (!standing.named.isEmpty())
            facts.blocked = QStringLiteral("In use by %1. Stop it to delete this folder.")
                                .arg(faifocode::git::namedProcesses(standing));
    }
    return facts;
}

QString removeMarkedWorktree(const QString& repository, const QString& worktree,
                             const QString& mark) {
    const RepositoryWrite write(repository);
    const QString identity = faifocode::git::linkedWorktreeIdentity(worktree);
    const auto facts = readWorktree(repository, worktree, nullptr);
    if (!facts.blocked.isEmpty())
        return facts.blocked;
    if (facts.mark != mark)
        return QStringLiteral("It changed after you opened the dialog.");
    const bool loses = facts.uncommitted > 0 || facts.unpushed > 0;
    return faifocode::git::removeLinkedWorktree(
        repository, worktree, identity, faifocode::git::IgnoredFiles::Remove, {},
        loses ? faifocode::git::LocalChanges::Discard : faifocode::git::LocalChanges::Keep);
}

void removeMarkedInBackground(QThreadPool& pool, QObject* receiver, const QString& repository,
                              const QString& worktree, const QString& mark,
                              std::function<void(const QString&)> done) {
    pool.start([receiver = QPointer<QObject>(receiver), repository, worktree, mark,
                done = std::move(done)]() mutable {
        QString error = removeMarkedWorktree(repository, worktree, mark);
        if (!receiver)
            return;
        QMetaObject::invokeMethod(
            receiver.data(), [done = std::move(done), error = std::move(error)] { done(error); },
            Qt::QueuedConnection);
    });
}

} // namespace faifocode::daemon::team_git
