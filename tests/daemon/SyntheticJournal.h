#pragma once

// Journals made up for the tests of the task-list clean-up, and a second connection to them.
#include "storage/LocalJournal.h"

#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <QtTest>
#include <algorithm>
#include <optional>

namespace synthetic_journal {

using namespace faifocode::daemon;

class Database {
  public:
    explicit Database(const QString& path) : name_(QUuid::createUuid().toString()) {
        db_ = QSqlDatabase::addDatabase("QSQLITE", name_);
        db_.setDatabaseName(path);
        if (!db_.open())
            qFatal("Fixture database cannot open");
    }
    ~Database() {
        db_.close();
        db_ = {};
        QSqlDatabase::removeDatabase(name_);
    }
    bool exec(const QString& statement) {
        QSqlQuery query(db_);
        if (query.exec(statement))
            return true;
        qWarning() << query.lastError();
        return false;
    }
    QVariant value(const QString& statement) {
        QSqlQuery query(db_);
        return query.exec(statement) && query.next() ? query.value(0) : QVariant();
    }
    qint64 scalar(const QString& statement) {
        const auto result = value(statement);
        return result.isValid() ? result.toLongLong() : -1;
    }
    QString plan(const QString& statement, const QVariantList& bindings) {
        QSqlQuery query(db_);
        query.prepare("EXPLAIN QUERY PLAN " + statement);
        for (const auto& binding : bindings)
            query.addBindValue(binding);
        if (!query.exec())
            return query.lastError().text();
        QStringList details;
        while (query.next())
            details.append(query.value(3).toString());
        return details.join('\n');
    }

  private:
    QString name_;
    QSqlDatabase db_;
};

inline bool addSession(LocalJournal& journal, const QString& id, qint64 generation = 1) {
    StoredSession session;
    session.id = id;
    session.generation = generation;
    session.worktreePath = "synthetic";
    session.adapter = "codex";
    session.state = "ready";
    return journal.upsertSession(session);
}

// A pass that the time limit does not cut short, for what must not depend on the machine's speed.
inline std::optional<LocalJournal::TaskSnapshotPass>
unhurriedPass(LocalJournal& journal, int rows = LocalJournal::taskSnapshotPassRows,
              qint64 bytes = LocalJournal::taskSnapshotPassBytes) {
    return journal.pruneSupersededTaskSnapshots(rows, bytes, 3'600'000);
}

// Lists per conversation of the journal to measure, 0 when no measurement is asked for.
inline int measuredRounds() {
    if (!qEnvironmentVariableIsSet("FAIFOCODE_MEASURE_TASK_SNAPSHOTS"))
        return 0;
    return qMax(2, qEnvironmentVariableIntValue("FAIFOCODE_MEASURE_TASK_SNAPSHOTS"));
}

// Shaped like a real journal (2026-12-27): by bytes 52% completed items, 33% task lists of about
// 28 KB, 12% started items. The conversations are s000, s001 and so on.
inline bool createLikeARealOne(const QString& path, int conversations, int rounds) {
    {
        LocalJournal journal(path);
        for (int i = 0; i < conversations; ++i)
            if (!addSession(journal, QString("s%1").arg(i, 3, 10, QChar('0'))))
                return false;
    }
    const auto fill = [&](const QString& type, const QString& item, int offset, int perRound,
                          int bytes) {
        // Conversations take turns, so the rows of one are spread over the file.
        return QString("INSERT INTO replay_events(session_id,generation,cursor,event_type,"
                       "item_id,payload,sent_at,turn_sequence) "
                       "SELECT 's'||substr('00'||c.value,-3),1,(r.value*32)+%1+k.value,'%2',%3,"
                       "json_object('text',hex(randomblob(%4))),'2026-12-01T00:00:00.000Z',"
                       "r.value+1 FROM generate r,generate c,generate k WHERE r.value<%5 AND "
                       "c.value<%6 AND k.value<%7 ORDER BY r.value,c.value,k.value")
            .arg(offset)
            .arg(type, item)
            .arg(bytes / 2)
            .arg(rounds)
            .arg(conversations)
            .arg(perRound);
    };
    const QString itemId = "'i'||(r.value*32+k.value)";
    Database db(path);
    for (const QString& statement :
         {QString("PRAGMA synchronous=OFF"),
          QString("CREATE TEMP TABLE generate(value INTEGER PRIMARY KEY)"),
          QString("WITH RECURSIVE n(x) AS (VALUES(0) UNION ALL SELECT x+1 FROM n WHERE x<%1) "
                  "INSERT INTO generate SELECT x FROM n")
              .arg(qMax(rounds, conversations)),
          QString("BEGIN"), fill("tasks.changed", "''", 0, 1, 28000),
          fill("item.completed", itemId, 1, 10, 4400), fill("item.started", itemId, 11, 10, 1000),
          fill("turn.started", "''", 21, 3, 400),
          QString("INSERT INTO replay_projection_state(session_id,generation,first_cursor,"
                  "last_cursor) SELECT session_id,1,min(cursor),max(cursor) FROM replay_events "
                  "GROUP BY session_id"),
          QString("UPDATE sessions SET last_cursor=(SELECT last_cursor FROM "
                  "replay_projection_state p WHERE p.session_id=sessions.id)"),
          QString("COMMIT"), QString("PRAGMA wal_checkpoint(TRUNCATE)")})
        if (!db.exec(statement))
            return false;
    return true;
}

inline QString times(QList<double> values) {
    if (values.isEmpty())
        return "none";
    std::sort(values.begin(), values.end());
    const auto slow =
        std::count_if(values.cbegin(), values.cend(), [](double value) { return value > 50; });
    return QString("%1, median %2 ms, longest %3 ms, %4 over 50 ms")
        .arg(values.size())
        .arg(values.at(values.size() / 2), 0, 'f', 1)
        .arg(values.last(), 0, 'f', 1)
        .arg(slow);
}

} // namespace synthetic_journal
