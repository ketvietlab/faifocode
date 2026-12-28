#pragma once

#include "storage/LocalJournal.h"
#include "teams/Team.h"

#include <QList>
#include <QString>

// The leader's digest (ADR 0114 §11, ADR 2026-12-21): what its turn reads of the team's updates.
namespace faifocode::daemon::teams::digest {

// T-9: what the leader's own session did needs nothing from it. The user's, a developer's, a
// reviewer's and the daemon's updates stay actionable, as does a former leader's after a
// handover: only the leader at the time of sending is skipped.
[[nodiscard]] bool needsLeader(const Team& team, const TeamUpdateRecord& update,
                               const QString& leaderSession);

// Every update since the last digest, grouped by task. What needs the leader, a verdict, a
// decision, a block and what concerns the whole team keep their own line; a task's routine
// updates (notes, checks, criteria marks, moves) become one line of counts with the newest
// note's start. Bounded in lines and UTF-8 bytes; the last line says how to read every update
// whole (team_status updates_before).
[[nodiscard]] QString text(const Team& team, const QList<TeamUpdateRecord>& updates,
                           const QString& leaderSession);

} // namespace faifocode::daemon::teams::digest
