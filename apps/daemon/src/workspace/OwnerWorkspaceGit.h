#pragma once

#include <QJsonObject>
#include <QStringList>

namespace faifocode::daemon {

QJsonObject runOwnerWorkspaceGit(const QStringList& registered, const QJsonObject& request);

} // namespace faifocode::daemon
