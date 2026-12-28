// ADR 2026-12-28 (team refresh): what stays on the board when a round closes.
#pragma once

#include "teams/Team.h"

#include <QList>
#include <QString>

#include <utility>

namespace faifocode::daemon::teams::rounds {

// Why a task stays on the board: "open", "worktree", "decision", "spec_convergence" or
// "dependency"; empty when it moves to the round.
[[nodiscard]] QString stayReason(const Team& team, const Task& task);

// Whether an archived task still lists a folder somebody has to clean or protect.
[[nodiscard]] bool placesLeft(const Task& task);

// The board after a refresh: what stays, and what left it, both in board order.
struct Split final {
    Team next;
    QList<Task> tasks;
    QList<Decision> decisions;
    QList<std::pair<QString, QString>> stayingTasks; // id, reason
};
[[nodiscard]] Split split(const Team& team);

// The n of "T-n" or "D-n"; 0 when the id has another shape.
[[nodiscard]] qint64 number(const QString& id);

} // namespace faifocode::daemon::teams::rounds
