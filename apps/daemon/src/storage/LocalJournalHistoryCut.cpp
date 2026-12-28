// ADR 2026-12-28 (team refresh): deleting the history of a conversation up to a point, while
// the conversation itself lives on. The refresh records the point; bounded passes delete.
#include "storage/LocalJournal.h"

#include <QElapsedTimer>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

namespace faifocode::daemon {
namespace {

struct CutTable {
    const char* name;
    // One placeholder: the last cursor cut, or when the cut was made.
    const char* condition;
    bool byTime;
    // The next table tells the age of these rows: a pass never ends between the two.
    bool child = false;
};

// Children come before the rows that tell their age.
constexpr CutTable cutTables[] = {
    {"large_event_payload_chunks",
     "EXISTS (SELECT 1 FROM large_event_payloads p WHERE "
     "p.session_id=large_event_payload_chunks.session_id AND "
     "p.generation=large_event_payload_chunks.generation AND "
     "p.transfer_id=large_event_payload_chunks.transfer_id AND "
     "julianday(p.created_at)<=julianday(?))",
     true, true},
    {"large_event_payloads", "julianday(created_at)<=julianday(?)", true},
    {"staged_attachment_chunks",
     "EXISTS (SELECT 1 FROM staged_attachments a WHERE "
     "a.session_id=staged_attachment_chunks.session_id AND "
     "a.generation=staged_attachment_chunks.generation AND "
     "a.attachment_id=staged_attachment_chunks.attachment_id AND "
     "julianday(a.created_at)<=julianday(?))",
     true, true},
    {"staged_attachments", "julianday(created_at)<=julianday(?)", true},
    {"events", "cursor<=?", false},
    {"replay_events", "cursor<=?", false},
    {"cloud_events", "cursor<=?", false},
    {"activity_items", "last_cursor<=?", false},
    {"activity_summaries", "last_cursor<=?", false},
    {"activity_files", "item_cursor<=?", false},
    {"conversation_worktree_activity", "last_cursor<=?", false},
    // The newest context row still describes the conversation, however old it is.
    {"session_contexts",
     "first_cursor<=? AND context_revision<(SELECT MAX(c.context_revision) FROM "
     "session_contexts c WHERE c.session_id=session_contexts.session_id AND "
     "c.generation=session_contexts.generation)",
     false},
    {"work_reports", "julianday(updated_at)<=julianday(?)", true},
};

constexpr int sliceRows = 64;

bool isBusy(const QSqlError& error) {
    bool ok = false;
    const int code = error.nativeErrorCode().toInt(&ok) & 0xff;
    return ok && (code == 5 || code == 6);
}

} // namespace

bool LocalJournal::initializeHistoryCuts() {
    const QStringList statements{
        QStringLiteral("CREATE TABLE IF NOT EXISTS session_history_floor (session_id TEXT NOT "
                       "NULL, generation INTEGER NOT NULL, cursor INTEGER NOT NULL, cut_at TEXT "
                       "NOT NULL, PRIMARY KEY(session_id, generation))"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS session_history_cut (session_id TEXT NOT "
                       "NULL, generation INTEGER NOT NULL, team_id INTEGER NOT NULL, cursor "
                       "INTEGER NOT NULL, cut_at TEXT NOT NULL, "
                       "PRIMARY KEY(session_id, generation))"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS session_history_cut_threads (provider TEXT "
                       "NOT NULL, thread_id TEXT NOT NULL, session_id TEXT NOT NULL, team_id "
                       "INTEGER NOT NULL, PRIMARY KEY(provider, thread_id))"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS session_context_floor (session_id TEXT NOT "
                       "NULL, generation INTEGER NOT NULL, cursor INTEGER NOT NULL, adapter TEXT "
                       "NOT NULL, PRIMARY KEY(session_id, generation))")};
    QSqlQuery query(database_);
    for (const QString& statement : statements)
        if (!query.exec(statement)) {
            setError(query.lastError().text());
            return false;
        }
    return true;
}

bool LocalJournal::writeHistoryCut(const HistoryCut& cut, const QList<HistoryCutThread>& threads,
                                   QString* error) {
    QSqlQuery query(database_);
    const auto run = [&](const QString& statement, const QVariantList& values) {
        query.prepare(statement);
        for (const QVariant& value : values)
            query.addBindValue(value);
        if (query.exec())
            return true;
        *error = query.lastError().text();
        return false;
    };
    // A floor only rises, and a later cut replaces the work of an earlier one.
    if (!run(QStringLiteral("INSERT INTO session_history_floor (session_id, generation, cursor, "
                            "cut_at) VALUES (?, ?, ?, ?) ON CONFLICT(session_id, generation) DO "
                            "UPDATE SET cursor=MAX(cursor, excluded.cursor), "
                            "cut_at=excluded.cut_at"),
             {cut.sessionId, cut.generation, cut.cursor, cut.cutAt}) ||
        !run(QStringLiteral("INSERT OR REPLACE INTO session_history_cut (session_id, generation, "
                            "team_id, cursor, cut_at) VALUES (?, ?, ?, ?, ?)"),
             {cut.sessionId, cut.generation, cut.teamId, cut.cursor, cut.cutAt}) ||
        // Nothing before the floor may still be uploaded.
        !run(QStringLiteral("DELETE FROM cloud_events WHERE session_id=? AND generation=? AND "
                            "cursor<=?"),
             {cut.sessionId, cut.generation, cut.cursor}))
        return false;
    for (const HistoryCutThread& thread : threads)
        if (!run(QStringLiteral("INSERT OR IGNORE INTO session_history_cut_threads (provider, "
                                "thread_id, session_id, team_id) VALUES (?, ?, ?, ?)"),
                 {thread.provider, thread.threadId, cut.sessionId, cut.teamId}))
            return false;
    return true;
}

bool LocalJournal::writeContextFloor(const QString& sessionId, const qint64 generation,
                                     const ContextFloor& floor, QString* error) {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("INSERT OR REPLACE INTO session_context_floor (session_id, "
                                 "generation, cursor, adapter) VALUES (?, ?, ?, ?)"));
    query.addBindValue(sessionId);
    query.addBindValue(generation);
    query.addBindValue(floor.cursor);
    query.addBindValue(floor.adapter);
    if (query.exec())
        return true;
    *error = query.lastError().text();
    return false;
}

std::optional<ContextFloor> LocalJournal::contextFloor(const QString& sessionId,
                                                       const qint64 generation) const {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("SELECT cursor, adapter FROM session_context_floor WHERE "
                                 "session_id=? AND generation=?"));
    query.addBindValue(sessionId);
    query.addBindValue(generation);
    if (!query.exec()) {
        setError(query.lastError().text());
        return std::nullopt;
    }
    if (!query.next())
        return ContextFloor{};
    return ContextFloor{.cursor = query.value(0).toLongLong(),
                        .adapter = query.value(1).toString()};
}

qint64 LocalJournal::historyFloor(const QString& sessionId, const qint64 generation) const {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral(
        "SELECT cursor FROM session_history_floor WHERE session_id=? AND generation=?"));
    query.addBindValue(sessionId);
    query.addBindValue(generation);
    return query.exec() && query.next() ? query.value(0).toLongLong() : 0;
}

QHash<QString, qint64> LocalJournal::historyFloors() const {
    QSqlQuery query(database_);
    QHash<QString, qint64> floors;
    if (!query.exec(QStringLiteral(
            "SELECT f.session_id, f.cursor FROM session_history_floor f JOIN sessions s ON "
            "s.id=f.session_id AND s.generation=f.generation"))) {
        setError(query.lastError().text());
        return floors;
    }
    while (query.next())
        floors.insert(query.value(0).toString(), query.value(1).toLongLong());
    return floors;
}

LocalJournal::HistoryPurge LocalJournal::purgeHistoryCut(HistoryCutPosition* position,
                                                         std::optional<HistoryCut>* drained,
                                                         const qint64 budgetMs) {
    drained->reset();
    QSqlQuery timeout(database_);
    if (!timeout.exec("PRAGMA busy_timeout") || !timeout.next()) {
        setError(timeout.lastError().text());
        return HistoryPurge::Failed;
    }
    const int oldTimeout = timeout.value(0).toInt();
    timeout.finish();
    if (!timeout.exec("PRAGMA busy_timeout=0")) {
        setError(timeout.lastError().text());
        return HistoryPurge::Failed;
    }
    timeout.finish();
    bool transaction = false;
    const auto restore = qScopeGuard([&] {
        if (transaction)
            database_.rollback();
        QSqlQuery restoreTimeout(database_);
        restoreTimeout.exec(QString("PRAGMA busy_timeout=%1").arg(oldTimeout));
    });
    const auto fail = [&](const QSqlError& failure) {
        if (isBusy(failure))
            return HistoryPurge::Deferred;
        setError(failure.text());
        return HistoryPurge::Failed;
    };
    if (!database_.transaction())
        return fail(database_.lastError());
    transaction = true;
    QSqlQuery next(database_);
    // The cuts take turns: the one after `afterRow`, else the first again.
    const auto pick = [&next](const qint64 after) {
        next.prepare(
            QStringLiteral("SELECT session_id, generation, team_id, cursor, cut_at, rowid FROM "
                           "session_history_cut WHERE rowid>? ORDER BY rowid LIMIT 1"));
        next.addBindValue(after);
        return next.exec() && next.next();
    };
    if (!pick(position->afterRow) && (next.lastError().isValid() || !pick(0)))
        return next.lastError().isValid() ? fail(next.lastError()) : HistoryPurge::Idle;
    // Set before any deletion, so a cut that fails is not the next one tried.
    position->afterRow = next.value(5).toLongLong();
    const HistoryCut cut{.sessionId = next.value(0).toString(),
                         .generation = next.value(1).toLongLong(),
                         .teamId = next.value(2).toLongLong(),
                         .cursor = next.value(3).toLongLong(),
                         .cutAt = next.value(4).toString()};
    next.finish();
    QElapsedTimer pass;
    pass.start();
    // A cut goes on where its last pass ended: a slow look that deletes nothing still advances.
    int resume = -1;
    const HistoryCut& last = position->unfinished;
    const bool same = last.sessionId == cut.sessionId && last.generation == cut.generation &&
                      last.cursor == cut.cursor && last.cutAt == cut.cutAt;
    const int first = same ? position->table : 0;
    // Where the child and parent tables now worked on begin.
    int group = first;
    for (int index = first; index < static_cast<int>(std::size(cutTables)); ++index) {
        const CutTable& table = cutTables[index];
        if (index == 0 || !cutTables[index - 1].child)
            group = index;
        QSqlQuery query(database_);
        query.prepare(
            QStringLiteral("DELETE FROM %1 WHERE rowid IN (SELECT rowid FROM %1 WHERE "
                           "session_id=? AND generation=? AND %2 LIMIT %3)")
                .arg(QString::fromLatin1(table.name), QString::fromLatin1(table.condition))
                .arg(sliceRows));
        query.addBindValue(cut.sessionId);
        query.addBindValue(cut.generation);
        query.addBindValue(table.byTime ? QVariant(cut.cutAt) : QVariant(cut.cursor));
        if (!query.exec())
            return fail(query.lastError());
        // A full slice may have left rows. A statement that removes less has no more to do.
        if (query.numRowsAffected() >= sliceRows) {
            resume = group;
            break;
        }
        if (!table.child && index + 1 < static_cast<int>(std::size(cutTables)) &&
            pass.elapsed() >= budgetMs) {
            resume = index + 1;
            break;
        }
    }
    if (!database_.commit())
        return fail(database_.lastError());
    transaction = false;
    position->unfinished = cut;
    position->table = qMax(resume, 0);
    if (resume >= 0)
        --position->afterRow; // Still making progress: the same cut is next.
    else
        *drained = cut;
    return HistoryPurge::Progress;
}

bool LocalJournal::finishHistoryCut(const HistoryCut& cut) {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral(
        "DELETE FROM session_history_cut WHERE session_id=? AND generation=? AND cursor=?"));
    query.addBindValue(cut.sessionId);
    query.addBindValue(cut.generation);
    query.addBindValue(cut.cursor);
    if (query.exec())
        return true;
    setError(query.lastError().text());
    return false;
}

bool LocalJournal::hasPendingHistoryCut() const {
    QSqlQuery query(database_);
    return query.exec("SELECT 1 FROM session_history_cut LIMIT 1") && query.next();
}

int LocalJournal::pendingHistoryCutCount() const {
    QSqlQuery query(database_);
    return query.exec("SELECT COUNT(*) FROM session_history_cut") && query.next()
               ? query.value(0).toInt()
               : 0;
}

std::optional<QSet<QString>> LocalJournal::mediaReferences(const QString& sessionId) const {
    QSet<QString> references;
    QSqlQuery query(database_);
    query.prepare(QStringLiteral(
        // A result or image list that is text or one object holds no media, and is not walked:
        // json_each would fail on it at every retry and the cut would never finish.
        "SELECT CASE media.type WHEN 'object' THEN json_extract(media.value,'$.media_ref') END "
        "FROM replay_events, json_each(CASE "
        "WHEN json_type(replay_events.payload,'$.item.result.content')='array' "
        "THEN json_extract(replay_events.payload,'$.item.result.content') "
        "WHEN json_type(replay_events.payload,'$.images')='array' "
        "THEN json_extract(replay_events.payload,'$.images') ELSE '[]' END) AS media "
        "WHERE session_id=?"));
    query.addBindValue(sessionId);
    if (!query.exec()) {
        setError(query.lastError().text());
        return std::nullopt;
    }
    while (query.next())
        if (const QString reference = query.value(0).toString(); !reference.isEmpty())
            references.insert(reference);
    // A failure while stepping leaves a partial list, which would release live media.
    if (query.lastError().isValid()) {
        setError(query.lastError().text());
        return std::nullopt;
    }
    return references;
}

QList<HistoryCutThread> LocalJournal::historyCutThreads(const qint64 afterRow,
                                                        const int limit) const {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("SELECT provider, thread_id, session_id, team_id, rowid FROM "
                                 "session_history_cut_threads WHERE rowid>? ORDER BY rowid "
                                 "LIMIT ?"));
    query.addBindValue(afterRow);
    query.addBindValue(limit);
    QList<HistoryCutThread> threads;
    if (!query.exec()) {
        setError(query.lastError().text());
        return threads;
    }
    while (query.next())
        threads.append({.row = query.value(4).toLongLong(),
                        .provider = query.value(0).toString(),
                        .threadId = query.value(1).toString(),
                        .sessionId = query.value(2).toString(),
                        .teamId = query.value(3).toLongLong()});
    return threads;
}

void LocalJournal::completeHistoryCutThread(const QString& provider, const QString& threadId) {
    QSqlQuery query(database_);
    query.prepare(
        QStringLiteral("DELETE FROM session_history_cut_threads WHERE provider=? AND thread_id=?"));
    query.addBindValue(provider);
    query.addBindValue(threadId);
    if (!query.exec())
        setError(query.lastError().text());
}

QList<HistoryCutStatus> LocalJournal::historyCutStatus(const qint64 teamId) const {
    QSqlQuery query(database_);
    query.prepare(QStringLiteral(
        "SELECT session_id, MIN(provider_only) FROM ("
        "SELECT session_id, 0 AS provider_only FROM session_history_cut WHERE team_id=? "
        "UNION ALL SELECT session_id, 1 FROM session_history_cut_threads WHERE team_id=?) "
        "GROUP BY session_id ORDER BY session_id"));
    query.addBindValue(teamId);
    query.addBindValue(teamId);
    QList<HistoryCutStatus> status;
    if (!query.exec()) {
        setError(query.lastError().text());
        return status;
    }
    while (query.next())
        status.append(
            {.sessionId = query.value(0).toString(), .providerOnly = query.value(1).toBool()});
    return status;
}

} // namespace faifocode::daemon
