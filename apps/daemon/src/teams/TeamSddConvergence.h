// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QJsonObject>

#include <functional>

namespace faifocode::daemon::teams {
struct Task;
struct Team;

[[nodiscard]] QJsonObject sddTaskShape(const Task& task);
// Whether a linked task still carries what the plan approved: its lane, dependencies, steps
// and criteria. Its title and description may change, and steps and criteria may follow.
[[nodiscard]] bool sddKeepsApprovedShape(const Task& task, const QJsonObject& approved);
[[nodiscard]] QJsonObject sddSourceManifest(const QJsonObject& link);
bool refreshSddConvergence(Team& team, const std::function<bool(const QString&)>& archived = {});
} // namespace faifocode::daemon::teams
