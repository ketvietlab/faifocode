// The read marker (session.mark_seen) and the daemon's own bookkeeping events. A client names the
// last event it received, and the daemon may record a rename or a usage row just before or just
// after that. Neither is news, so neither makes a read conversation unread again.
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"
#include "storage/ReadMarker.h"

namespace faifocode::daemon {

// Called for each journaled event before it becomes the session's last one. An unread
// conversation keeps its marker, so the marker never passes something the user has not seen.
void SessionHost::keepReadPast(Session& session, const QString& type, const qint64 cursor) {
    if (session.stored.lastSeenCursor < session.stored.lastCursor ||
        !read_marker::isBookkeeping(type))
        return;
    if (journal_->markSessionSeen(session.stored.id, session.stored.generation, cursor))
        session.stored.lastSeenCursor = cursor;
}

} // namespace faifocode::daemon
