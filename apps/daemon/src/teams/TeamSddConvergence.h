// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QJsonObject>

#include <functional>

namespace faifocode::daemon::teams {
struct Task;
struct Team;

[[nodiscard]] QJsonObject sddTaskShape(const Task& task);
[[nodiscard]] QJsonObject sddSourceManifest(const QJsonObject& link);
bool refreshSddConvergence(Team& team, const std::function<bool(const QString&)>& archived = {});
} // namespace faifocode::daemon::teams
