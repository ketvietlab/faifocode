#include "runtime/TeamGit.h"

#include "cloud/WorktreeBranches.h"
#include "cloud/WorktreeRepositories.h"

#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>

namespace ketplus::daemon::team_git {
namespace {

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
        return QStringLiteral("Git could not check for changes in %1.").arg(worktree);
    if (!status->isEmpty())
        return QStringLiteral("Commit or set aside the uncommitted changes in %1.").arg(worktree);
    const auto unpublished = output(worktree, {"rev-list", "-1", "HEAD", "--not", "--remotes"});
    if (!unpublished)
        return QStringLiteral("Git could not check for unpushed commits in %1.").arg(worktree);
    if (!unpublished->isEmpty())
        return QStringLiteral("Push the unpublished commits in %1 before switching.").arg(worktree);
    return {};
}

bool hasCommit(const QString& repository, const QString& ref) {
    return output(repository,
                  {"rev-parse", "--verify", "--quiet", "--end-of-options", ref + "^{commit}"})
        .has_value();
}

} // namespace

LeaderCheckout prepareLeaderCheckout(const QString& repository, const QString& branch,
                                     const QString& current, bool busy) {
    const QString branchRef = QStringLiteral("refs/heads/") + branch;
    const QString currentRoot = QFileInfo(current).canonicalFilePath();
    // The usual admission keeps the current checkout. Read its live metadata without
    // starting Git processes on the daemon thread.
    if (!currentRoot.isEmpty() && checkoutBranch(currentRoot) == branch) {
        const QString common = worktreeCommonDirectory(currentRoot);
        if (!common.isEmpty() && common == worktreeCommonDirectory(repository))
            return {.worktree = currentRoot};
    }

    if (busy)
        return {.error = QStringLiteral("Wait for the leader's active turn or background tasks.")};
    if (!currentRoot.isEmpty()) {
        if (const QString reason = leaveRefusal(currentRoot); !reason.isEmpty())
            return {.error = reason};
    }

    const QString checkedOut = existingCheckout(repository, branchRef);
    if (!checkedOut.isEmpty())
        return {.worktree = checkedOut};

    const QString remote = QStringLiteral("origin/") + branch;
    const bool local = hasCommit(repository, branchRef);
    if (!local && !hasCommit(repository, QStringLiteral("refs/remotes/") + remote))
        return {.error = QStringLiteral("Git branch %1 is missing in %2.").arg(branch, repository)};

    // Keep the other conversations' checkout and branch. Reuse this new linked checkout on
    // subsequent turns (or for another team using the same integration branch).
    QTemporaryDir target(repository + QStringLiteral("-integration-XXXXXX"));
    if (!target.isValid())
        return {.error =
                    QStringLiteral("Could not make a checkout folder beside %1.").arg(repository)};
    target.setAutoRemove(false);
    QStringList args{"worktree", "add"};
    if (!local)
        args << "--track" << "-b" << branch;
    args << "--" << target.path() << (local ? branch : remote);
    if (!output(repository, args)) {
        // Remove only the empty directory we made. Leave any files Git wrote for inspection.
        QDir().rmdir(target.path());
        const QString registered = existingCheckout(repository, branchRef);
        if (!registered.isEmpty())
            return {.worktree = registered};
        return {
            .error =
                QStringLiteral("Git could not check out %1 beside %2.").arg(branch, repository)};
    }
    return {.worktree = QFileInfo(target.path()).canonicalFilePath()};
}

} // namespace ketplus::daemon::team_git
