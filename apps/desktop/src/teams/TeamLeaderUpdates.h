#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QString>

class QWidget;

namespace faifo {
class Dialog;
} // namespace faifo

namespace faifocode {

class TeamDirectory;

// Whether the team's engine holds updates for its leader (ADR 2026-12-30).
[[nodiscard]] bool holdsLeaderUpdates(const QJsonObject& team);
// The menu entry's description: the team's own values, or that it follows Settings.
[[nodiscard]] QString leaderUpdatesSummary(const QJsonObject& team);

// `leader_waiting` of a team: what an idle leader's next turn is held for, so that a quiet leader
// is not taken for a stuck one. The chat, the team page and the sidebar say it.
struct LeaderGathering final {
    int count{0}; // 0 when nothing is held
    QDateTime dueAt;

    // "Gathering 3 updates".
    [[nodiscard]] QString title() const;
    // "next turn at 10:32"; empty when the engine's clock does not agree with this one.
    [[nodiscard]] QString nextTurn() const;
    [[nodiscard]] QString explanation() const;
};
[[nodiscard]] LeaderGathering leaderGathering(const QJsonObject& team);

// "Leader updates…" of a team: the values from Settings, or its own.
faifo::Dialog* teamLeaderUpdates(QWidget* anchor, TeamDirectory* teams, const QJsonObject& team);

} // namespace faifocode
