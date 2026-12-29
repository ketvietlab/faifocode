// ADR 2026-12-29: where the handover of a team leader to a new native context stands. The
// record is Team::leaderHandover: "state", "source", "session_id", "turn" (the turn that
// writes the note), "note", "error" and "requested_at".
#pragma once

#include <QJsonObject>
#include <QString>

namespace faifocode::daemon::teams::handover {

// Why a handover was asked for. A user's comes from the leader's menu.
inline const QString fromUser = QStringLiteral("user");
inline const QString fromTeamRefresh = QStringLiteral("team_refresh");
// A compaction left more than the team's handover limit.
inline const QString fromCompaction = QStringLiteral("compaction");
// A draft the user reads before a refresh (ADR 2026-12-29, refresh handover draft). While the
// record has this source and has not reached "deliver", the team is held.
inline const QString fromRefreshDraft = QStringLiteral("refresh_draft");

// Waits for the leader to be free.
inline const QString requested = QStringLiteral("requested");
// The leader's turn on its old context writes the note.
inline const QString writing = QStringLiteral("writing");
// A draft's turn ended, or the user wrote the note: waits for the user to refresh.
inline const QString drafted = QStringLiteral("drafted");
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
    return state == requested || state == writing || state == drafted || state == ready;
}

[[nodiscard]] inline bool isDraft(const QJsonObject& record) {
    return record.value(QLatin1String("source")).toString() == fromRefreshDraft &&
           record.value(QLatin1String("state")).toString() != deliver;
}

// What a held team answers; it stands on its own for a client that does not know drafts.
inline const QString heldMessage = QStringLiteral(
    "This team is on hold until its leader's handover is read. Refresh the team or discard the "
    "handover to continue.");

// What a client may see of a draft.
[[nodiscard]] inline QJsonObject draftView(const QJsonObject& record) {
    QJsonObject view;
    for (const char* key : {"draft_id", "state", "revision", "started_at", "written_by", "edited",
                            "error_code", "error"})
        if (const auto value = record.value(QLatin1String(key)); !value.isUndefined())
            view.insert(QLatin1String(key), value);
    return view;
}

} // namespace faifocode::daemon::teams::handover
