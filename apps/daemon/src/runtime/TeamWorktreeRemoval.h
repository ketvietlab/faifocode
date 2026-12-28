#pragma once

#include "LinkedWorktreeRemoval.h"

// ADR 0114 §10: what the team page's removal of a done task's worktree asks of the disk and git.
// Free functions, so the session runtime runs them off its event loop and tests run them on a
// real repository.
#include <QList>
#include <QString>
#include <QtGlobal>

#include <functional>

class QObject;
class QThreadPool;

namespace faifocode::daemon::team_git {

struct Checkout {
    QString path;
    QString head;
    QString keepReason;
};

// Uses Git's NUL-delimited registry. The first checkout is always kept.
[[nodiscard]] QList<Checkout> repositoryCheckouts(const QString& repository, QString* error);
// Fills keepReason for each checkout without one. Checks several checkouts at a time and reads
// the processes once for all of them; removeCheckedWorktree reads them again before it deletes.
void checkWorktreeRemovals(QList<Checkout>& checkouts);
[[nodiscard]] QString removeCheckedWorktree(const QString& repository, const Checkout& checkout);
[[nodiscard]] QString pruneWorktrees(const QString& repository);

// The bytes the folder takes on disk, without following links out of it.
[[nodiscard]] qint64 sizeOnDisk(const QString& folder);
// Checks and removes an unused, clean and pushed linked checkout of a team task. Ignored files
// (build output) go with it.
// The error in words, or empty once Git removes the directory.
[[nodiscard]] QString removeWorktree(const QString& repository, const QString& worktree,
                                     const QString& identity = {},
                                     const faifocode::git::VerifiedMergedHead& merged = {});
// T-23: removeWorktree on a thread of `pool`, so deleting several gigabytes holds no event
// loop; `done` is called with its answer on the thread `receiver` lives on, and not at all
// once `receiver` is gone.
void removeInBackground(QThreadPool& pool, QObject* receiver, const QString& repository,
                        const QString& worktree, std::function<void(const QString&)> done,
                        const QString& identity = {},
                        const faifocode::git::VerifiedMergedHead& merged = {},
                        bool reconcileMissing = false);

// T-69: what deleting a team's worktree would lose, as the delete dialog lists it.
struct WorktreeFacts {
    QString branch; // empty: detached
    int uncommitted{0};
    int unpushed{0};
    qint64 sizeBytes{0};
    QString blocked; // why it cannot be deleted now, or empty
    QString mark;    // changes with HEAD, the status and the changed files
};

// Reads the linked checkout at `worktree` (canonical) of `repository`. What cannot be read blocks
// it. `processes` is null for a folder the team's own conversations stand in: their processes end
// before the removal, which looks again. Run off the event loop.
[[nodiscard]] WorktreeFacts readWorktree(const QString& repository, const QString& worktree,
                                         const faifocode::git::ProcessFolders* processes);
// Removes the checkout the user ticked, if it still is what `mark` says they saw; uncommitted
// files and unpushed commits go only then. The branch stays. The error in words, or empty.
[[nodiscard]] QString removeMarkedWorktree(const QString& repository, const QString& worktree,
                                           const QString& mark);
void removeMarkedInBackground(QThreadPool& pool, QObject* receiver, const QString& repository,
                              const QString& worktree, const QString& mark,
                              std::function<void(const QString&)> done);

} // namespace faifocode::daemon::team_git
