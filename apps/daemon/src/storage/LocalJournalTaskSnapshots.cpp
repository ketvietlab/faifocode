#include "storage/LocalJournal.h"

#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

#include "storage/NoBusyWait.h"

namespace faifocode::daemon {
namespace {
// Conversations looked at in one pass, and candidate rows read for one of them.
constexpr int sessionsPerPass = 128;
constexpr int candidatesPerSession = 256;

bool isBusy(const QSqlError& error) {
    bool ok = false;
    const int code = error.nativeErrorCode().toInt(&ok) & 0xff;
    return ok && (code == 5 || code == 6); // includes BUSY_SNAPSHOT / LOCKED variants
}

// An index entry ends with the rowid, so both queries read one end of one index range.
QString snapshots(const QString& columns, const QString& order) {
    return QStringLiteral("SELECT %1 FROM replay_events WHERE session_id = ? AND generation = ? "
                          "AND item_id = '' AND event_type = 'tasks.changed' ORDER BY rowid %2")
        .arg(columns, order);
}
} // namespace

namespace detail {
// Kept as production queries so regression tests inspect the prepared plan and bindings.
QString newestTaskSnapshot() {
    return snapshots(QStringLiteral("cursor"), QStringLiteral("DESC LIMIT 1"));
}
QString oldestTaskSnapshots() {
    // A manifest names a payload stored elsewhere, which this pass does not own (ADR 0037).
    // Inside a JSON string the quotes would be escaped, so only a real key matches.
    return snapshots(QStringLiteral("rowid, cursor, length(CAST(payload AS BLOB)), "
                                    "instr(payload, '\"large_event\"')"),
                     QStringLiteral("LIMIT ?"));
}
} // namespace detail

std::optional<LocalJournal::TaskSnapshotPass>
LocalJournal::pruneSupersededTaskSnapshots(const int maximumRows, const qint64 maximumBytes) {
    setError({});
    if (maximumRows < 1 || maximumBytes < 1) {
        setError(QStringLiteral("Invalid task snapshot budget."));
        return std::nullopt;
    }
    const NoBusyWait noWait(database_);
    if (!noWait.ready()) {
        setError(database_.lastError().text());
        return std::nullopt;
    }
    // The first read or delete that meets another writer ends the pass; the next one repeats it.
    const auto fail = [&](const QSqlError& failure) -> std::optional<TaskSnapshotPass> {
        database_.rollback();
        if (isBusy(failure))
            return TaskSnapshotPass{0, 0, true};
        setError(failure.text());
        return std::nullopt;
    };
    if (!database_.transaction())
        return fail(database_.lastError());

    struct Identity {
        QString session;
        qint64 generation;
    };
    // Only listed conversations: a fork still being copied has no row here.
    QSqlQuery scan(database_);
    scan.prepare(
        QStringLiteral("SELECT id, generation FROM sessions WHERE id > ? ORDER BY id LIMIT ?"));
    // A null string would be bound as NULL, which no id is greater than.
    scan.addBindValue(taskSnapshotSession_.isEmpty() ? QStringLiteral("") : taskSnapshotSession_);
    scan.addBindValue(sessionsPerPass);
    if (!scan.exec())
        return fail(scan.lastError());
    QList<Identity> identities;
    while (scan.next())
        identities.append({scan.value(0).toString(), scan.value(1).toLongLong()});
    if (scan.lastError().isValid())
        return fail(scan.lastError());
    scan.finish();

    QSqlQuery newest(database_);
    newest.prepare(detail::newestTaskSnapshot());
    QSqlQuery pending(database_);
    pending.prepare(
        QStringLiteral("SELECT MIN(cursor) FROM events WHERE session_id = ? AND generation = ?"));
    QSqlQuery candidates(database_);
    candidates.setForwardOnly(true);
    candidates.prepare(detail::oldestTaskSnapshots());
    QSqlQuery remove(database_);
    remove.prepare(QStringLiteral("DELETE FROM replay_events WHERE rowid = ?"));

    TaskSnapshotPass pass;
    QString position = taskSnapshotSession_;
    bool budgetSpent = false;
    for (const Identity& identity : std::as_const(identities)) {
        const auto bindIdentity = [&](QSqlQuery& query) {
            query.bindValue(0, identity.session);
            query.bindValue(1, identity.generation);
        };
        bindIdentity(newest);
        if (!newest.exec())
            return fail(newest.lastError());
        const bool found = newest.next();
        if (newest.lastError().isValid())
            return fail(newest.lastError());
        // Every row removed has a cursor below this one, which stays: whatever the order of the
        // rows, a snapshot newer than each removed one is still there.
        qint64 before = found ? newest.value(0).toLongLong() : 0;
        newest.finish();
        if (found) {
            bindIdentity(pending);
            if (!pending.exec() || !pending.next())
                return fail(pending.lastError());
            // A client or the relay has not acknowledged this event and those after it.
            if (!pending.value(0).isNull())
                before = qMin(before, pending.value(0).toLongLong());
            pending.finish();

            bindIdentity(candidates);
            candidates.bindValue(2, candidatesPerSession);
            if (!candidates.exec())
                return fail(candidates.lastError());
            QList<qint64> superseded;
            while (candidates.next()) {
                if (candidates.value(1).toLongLong() >= before)
                    break; // rows were stored in cursor order: nothing further qualifies
                if (candidates.value(3).toLongLong() > 0)
                    continue;
                const qint64 bytes = candidates.value(2).toLongLong();
                // One row over the byte budget still goes, alone, or it would stay for good.
                if (pass.rows >= maximumRows ||
                    (pass.rows > 0 && pass.bytes + bytes > maximumBytes)) {
                    budgetSpent = true;
                    break;
                }
                superseded.append(candidates.value(0).toLongLong());
                ++pass.rows;
                pass.bytes += bytes;
            }
            if (candidates.lastError().isValid())
                return fail(candidates.lastError());
            candidates.finish();
            for (const qint64 row : std::as_const(superseded)) {
                remove.bindValue(0, row);
                if (!remove.exec())
                    return fail(remove.lastError());
            }
        }
        if (budgetSpent)
            break; // the next pass goes on with this conversation
        position = identity.session;
    }
    if (!database_.commit())
        return fail(database_.lastError());
    pass.more = budgetSpent || identities.size() == sessionsPerPass;
    taskSnapshotSession_ = pass.more ? position : QString();
    return pass;
}

} // namespace faifocode::daemon
