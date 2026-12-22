#pragma once

#include <QJsonObject>
#include <QStringList>

namespace faifocode::daemon {

// How long one command may run.
inline constexpr int ownerWorkspaceGitTimeoutMs = 15'000;

QJsonObject runOwnerWorkspaceGit(const QStringList& registered, const QJsonObject& request);

// True for a command that changes the index or the history: stage, unstage and commit.
[[nodiscard]] bool changesOwnerWorkspace(const QJsonObject& request);

} // namespace faifocode::daemon
