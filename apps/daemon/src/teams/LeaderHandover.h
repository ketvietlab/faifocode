// ADR 2026-12-29: where the handover of a team leader to a new native context stands. The
// record is Team::leaderHandover: "state", "session_id", "turn" (the turn that writes the
// note), "note", "error" and "requested_at".
#pragma once

#include <QString>

namespace faifocode::daemon::teams::handover {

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
