// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QHash>
#include <QJsonObject>

#include <functional>

namespace faifocode::daemon::teams {
struct Team;

namespace planning_view {

inline const auto capability = QStringLiteral("teams.planning_view/1");

// Empty means the task has no readable archived row.
using ArchivedState = std::function<QString(const QString&)>;

[[nodiscard]] bool isRead(const QString& command);
[[nodiscard]] QJsonObject read(const Team* team, const QString& command, const QJsonObject& request,
                               const ArchivedState& archivedState = {});
[[nodiscard]] QJsonValue summary(const Team& team, const ArchivedState& archivedState = {});
[[nodiscard]] QHash<QString, qint64> taskRounds(const Team& team,
                                                const ArchivedState& archivedState = {});
// The caller owns an existing live or archived task row.
[[nodiscard]] qint64 taskRound(const Team& team, const QString& taskId);

} // namespace planning_view
} // namespace faifocode::daemon::teams
