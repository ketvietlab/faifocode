// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QJsonObject>

namespace faifocode::daemon::teams {
struct Task;
struct Team;

[[nodiscard]] QJsonObject sddTaskShape(const Task& task);
[[nodiscard]] QJsonObject sddSourceManifest(const QJsonObject& link);
bool refreshSddConvergence(Team& team);
} // namespace faifocode::daemon::teams
