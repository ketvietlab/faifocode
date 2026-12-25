#pragma once

#include "FolderProcesses.h"

#include <QString>

#include <functional>

namespace faifocode::git {

// Whether a removal keeps a checkout with ignored files (a build directory). The desktop and the
// repository removal keep them; a team's own task cleanup removes them with the checkout.
enum class IgnoredFiles { Keep, Remove };

// Trusted only from independently verified PR completion. The branch must still retain this
// exact source head when the remote source ref has disappeared after a squash or rebase.
struct VerifiedMergedHead final {
    QString branch;
    QString commit;
    std::function<bool(const QString&)> matchesOrigin;
};

// A linked checkout and its Git registration must still name each other.
[[nodiscard]] QString linkedWorktreeIdentity(const QString& worktree);

// What would be lost by removing the checkout at `worktree` (a canonical path): uncommitted,
// untracked or, with IgnoredFiles::Keep, ignored files; files the index hides from change
// detection; commits on no remote branch; one of `processes` working in it. The
// refusal in words, or empty. Run off the UI or daemon event loop.
[[nodiscard]] QString linkedWorktreeRefusal(const QString& worktree, IgnoredFiles ignored,
                                            const ProcessFolders& processes);

// The processes whose working directory is in the checkout, as "name (PID n)", up to three and how
// many more; never their arguments. Empty when there are none, when they could not be read, and
// always on Windows. Run off the UI or daemon event loop.
[[nodiscard]] QString linkedWorktreeProcesses(const QString& worktree);

// Whether a removal may discard what linkedWorktreeRefusal would keep: uncommitted, untracked
// and ignored files and unpushed commits. Only the user's explicit choice discards them.
enum class LocalChanges { Keep, Discard };

// Refuses anything but an existing linked worktree registered in `repository`, then anything
// linkedWorktreeRefusal refuses (unless `changes` is Discard), then a checkout whose identity is
// not `expectedIdentity` (when given), then a process using it, then another folder or disk mounted
// in it (discarding or not; not checked on Windows). Runs `git worktree remove`
// (with --force when discarding) and `git worktree prune`; a prune failure is logged, because
// the directory is already gone. Empty when the directory was removed. A main checkout is never
// removed, discarding or not.
[[nodiscard]] QString removeLinkedWorktree(const QString& repository, const QString& worktree,
                                           const QString& expectedIdentity = {},
                                           IgnoredFiles ignored = IgnoredFiles::Keep,
                                           const VerifiedMergedHead& merged = {},
                                           LocalChanges changes = LocalChanges::Keep);

// After a verified removal was dispatched, reconcile an absent checkout without pruning other
// registrations. A remaining registration must match the original worktree, branch and head.
[[nodiscard]] QString reconcileMissingLinkedWorktree(const QString& repository,
                                                     const QString& worktree,
                                                     const QString& expectedIdentity,
                                                     const VerifiedMergedHead& merged);

} // namespace faifocode::git
