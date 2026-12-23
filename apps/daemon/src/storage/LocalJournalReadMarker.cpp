#include "storage/LocalJournal.h"
#include "storage/ReadMarker.h"

#include <QSqlError>
#include <QSqlQuery>

namespace faifocode::daemon {

qint64 LocalJournal::readThrough(const QString& sessionId, const qint64 generation,
                                 const qint64 cursor) const {
    QSqlQuery query(database_);
    query.setForwardOnly(true);
    query.prepare(QString::fromLatin1(read_marker::eventsAfterMarker));
    query.addBindValue(sessionId);
    query.addBindValue(generation);
    query.addBindValue(cursor);
    query.addBindValue(read_marker::maximumBookkeepingRun);
    if (!query.exec()) {
        setError(query.lastError().text());
        return cursor;
    }
    // A missing cursor is an event whose type is no longer known, so it ends the run too.
    qint64 through = cursor;
    while (query.next() && query.value(0).toLongLong() == through + 1 &&
           read_marker::isBookkeeping(query.value(1).toString()))
        ++through;
    return through;
}

} // namespace faifocode::daemon
