#pragma once

#include <QStringView>

#include <algorithm>
#include <array>

namespace faifocode::daemon::read_marker {

// The daemon's own bookkeeping about a conversation. A read conversation stays read when one of
// these is recorded, because none of them is something the user has yet to read. Every other
// event leaves the conversation unread: an end of a turn, a failure, a question, an approval, a
// message from another agent, and any type added later. Add a type here only when a client that
// never shows it to the user loses nothing.
inline constexpr std::array bookkeeping{
    QStringView(u"session.renamed"), QStringView(u"tasks.changed"),
    QStringView(u"usage.context"),   QStringView(u"usage.limits"),
    QStringView(u"usage.session"),   QStringView(u"work_report.updated"),
};

[[nodiscard]] constexpr bool isBookkeeping(QStringView type) {
    return std::ranges::find(bookkeeping, type) != bookkeeping.end();
}

// Seeks the primary key (session_id, generation, cursor) and reads forward from the marker, so
// its cost follows the events after the marker and not the length of the conversation.
inline constexpr auto eventsAfterMarker =
    "SELECT cursor, event_type FROM events WHERE session_id = ? AND generation = ? "
    "AND cursor > ? ORDER BY cursor LIMIT ?";
inline constexpr int maximumBookkeepingRun = 512;

} // namespace faifocode::daemon::read_marker
