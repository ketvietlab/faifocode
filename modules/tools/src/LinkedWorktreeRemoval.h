#pragma once

#include <QString>

namespace faifocode::git {

// Whether a removal keeps a checkout with ignored files (a build directory). The desktop and the
// repository removal keep them; a team's own task cleanup removes them with the checkout.
enum class IgnoredFiles { Keep, Remove };

// A linked checkout and its Git registration must still name each other.
[[nodiscard]] QString linkedWorktreeIdentity(const QString& worktree);

// What would be lost by removing the checkout at `worktree` (a canonical path): uncommitted,
// untracked or, with IgnoredFiles::Keep, ignored files; files the index hides from change
// detection; commits on no remote branch; a process using it as its working directory. The
// refusal in words, or empty. Run off the UI or daemon event loop.
[[nodiscard]] QString linkedWorktreeRefusal(const QString& worktree, IgnoredFiles ignored);

// Refuses anything but an existing linked worktree registered in `repository`, then anything
// linkedWorktreeRefusal refuses, then a checkout whose identity is not `expectedIdentity` (when
// given). Runs `git worktree remove` without force and `git worktree prune`; a prune failure is
// logged, because the directory is already gone. Empty when the directory was removed.
[[nodiscard]] QString removeLinkedWorktree(const QString& repository, const QString& worktree,
                                           const QString& expectedIdentity = {},
                                           IgnoredFiles ignored = IgnoredFiles::Keep);

} // namespace faifocode::git
