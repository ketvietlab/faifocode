#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

namespace faifocode::daemon::task_places {

struct Contents final {
    // Checkouts with a working tree, linked worktrees among them, and bare repositories.
    QStringList checkouts;
    QStringList bare;
    // Why it cannot be removed whole: something mounted at or in it, or a folder that cannot be
    // read.
    QString error;
};
// Reads the whole tree without following links.
[[nodiscard]] Contents contentsOf(const QString& folder);

// The first mount at or in `folder`, by Linux's /proc/self/mountinfo; empty when there is none.
// A folder of the same disk that is mounted a second time has the device number of its
// surroundings, so only this table tells.
[[nodiscard]] QString mountIn(const QByteArray& mountinfo, const QString& folder);

// What would be lost with the repository at `path` (in `folder`, which is to be removed): a
// change, a stash, a commit that is on no remote branch and not in `saved`, or a worktree
// elsewhere that needs it. Empty when nothing would. A mirror has no remote branches, so its
// origin is asked.
[[nodiscard]] QString repositoryRefusal(const QString& path, bool bare, const QString& folder,
                                        const QString& saved);
// Whether the checkout belongs to a repository outside `folder`.
[[nodiscard]] bool isLinkedOutside(const QString& path, const QString& folder);
// `git worktree remove` without force and without pruning anything else.
[[nodiscard]] QString removeLinked(const QString& path);

// Deletes the tree without following links or leaving its disk; nothing of it when something is
// mounted there. The error in words.
[[nodiscard]] QString deleteTree(const QString& folder);

} // namespace faifocode::daemon::task_places
