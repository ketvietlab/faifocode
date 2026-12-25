#pragma once

#include "workspace/OwnerTrash.h"

#include <QDeadlineTimer>
#include <QJsonObject>
#include <QStringList>

namespace faifocode::daemon {

// How long one command may run.
inline constexpr int ownerWorkspaceGitTimeoutMs = 15'000;
// A change (stage, unstage, commit, discard) starts only with this much time left. Stopping one
// halfway can leave Git's index lock behind.
inline constexpr int ownerWorkspaceGitChangeMs = 5'000;

/// `git.run`: one approved Git command in the registered checkout `path`. A status reply also
/// carries a `# faifocode.revision <revision> <path>` header for each entry `git.discard` takes.
/// Git is stopped at `answerBy`, or when the command's own time is up if that is sooner. A change
/// that is answered with `git_expired` has not run.
QJsonObject runOwnerWorkspaceGit(const QStringList& registered, const QJsonObject& request,
                                 QDeadlineTimer answerBy = QDeadlineTimer(QDeadlineTimer::Forever));

// True for a command that changes the index or the history: stage, unstage and commit.
[[nodiscard]] bool changesOwnerWorkspace(const QJsonObject& request);

/// `git.discard`: drops the working tree change of `file`, a path relative to the checkout `path`,
/// while it is still at `revision`. A tracked file returns to its staged text; a new one moves to
/// this machine's Trash. `answerBy` is as for `git.run`; a new file whose copy to the Trash takes
/// longer than that stays where it was. `moveToTrash` is replaced in tests only.
QJsonObject
discardOwnerWorkspaceChange(const QStringList& registered, const QJsonObject& request,
                            QDeadlineTimer answerBy = QDeadlineTimer(QDeadlineTimer::Forever),
                            const FileToTrash& moveToTrash = moveFileToTrash);

} // namespace faifocode::daemon
