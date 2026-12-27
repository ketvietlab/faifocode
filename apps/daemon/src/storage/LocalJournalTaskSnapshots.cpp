#include "storage/LocalJournal.h"

#include <QElapsedTimer>
#include <QScopeGuard>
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
QString snapshots(const QString& columns, const QString& rest) {
    return QStringLiteral("SELECT %1 FROM replay_events WHERE session_id = ? AND generation = ? "
                          "AND item_id = '' AND event_type = 'tasks.changed' %2")
        .arg(columns, rest);
}
} // namespace

namespace detail {
// Kept as production queries so regression tests inspect the prepared plan and bindings.
QString newestTaskSnapshot() {
    return snapshots(QStringLiteral("cursor"), QStringLiteral("ORDER BY rowid DESC LIMIT 1"));
}
QString oldestTaskSnapshots() {
    // A manifest names a payload stored elsewhere, which this pass does not own (ADR 0037).
    // The search spares ordinary lists the parsing; AND alone would parse them all the same.
    return snapshots(QStringLiteral("rowid, cursor, length(CAST(payload AS BLOB)), "
                                    "CASE WHEN instr(payload, '\"large_event\"') > 0 THEN "
                                    "json_type(payload, '$.large_event') IS NOT NULL ELSE 0 END"),
                     QStringLiteral("AND rowid > ? ORDER BY rowid LIMIT ?"));
}
QString oldestUnacknowledged() {
    // The outbox holds what a known client still waits for. One that registered later, at an
    // older cursor, finds those events gone from it and only its own cursor tells.
    return QStringLiteral(
        "SELECT (SELECT MIN(cursor) FROM events WHERE session_id = ? AND generation = ?), "
        "(SELECT MIN(cursor) + 1 FROM client_cursors WHERE session_id = ? AND generation = ?)");
}
} // namespace detail

std::optional<LocalJournal::TaskSnapshotPass>
LocalJournal::pruneSupersededTaskSnapshots(const int maximumRows, const qint64 maximumBytes,
                                           const qint64 maximumMs) {
    QElapsedTimer clock;
    clock.start();
    // Asked only after a step, a row looked at or a conversation finished, so that every pass gets
    // on however slow the machine is. What was chosen by then is still removed.
    const auto outOfTime = [&] { return clock.elapsed() >= maximumMs; };
    setError({});
    if (maximumRows < 1 || maximumBytes < 1 || maximumMs < 0) {
        setError(QStringLiteral("Invalid task snapshot budget."));
        return std::nullopt;
    }
    // This commit need not wait for the disk: a power loss undoes at most the last removals, and a
    // later sweep repeats them. The guard runs after the commit or rollback below, last of all, as
    // it may replace the connection.
    if (!relaxCommits())
        return std::nullopt;
    const auto durable = qScopeGuard([this] {
        if (!restoreCommits())
            qWarning("journal: closed until the next pass, nothing can be stored: %s",
                     qPrintable(error_));
    });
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
    scan.addBindValue(taskSnapshotPosition_.finished.isEmpty() ? QStringLiteral("")
                                                               : taskSnapshotPosition_.finished);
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
    pending.prepare(detail::oldestUnacknowledged());
    QSqlQuery candidates(database_);
    candidates.setForwardOnly(true);
    candidates.prepare(detail::oldestTaskSnapshots());
    QSqlQuery remove(database_);
    remove.prepare(QStringLiteral("DELETE FROM replay_events WHERE rowid = ?"));

    TaskSnapshotPass pass;
    TaskSnapshotPosition position = taskSnapshotPosition_;
    bool unfinished = false; // in a conversation
    bool stopped = false;    // between two of them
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
            pending.bindValue(2, identity.session);
            pending.bindValue(3, identity.generation);
            if (!pending.exec() || !pending.next())
                return fail(pending.lastError());
            // A client or the relay has not acknowledged this event and those after it.
            for (const int fence : {0, 1})
                if (!pending.value(fence).isNull())
                    before = qMin(before, pending.value(fence).toLongLong());
            pending.finish();

            if (position.current != identity.session) {
                position.current = identity.session;
                position.row = 0;
            }
            bindIdentity(candidates);
            candidates.bindValue(2, position.row);
            candidates.bindValue(3, candidatesPerSession);
            if (!candidates.exec())
                return fail(candidates.lastError());
            QList<qint64> superseded;
            int examined = 0;
            while (candidates.next()) {
                if (candidates.value(1).toLongLong() >= before)
                    break; // rows were stored in cursor order: nothing further qualifies
                const qint64 row = candidates.value(0).toLongLong();
                if (candidates.value(3).toLongLong() == 0) {
                    const qint64 bytes = candidates.value(2).toLongLong();
                    // One row over the byte budget still goes, alone, or it would stay for good.
                    if (pass.rows >= maximumRows ||
                        (pass.rows > 0 && pass.bytes + bytes > maximumBytes)) {
                        unfinished = true;
                        break;
                    }
                    superseded.append(row);
                    ++pass.rows;
                    pass.bytes += bytes;
                }
                position.row = row;
                ++examined;
                if (outOfTime()) {
                    unfinished = true;
                    break;
                }
            }
            if (candidates.lastError().isValid())
                return fail(candidates.lastError());
            candidates.finish();
            unfinished = unfinished || examined == candidatesPerSession;
            for (const qint64 row : std::as_const(superseded)) {
                remove.bindValue(0, row);
                if (!remove.exec())
                    return fail(remove.lastError());
            }
        }
        if (unfinished)
            break; // the next pass goes on in this conversation, after the last row looked at
        position = {identity.session, {}, 0};
        if (&identity != &identities.constLast() && outOfTime()) {
            stopped = true;
            break;
        }
    }
    if (!database_.commit())
        return fail(database_.lastError());
    pass.more = unfinished || stopped || identities.size() == sessionsPerPass;
    taskSnapshotPosition_ = pass.more ? position : TaskSnapshotPosition{};
    return pass;
}

} // namespace faifocode::daemon
