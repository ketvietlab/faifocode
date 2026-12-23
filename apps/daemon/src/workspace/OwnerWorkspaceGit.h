#pragma once

#include <QJsonObject>
#include <QStringList>

namespace faifocode::daemon {

/// `git.run`: one approved Git command in the registered checkout `path`. A status reply also
/// carries a `# faifocode.revision <revision> <path>` header for each entry `git.discard` takes.
QJsonObject runOwnerWorkspaceGit(const QStringList& registered, const QJsonObject& request);

/// `git.discard`: drops the working tree change of `file`, a path relative to the checkout `path`,
/// while it is still at `revision`. A tracked file returns to its staged text; a new one moves to
/// this machine's Trash.
QJsonObject discardOwnerWorkspaceChange(const QStringList& registered, const QJsonObject& request);

} // namespace faifocode::daemon
