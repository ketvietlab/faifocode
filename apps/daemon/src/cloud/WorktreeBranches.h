#pragma once

#include <QDeadlineTimer>
#include <QString>
#include <QStringList>

#include <functional>

namespace faifocode::daemon {

/// Every checkout of a repository that still exists: the main one first, then each linked
/// worktree Git lists under `.git/worktrees`, in name order.
QStringList repositoryCheckouts(const QString& repository);

/// The branch a checkout has out (`feat/x`), or empty when its HEAD is detached.
QString checkoutBranch(const QString& worktree);

struct RepositoryBranches {
    /// As Git writes them: `develop`, and `origin/develop` for a remote-tracking branch.
    QStringList local;
    QStringList remote;
    bool ok{false};
};

/// A repository's local and remote-tracking branches, read with `git for-each-ref` and no
/// fetch. Blocks for up to 10 s, or until `answerBy` if that is sooner, and reads at most 1 MiB,
/// so it runs off the main thread.
RepositoryBranches
readRepositoryBranches(const QString& repository,
                       QDeadlineTimer answerBy = QDeadlineTimer(QDeadlineTimer::Forever));

/// Whether Git would take `name` for a new branch: the rules of
/// `git check-ref-format --branch`, checked without running Git.
bool validNewBranchName(const QString& name);

/// Where the desktop puts a new worktree: beside the main checkout, named
/// <repository>-<branch> with slashes turned into dashes.
QString newWorktreePath(const QString& repository, const QString& branch);

/// What `git worktree add` may take: 30 s, and the time to start and stop it.
inline constexpr int worktreeAdditionMs = 34'000;

/// How long the new worktree's base may take to be recorded: 5 s, or what is left before
/// `answerBy` after the time to start and stop Git. 0 leaves it unrecorded; the worktree's setup
/// is then read from the default branch.
int baseRecordMilliseconds(QDeadlineTimer answerBy);

struct AddedWorktree {
    QString path;
    /// Empty on success; otherwise `branch_exists`, `worktree_exists`, `invalid_branch_name`,
    /// `base_branch_not_found`, `worktree_create_failed` or `git_expired`.
    QString errorCode;
    QString message;
};

/// Cuts `branch` from `base` (a name `readRepositoryBranches` lists) into a new worktree at
/// `newWorktreePath`, as the desktop's New conversation dialog does. Blocks for up to 30 s,
/// so it runs off the main thread.
AddedWorktree addWorktree(const QString& repository, const QString& branch, const QString& base);

/// The same for the machine's owner, who also picks a base by its full name: a listed
/// `refs/heads/...` or `refs/remotes/...`, or `HEAD` for the commit `checkout` has out.
/// Git starts only while `worktreeAdditionMs` is left before `answerBy`, so it is never still
/// running after that. Otherwise nothing is created and the error is `git_expired`. Recording the
/// base takes no longer than `answerBy` either. `baseRead` is called once later commits on the
/// base can no longer reach the new worktree. It is not called when Git has to be given the branch
/// by name, because `branch.autoSetupMerge` makes the new branch track it.
AddedWorktree addWorktreeFromRef(const QString& repository, const QString& checkout,
                                 const QString& branch, const QString& ref,
                                 QDeadlineTimer answerBy = QDeadlineTimer(QDeadlineTimer::Forever),
                                 const std::function<void()>& baseRead = {});

} // namespace faifocode::daemon
