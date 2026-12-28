// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QHash>
#include <QJsonObject>

namespace faifocode::daemon::teams {
struct Team;

namespace planning_view {

inline const auto capability = QStringLiteral("teams.planning_view/1");

[[nodiscard]] bool isRead(const QString& command);
[[nodiscard]] QJsonObject read(const Team* team, const QString& command,
                               const QJsonObject& request);
[[nodiscard]] QJsonValue summary(const Team& team);
[[nodiscard]] QHash<QString, qint64> taskRounds(const Team& team);

} // namespace planning_view
} // namespace faifocode::daemon::teams
