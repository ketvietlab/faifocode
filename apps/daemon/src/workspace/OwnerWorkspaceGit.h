#pragma once

#include <QDeadlineTimer>
#include <QJsonObject>
#include <QStringList>

namespace faifocode::daemon {

// How long one command may run.
inline constexpr int ownerWorkspaceGitTimeoutMs = 15'000;
// A change (stage, unstage, commit) starts only with this much time left. Stopping one halfway
// can leave Git's index lock behind.
inline constexpr int ownerWorkspaceGitChangeMs = 5'000;

// Git is stopped at `answerBy`, or when the command's own time is up if that is sooner. A change
// that is answered with `git_expired` has not run.
QJsonObject runOwnerWorkspaceGit(const QStringList& registered, const QJsonObject& request,
                                 QDeadlineTimer answerBy = QDeadlineTimer(QDeadlineTimer::Forever));

// True for a command that changes the index or the history: stage, unstage and commit.
[[nodiscard]] bool changesOwnerWorkspace(const QJsonObject& request);

} // namespace faifocode::daemon
