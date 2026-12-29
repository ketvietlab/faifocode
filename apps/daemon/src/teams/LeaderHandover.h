// ADR 2026-12-29: where the handover of a team leader to a new native context stands. The
// record is Team::leaderHandover: "state", "source", "session_id", "turn" (the turn that
// writes the note), "note", "error" and "requested_at".
#pragma once

#include <QString>

namespace faifocode::daemon::teams::handover {

// Why a handover was asked for. A user's comes from the leader's menu.
inline const QString fromUser = QStringLiteral("user");
inline const QString fromTeamRefresh = QStringLiteral("team_refresh");
// A compaction left more than the team's handover limit.
inline const QString fromCompaction = QStringLiteral("compaction");

// Waits for the leader to be free.
inline const QString requested = QStringLiteral("requested");
// The leader's turn on its old context writes the note.
inline const QString writing = QStringLiteral("writing");
// The turn ended with a note: the old thread is left.
inline const QString ready = QStringLiteral("ready");
// The note opens the next turn, on the new context.
inline const QString deliver = QStringLiteral("deliver");
// The old context was kept; "error" says why.
inline const QString failed = QStringLiteral("failed");

// The note is cut to this many bytes of UTF-8, between characters.
inline constexpr qsizetype maximumNoteBytes = 16 * 1024;

// A handover that has not left the old context yet.
[[nodiscard]] inline bool underWay(const QString& state) {
    return state == requested || state == writing || state == ready;
}

} // namespace faifocode::daemon::teams::handover
