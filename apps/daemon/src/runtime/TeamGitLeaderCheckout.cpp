#include "runtime/TeamGit.h"

#include "cloud/WorktreeBranches.h"
#include "cloud/WorktreeRepositories.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

namespace ketplus::daemon::team_git {
namespace {

constexpr auto ownershipMarker = "ketplus-leader-checkout";

QString ownershipPath(const QString& worktree) {
    const QString git = worktreeGitDirectory(worktree);
    if (git.isEmpty() || !QFileInfo(QDir(git).filePath("commondir")).isFile())
        return {};
    return QDir(git).filePath(ownershipMarker);
}

QString existingCheckout(const QString& repository, const QString& branchRef) {
    const auto listed = output(repository, {"worktree", "list", "--porcelain", "-z"});
    if (!listed)
        return {};
    QString path;
    for (const QString& field : listed->split(u'\0')) {
        if (field.startsWith("worktree "))
            path = field.mid(9);
        else if (field == QStringLiteral("branch ") + branchRef && QFileInfo(path).isDir())
            return QFileInfo(path).canonicalFilePath();
    }
    return {};
}

QString leaveRefusal(const QString& worktree) {
    const auto status = output(worktree, {"status", "--porcelain", "--untracked-files=normal",
                                          "--ignore-submodules=none"});
    if (!status)
        return QStringLiteral("Git could not check for changes in %1.");
    if (!status->isEmpty())
        return QStringLiteral("Commit or set aside the uncommitted changes in %1.");
    const auto remotes = output(worktree, {"for-each-ref", "--count=1", "refs/remotes"});
    if (!remotes)
        return QStringLiteral("Git could not check for remote refs in %1.");
    if (remotes->isEmpty()) {
        // A local branch keeps its commits. A detached checkout may be the only ref to HEAD.
        if (!checkoutBranch(worktree).isEmpty())
            return {};
        const auto containing =
            output(worktree, {"for-each-ref", "--count=1", "--contains=HEAD", "refs"});
        if (containing && !containing->isEmpty())
            return {};
        return QStringLiteral("Keep the detached commit in %1 on a branch before switching.");
    }
    const auto unpublished = output(worktree, {"rev-list", "-1", "HEAD", "--not", "--remotes"});
    if (!unpublished)
        return QStringLiteral("Git could not check for unpushed commits in %1.");
    if (!unpublished->isEmpty())
        return QStringLiteral("Push the unpublished commits in %1 before switching.");
    return {};
}

LeaderCheckout checkoutFailure(const QString& message, const QString& path) {
    return {.error = message.arg(path), .notice = message.arg(QFileInfo(path).fileName())};
}

bool hasCommit(const QString& repository, const QString& ref) {
    return output(repository,
                  {"rev-parse", "--verify", "--quiet", "--end-of-options", ref + "^{commit}"})
        .has_value();
}

} // namespace

LeaderCheckout prepareLeaderCheckout(const QString& repository, const QString& branch,
                                     const QString& current) {
    const QString branchRef = QStringLiteral("refs/heads/") + branch;
    const QString currentRoot = QFileInfo(current).canonicalFilePath();
    const QString git = currentRoot.isEmpty() ? QString{} : worktreeGitDirectory(currentRoot);
    // The primary checkout belongs to the user. Selecting a linked checkout leaves it alone.
    // An existing linked checkout is the leader's execution scope and may contain their work.
    if (!git.isEmpty() && QFileInfo(QDir(git).filePath("commondir")).isFile()) {
        if (const QString reason = leaveRefusal(currentRoot); !reason.isEmpty())
            return checkoutFailure(reason, currentRoot);
    }

    const QString checkedOut = existingCheckout(repository, branchRef);
    if (!checkedOut.isEmpty())
        return {.worktree = checkedOut};

    const QString remote = QStringLiteral("origin/") + branch;
    const bool local = hasCommit(repository, branchRef);
    if (!local && !hasCommit(repository, QStringLiteral("refs/remotes/") + remote))
        return checkoutFailure(QStringLiteral("Git could not find the branch in %1."), repository);

    // Keep the other conversations' checkout and branch. Reuse this new linked checkout on
    // subsequent turns (or for another team using the same integration branch).
    QTemporaryDir target(repository + QStringLiteral("-integration-XXXXXX"));
    if (!target.isValid())
        return checkoutFailure(QStringLiteral("Could not make a checkout folder beside %1."),
                               repository);
    target.setAutoRemove(false);
    QStringList args{"worktree", "add"};
    if (!local)
        args << "--track" << "-b" << branch;
    args << "--" << target.path() << (local ? branch : remote);
    if (!output(repository, args)) {
        const QString registered = existingCheckout(repository, branchRef);
        if (!registered.isEmpty() && registered != QFileInfo(target.path()).canonicalFilePath()) {
            QDir().rmdir(target.path());
            return {.worktree = registered};
        }
        // A timed-out Git may have registered the checkout. Let Git remove it if clean;
        // otherwise keep the path in the refusal so the user can inspect it.
        if (!registered.isEmpty())
            (void)output(repository, {"worktree", "remove", "--", registered});
        QDir().rmdir(target.path());
        return checkoutFailure(QStringLiteral("Git could not prepare the checkout in %1."),
                               target.path());
    }
    const QString path = QFileInfo(target.path()).canonicalFilePath();
    const QString marker = ownershipPath(path);
    if (!marker.isEmpty()) {
        QFile owned(marker);
        // With no marker the checkout remains usable and is left on disk.
        (void)owned.open(QIODevice::WriteOnly | QIODevice::NewOnly);
    }
    return {.worktree = path, .created = true};
}

void removeUnusedLeaderCheckout(const QString& worktree) {
    const QString marker = ownershipPath(worktree);
    if (marker.isEmpty() || !QFileInfo(marker).isFile() || !leaveRefusal(worktree).isEmpty())
        return;
    const QString repository = repositoryOf(worktree);
    if (!repository.isEmpty())
        (void)output(repository, {"worktree", "remove", "--", worktree});
}

} // namespace ketplus::daemon::team_git
