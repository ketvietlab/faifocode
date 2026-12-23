#pragma once

#include <QString>
#include <QStringList>

namespace faifocode::daemon::task_places {

struct Contents final {
    // Checkouts with a working tree, linked worktrees among them, and bare repositories.
    QStringList checkouts;
    QStringList bare;
    // Why it cannot be removed whole: a disk mounted inside, or a folder that cannot be read.
    QString error;
};
// Reads the whole tree without following links.
[[nodiscard]] Contents contentsOf(const QString& folder);

// What would be lost with the repository at `path` (in `folder`, which is to be removed): a
// change, a stash, a commit that is on no remote branch and not in `saved`, or a worktree
// elsewhere that needs it. Empty when nothing would.
[[nodiscard]] QString repositoryRefusal(const QString& path, bool bare, const QString& folder,
                                        const QString& saved);
// Whether the checkout belongs to a repository outside `folder`.
[[nodiscard]] bool isLinkedOutside(const QString& path, const QString& folder);
// `git worktree remove` without force and without pruning anything else.
[[nodiscard]] QString removeLinked(const QString& path);

// Deletes the tree without following links or leaving its disk. The error in words.
[[nodiscard]] QString deleteTree(const QString& folder);

} // namespace faifocode::daemon::task_places
