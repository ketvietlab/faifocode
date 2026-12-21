#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

namespace faifocode::daemon::agent_mcp {

// ADR 0114: the team_* tools, listed only for a member of a team.
[[nodiscard]] QJsonArray teamTools();
// ADR 2026-12-21: `tool` as a member of `role` can use it: without the fields the daemon refuses
// from that role. The daemon still checks each call; this only saves the reader their text.
[[nodiscard]] QJsonObject forRole(QJsonObject tool, const QString& role);
// The daemon operation of a team tool, or empty when `tool` is not one.
[[nodiscard]] QString teamOperationFor(const QString& tool);

} // namespace faifocode::daemon::agent_mcp
