#pragma once

#include "teams/TeamRules.h"

#include <QJsonValue>
#include <QString>

#include <optional>

namespace faifocode::daemon {
struct AgentMessageRecord;
struct TeamUpdateRecord;
} // namespace faifocode::daemon

// How long what can wait is held for a team's leader, so that it reaches the leader in one turn
// instead of one turn each (ADR 2026-12-30). Settings → Teams keeps the values of every team;
// a team may have its own.
namespace faifocode::daemon::teams::leader_updates {

// A kind of update: one the leader is woken for at once, one that may wait for the routine hold,
// and one that only informs it.
enum class Class { Now, Routine, Info };

// Without a hold, what can wait still waits this long for what the same step writes next.
inline constexpr qint64 settleMs = 3'000;

// `leader_updates` of team.update and team.settings.update: every field, no other. A hold is 0
// (off) or whole minutes up to LeaderHolds::maximumSeconds; that of replies may be 30 seconds.
[[nodiscard]] std::optional<TeamError> read(const QJsonValue& value, LeaderHolds* holds);
[[nodiscard]] QJsonObject toJson(const LeaderHolds& holds);
// A team's own holds in its document: null when it follows Settings. Values that are not valid
// (a journal written by hand) count as none.
[[nodiscard]] QJsonValue stored(const std::optional<LeaderHolds>& holds);
[[nodiscard]] std::optional<LeaderHolds> fromStored(const QJsonValue& value);

[[nodiscard]] Class classOf(const Team& team, const TeamUpdateRecord& update);
// How long an update waits from when it was written, in milliseconds.
[[nodiscard]] qint64 delayMs(const TeamUpdateRecord& update, Class kind, const LeaderHolds& holds);
// How long a message a member sent the leader waits from when it was sent: 0 for an urgent one,
// one that needs a reply, and any that is not between a member and its leader.
[[nodiscard]] qint64 delayMs(const Team& team, const AgentMessageRecord& message,
                             const LeaderHolds& holds);
// What is left at `nowMs` of `delay` since `sinceMs`; never more than `delay`, so a clock that
// was set back does not keep anything longer.
[[nodiscard]] qint64 leftMs(qint64 sinceMs, qint64 delay, qint64 nowMs);

} // namespace faifocode::daemon::teams::leader_updates
