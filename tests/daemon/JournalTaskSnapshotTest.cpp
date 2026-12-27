#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "service/DaemonService.h"
#include "storage/JournalCheckpoint.h"
#include "storage/JournalSpace.h"
#include "storage/LocalJournal.h"

#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>
#include <algorithm>
#include <memory>

// Internal link seam: test the production queries, not a copied SQL approximation.
namespace faifocode::daemon::detail {
QString newestTaskSnapshot();
QString oldestTaskSnapshots();
QString oldestUnacknowledged();
} // namespace faifocode::daemon::detail

using namespace faifocode::daemon;

namespace {
const QString snapshotRows = "SELECT count(*) FROM replay_events WHERE event_type='tasks.changed'";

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

bool addSession(LocalJournal& journal, const QString& id, qint64 generation = 1) {
    StoredSession session;
    session.id = id;
    session.generation = generation;
    session.worktreePath = "synthetic";
    session.adapter = "codex";
    session.state = "ready";
    return journal.upsertSession(session);
}

QJsonArray taskList(int revision) {
    return {QJsonObject{{"task_id", "job-1"},
                        {"kind", "shell"},
                        {"status", "running"},
                        {"revision", revision},
                        {"description", QString(2000, 'x')}}};
}

// `turns` turns of a prompt, three replaced task lists and an answer.
bool addTurns(LocalJournal& journal, const QString& id, int turns, int snapshotsPerTurn = 3) {
    int revision = 0;
    for (int turn = 1; turn <= turns; ++turn) {
        if (journal.appendEvent(id, 1, "user.message", {{"text", QString("ask %1").arg(turn)}}) <
                1 ||
            journal.appendEvent(id, 1, "turn.started", {}) < 1)
            return false;
        for (int n = 0; n < snapshotsPerTurn; ++n)
            if (journal.appendEvent(id, 1, "tasks.changed", {{"tasks", taskList(++revision)}}) < 1)
                return false;
        const QJsonObject item{{"id", QString("item-%1").arg(turn)},
                               {"type", "agentMessage"},
                               {"text", QString("answer %1").arg(turn)}};
        if (journal.appendEvent(id, 1, "item.completed", {{"item", item}}) < 1 ||
            journal.appendEvent(id, 1, "turn.completed", {{"status", "completed"}}) < 1)
            return false;
    }
    return journal.storeBackgroundTasks(id, 1, taskList(revision));
}

qint64 lastCursor(Database& db, const QString& id) {
    return db.scalar(QString("SELECT last_cursor FROM sessions WHERE id='%1'").arg(id));
}

bool acknowledge(LocalJournal& journal, Database& db, const QString& id, qint64 cursor,
                 const QString& client = "relay") {
    if (!journal.acknowledgeCursor(client, id, 1, cursor))
        return false;
    const QString queued = "SELECT count(*) FROM journal_ack_gc";
    for (int pass = 0; pass < 512 && db.scalar(queued) > 0; ++pass)
        if (!journal.pruneAcknowledgedEvents())
            return false;
    return db.scalar(queued) == 0;
}

// Runs passes until the sweep ends; -1 on an error, a budget overrun or a sweep without end.
int sweep(LocalJournal& journal, int rows = LocalJournal::taskSnapshotPassRows,
          qint64 bytes = LocalJournal::taskSnapshotPassBytes) {
    int removed = 0;
    for (int pass = 0; pass < 4096; ++pass) {
        const auto result = journal.pruneSupersededTaskSnapshots(rows, bytes);
        if (!result || result->rows > rows) {
            qWarning() << journal.errorString();
            return -1;
        }
        removed += result->rows;
        if (!result->more)
            return removed;
    }
    return -1;
}

// What a client that replays from `after` ends with: every event but task lists, in order,
// and the last task list.
struct Replay {
    QStringList events;
    QJsonArray tasks;
    bool operator==(const Replay&) const = default;
};
Replay replay(const LocalJournal& journal, const QString& id, qint64 after = 0) {
    Replay result;
    for (int page = 0; page < 1000; ++page) {
        const auto read = journal.compactedEventsAfter(id, 1, after, 7);
        for (const auto& value : read.events) {
            const auto event = value.toObject();
            if (event.value("event_type") == "tasks.changed")
                result.tasks = event.value("payload").toObject().value("tasks").toArray();
            else
                result.events.append(
                    QString::fromUtf8(QJsonDocument(event).toJson(QJsonDocument::Compact)));
        }
        if (read.nextCursor <= after || read.events.isEmpty())
            break;
        after = read.nextCursor;
    }
    return result;
}

QStringList otherRows(Database& db) {
    return {db.value("SELECT group_concat(session_id||cursor||event_type||payload) FROM (SELECT * "
                     "FROM replay_events WHERE event_type<>'tasks.changed' ORDER BY rowid)")
                .toString(),
            db.value("SELECT group_concat(session_id||first_cursor||'-'||last_cursor||'-'||"
                     "revision) FROM replay_projection_state")
                .toString()};
}
} // namespace

class JournalTaskSnapshotTest : public QObject {
    Q_OBJECT
  private slots:
    void keepsTheNewestListAndEverythingElse() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        LocalJournal journal(path);
        Database db(path);
        for (const QString id : {"a", "b"}) {
            QVERIFY(addSession(journal, id));
            QVERIFY(addTurns(journal, id, 4));
            QVERIFY(acknowledge(journal, db, id, lastCursor(db, id)));
        }
        const auto rows = otherRows(db);
        const auto before = replay(journal, "a");
        const auto late = replay(journal, "a", 9);
        const auto stored = journal.backgroundTaskSnapshots();
        QCOMPARE(before.tasks, taskList(12));
        QCOMPARE(db.scalar(snapshotRows), 24);

        QCOMPARE(sweep(journal), 22);
        QCOMPARE(db.scalar(snapshotRows), 2);
        // Nothing else changed, the projection revision included.
        QCOMPARE(otherRows(db), rows);
        QVERIFY(replay(journal, "a") == before);
        QVERIFY(replay(journal, "a", 9) == late);
        QCOMPARE(journal.backgroundTaskSnapshots(), stored);
        QCOMPARE(sweep(journal), 0);

        // The next list replaces the kept one only once it is acknowledged too.
        QVERIFY(journal.appendEvent("a", 1, "tasks.changed", {{"tasks", QJsonArray{}}}) > 0);
        QCOMPARE(sweep(journal), 1); // the older one was acknowledged and has a newer one now
        QCOMPARE(replay(journal, "a").tasks, QJsonArray());
        QCOMPARE(db.scalar(snapshotRows), 2);
    }

    void restartShowsTheSameTasks() {
        QTemporaryDir dir;
        const auto kept = dir.filePath("kept.sqlite");
        const auto pruned = dir.filePath("pruned.sqlite");
        {
            LocalJournal journal(kept);
            Database db(kept);
            QVERIFY(addSession(journal, "a"));
            QVERIFY(addTurns(journal, "a", 3));
            QVERIFY(acknowledge(journal, db, "a", lastCursor(db, "a")));
            QVERIFY(db.exec(QString("VACUUM INTO '%1'").arg(pruned)));
        }
        const auto afterRestart = [](const QString& path) {
            LocalJournal journal(path);
            CodexAdapter adapter("/nonexistent/codex");
            SessionHost host(&journal, &adapter);
            const auto listed = host.handleCommand({{"message_type", "session.list"},
                                                    {"message_id", "list"},
                                                    {"payload", QJsonObject{}}},
                                                   "desktop-test");
            const auto sessions = listed.value("sessions").toArray();
            return qMakePair(sessions.at(0).toObject().value("background_tasks"),
                             replay(journal, "a").tasks);
        };
        {
            LocalJournal journal(pruned);
            QCOMPARE(sweep(journal), 8);
        }
        const auto expected = afterRestart(kept);
        const auto actual = afterRestart(pruned);
        QVERIFY(!expected.second.isEmpty());
        QCOMPARE(actual.first, expected.first);
        QCOMPARE(actual.second.size(), expected.second.size());
        for (qsizetype i = 0; i < actual.second.size(); ++i) {
            // The restart stamps when it ended each task.
            auto left = actual.second.at(i).toObject();
            auto right = expected.second.at(i).toObject();
            for (const QString key : {"ended_at", "completed_at", "updated_at"}) {
                left.remove(key);
                right.remove(key);
            }
            QCOMPARE(left, right);
        }
    }

    void waitsForTheSlowestClient() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        LocalJournal journal(path);
        Database db(path);
        QVERIFY(addSession(journal, "a"));
        QVERIFY(addTurns(journal, "a", 4)); // seven events a turn, lists at 3, 4 and 5
        // Nobody acknowledged anything.
        QCOMPARE(sweep(journal), 0);
        QCOMPARE(db.scalar(snapshotRows), 12);
        // The desktop has everything; the relay stopped after the second list of turn two.
        QVERIFY(journal.acknowledgeCursor("relay", "a", 1, 11));
        QVERIFY(acknowledge(journal, db, "a", lastCursor(db, "a"), "desktop"));
        QCOMPARE(db.scalar("SELECT min(cursor) FROM events"), 12);
        const auto pending = db.value("SELECT group_concat(cursor) FROM events").toString();
        QCOMPARE(sweep(journal), 5);
        QCOMPARE(db.scalar("SELECT min(cursor) FROM replay_events WHERE "
                           "event_type='tasks.changed'"),
                 12);
        QCOMPARE(db.value("SELECT group_concat(cursor) FROM events").toString(), pending);
        // Each event the relay still waits for is in the projection it replays from.
        QCOMPARE(db.scalar("SELECT count(*) FROM events e WHERE NOT EXISTS(SELECT 1 FROM "
                           "replay_events r WHERE r.session_id=e.session_id AND "
                           "r.generation=e.generation AND r.cursor=e.cursor)"),
                 0);
        QVERIFY(acknowledge(journal, db, "a", lastCursor(db, "a")));
        QCOMPARE(sweep(journal), 6);
        QCOMPARE(db.scalar(snapshotRows), 1);
    }

    void waitsForAClientThatRegistersLate() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        LocalJournal journal(path);
        Database db(path);
        QVERIFY(addSession(journal, "a"));
        QVERIFY(addTurns(journal, "a", 4)); // seven events a turn, lists at 3, 4 and 5
        // The desktop was the only client and has everything: the outbox is empty.
        QVERIFY(acknowledge(journal, db, "a", lastCursor(db, "a"), "desktop"));
        QCOMPARE(db.scalar("SELECT count(*) FROM events"), 0);
        // The relay joins at the first list of turn two and replays from there.
        QVERIFY(acknowledge(journal, db, "a", 10));
        const auto expected = db.value("SELECT group_concat(cursor) FROM replay_events WHERE "
                                       "cursor>10");
        QCOMPARE(sweep(journal), 4); // those up to its cursor
        QCOMPARE(db.value("SELECT group_concat(cursor) FROM replay_events WHERE cursor>10"),
                 expected);
        QCOMPARE(sweep(journal), 0);
        QVERIFY(acknowledge(journal, db, "a", lastCursor(db, "a")));
        QCOMPARE(sweep(journal), 7);
        QCOMPARE(db.scalar(snapshotRows), 1);
    }

    void budgetsBoundAPassAndTheNextOnesFinish() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        auto journal = std::make_unique<LocalJournal>(path);
        Database db(path);
        for (const QString id : {"a", "b", "c"}) {
            QVERIFY(addSession(*journal, id));
            QVERIFY(addTurns(*journal, id, 5));
            QVERIFY(acknowledge(*journal, db, id, lastCursor(db, id)));
        }
        auto pass = journal->pruneSupersededTaskSnapshots(10);
        QVERIFY(pass && pass->more);
        QCOMPARE(pass->rows, 10);
        QCOMPARE(db.scalar(snapshotRows), 35);
        // Two lists of about 2 KB fit; a third would not.
        pass = journal->pruneSupersededTaskSnapshots(64, 5000);
        QVERIFY(pass && pass->more);
        QCOMPARE(pass->rows, 2);
        QVERIFY(pass->bytes <= 5000);
        // A list larger than the whole budget goes alone instead of staying for good.
        pass = journal->pruneSupersededTaskSnapshots(64, 100);
        QVERIFY(pass && pass->more);
        QCOMPARE(pass->rows, 1);
        QCOMPARE(db.scalar(snapshotRows), 32);
        // The engine ends in the middle of a sweep; the next one starts over and finishes.
        journal.reset();
        journal = std::make_unique<LocalJournal>(path);
        QCOMPARE(sweep(*journal, 10), 29);
        QCOMPARE(db.scalar(snapshotRows), 3);
        QCOMPARE(replay(*journal, "b").tasks, taskList(15));
        QVERIFY(!journal->pruneSupersededTaskSnapshots(0));
        QVERIFY(!journal->pruneSupersededTaskSnapshots(1, 0));
    }

    void aSweepReachesEveryConversation() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        LocalJournal journal(path);
        Database db(path);
        QVERIFY(addSession(journal, "seed"));
        QVERIFY(db.exec("BEGIN"));
        QVERIFY(db.exec("CREATE TEMP TABLE copy AS SELECT * FROM sessions WHERE id='seed'"));
        for (int i = 0; i < 300; ++i) {
            const auto id = QString("s%1").arg(i, 3, 10, QChar('0'));
            QVERIFY(db.exec(QString("UPDATE copy SET id='%1'").arg(id)));
            QVERIFY(db.exec("INSERT INTO sessions SELECT * FROM copy"));
            QVERIFY(db.exec(QString("INSERT INTO replay_events(session_id,generation,cursor,"
                                    "event_type,item_id,payload,sent_at) VALUES"
                                    "('%1',1,1,'tasks.changed','','{}',''),"
                                    "('%1',1,2,'tasks.changed','','{}','')")
                                .arg(id)));
        }
        QVERIFY(db.exec("COMMIT"));
        QCOMPARE(sweep(journal), 300);
        QCOMPARE(db.scalar(snapshotRows), 300);
        QCOMPARE(db.scalar(snapshotRows + " AND cursor=2"), 300);
    }

    void busyWriterDefersWithoutWaiting() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        LocalJournal journal(path);
        Database db(path);
        QVERIFY(addSession(journal, "a"));
        QVERIFY(addTurns(journal, "a", 2));
        QVERIFY(acknowledge(journal, db, "a", lastCursor(db, "a")));
        QSqlDatabase connection;
        for (const auto& name : QSqlDatabase::connectionNames())
            if (name.startsWith("faifoengine-") &&
                QSqlDatabase::database(name).databaseName() == path)
                connection = QSqlDatabase::database(name);
        QVERIFY(connection.isValid());
        QSqlQuery timeout(connection);
        QVERIFY(timeout.exec("PRAGMA busy_timeout=4321"));
        timeout.finish();
        QVERIFY(db.exec("BEGIN IMMEDIATE"));
        QElapsedTimer timer;
        timer.start();
        const auto pass = journal.pruneSupersededTaskSnapshots();
        QVERIFY(timer.elapsed() < 2000);
        QVERIFY(pass && pass->more);
        QCOMPARE(pass->rows, 0);
        QVERIFY(timeout.exec("PRAGMA busy_timeout") && timeout.next());
        QCOMPARE(timeout.value(0).toInt(), 4321);
        timeout.finish();
        QCOMPARE(db.scalar(snapshotRows), 6);
        QVERIFY(db.exec("COMMIT"));
        QCOMPARE(sweep(journal), 5);
    }

    void aFailedPassRemovesNothing() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        LocalJournal journal(path);
        Database db(path);
        QVERIFY(addSession(journal, "a"));
        QVERIFY(addTurns(journal, "a", 2));
        QVERIFY(acknowledge(journal, db, "a", lastCursor(db, "a")));
        QVERIFY(db.exec("CREATE TRIGGER refuse BEFORE DELETE ON replay_events WHEN OLD.cursor=5 "
                        "BEGIN SELECT RAISE(ABORT,'refused'); END"));
        QVERIFY(!journal.pruneSupersededTaskSnapshots());
        QVERIFY(journal.errorString().contains("refused"));
        QCOMPARE(db.scalar(snapshotRows), 6);
        // A failed pass costs no event: the conversation still records.
        QVERIFY(journal.appendEvent("a", 1, "user.message", {{"text", "next"}}) > 0);
        QVERIFY(db.exec("DROP TRIGGER refuse"));
        QCOMPARE(sweep(journal), 5);
    }

    void scrollingGoesOnAcrossAPass() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        LocalJournal journal(path);
        Database db(path);
        QVERIFY(addSession(journal, "a"));
        QVERIFY(addTurns(journal, "a", 12));
        QVERIFY(acknowledge(journal, db, "a", lastCursor(db, "a")));
        const auto expected = replay(journal, "a").events.size();
        // Pages of one turn and of a few events, so that some end inside a turn.
        for (const int eventLimit : {128, 5}) {
            const auto read = [&](bool prune) {
                QList<qint64> cursors;
                qint64 before = 0;
                qint64 snapshot = -1;
                qint64 revision = -1;
                for (int page = 0; page < 200; ++page) {
                    const auto window =
                        journal.transcriptWindow("a", 1, before, snapshot, revision, 1, eventLimit);
                    if (!window.errorCode.isEmpty())
                        return QList<qint64>{-1};
                    QList<qint64> part;
                    for (const auto& value : window.events) {
                        const auto event = value.toObject();
                        if (event.value("event_type") != "tasks.changed")
                            part.append(event.value("cursor").toInteger());
                    }
                    cursors = part + cursors;
                    if (!window.hasMoreBefore)
                        break;
                    before = window.beforeCursor;
                    snapshot = window.snapshotCursor;
                    revision = window.projectionRevision;
                    if (prune && !journal.pruneSupersededTaskSnapshots(4))
                        return QList<qint64>{-2};
                }
                return cursors;
            };
            const auto whole = read(false);
            QCOMPARE(whole.size(), expected);
            QCOMPARE(read(true), whole);
            QCOMPARE(QSet<qint64>(whole.begin(), whole.end()).size(), whole.size());
        }
        QVERIFY(db.scalar(snapshotRows) < 36);
    }

    void replayGoesOnAcrossAPass() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        LocalJournal journal(path);
        Database db(path);
        QVERIFY(addSession(journal, "a"));
        QVERIFY(addTurns(journal, "a", 6));
        QVERIFY(acknowledge(journal, db, "a", lastCursor(db, "a")));
        const auto expected = replay(journal, "a");
        // The client stops right after a list that the pass then removes, and at one inside a run.
        for (const qint64 stop : {4, 10}) {
            const auto first = journal.compactedEventsAfter("a", 1, 0, int(stop));
            QVERIFY(first.nextCursor > 0);
            QVERIFY(journal.pruneSupersededTaskSnapshots(5));
            const auto rest = replay(journal, "a", first.nextCursor);
            QStringList events;
            for (const auto& value : first.events)
                if (value.toObject().value("event_type") != "tasks.changed")
                    events.append(QString::fromUtf8(
                        QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact)));
            QCOMPARE(events + rest.events, expected.events);
            QCOMPARE(rest.tasks, expected.tasks);
        }
    }

    void aForkBeingCopiedIsLeftAlone() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        LocalJournal journal(path);
        Database db(path);
        QVERIFY(addSession(journal, "source"));
        QVERIFY(addTurns(journal, "source", 4));
        QVERIFY(acknowledge(journal, db, "source", lastCursor(db, "source")));
        const auto expected = replay(journal, "source");
        StoredSession fork = journal.sessions().constFirst();
        fork.id = "fork";
        QString error;
        auto staged = journal.beginFork("source", 1, fork, &error);
        QVERIFY2(staged, qPrintable(error));
        // The source is cleaned before and during the copy, which reads its own snapshot.
        QVERIFY(journal.pruneSupersededTaskSnapshots(4));
        for (auto step = LocalJournal::ForkStep::Progress;
             step != LocalJournal::ForkStep::Copied;) {
            step = journal.continueFork(*staged, &error);
            QVERIFY2(step != LocalJournal::ForkStep::Failed, qPrintable(error));
            QVERIFY(journal.pruneSupersededTaskSnapshots(4));
        }
        QVERIFY(sweep(journal) >= 0);
        QCOMPARE(db.scalar(snapshotRows + " AND session_id='fork'"), 12);
        QCOMPARE(db.scalar(snapshotRows + " AND session_id='source'"), 1);
        QVERIFY2(journal.finishFork(*staged, fork, &error), qPrintable(error));
        QCOMPARE(replay(journal, "fork").tasks, expected.tasks);
        QCOMPARE(replay(journal, "fork").events.size(), expected.events.size());
        // Once listed, the fork is cleaned like any other conversation.
        QVERIFY(sweep(journal) >= 0);
        QCOMPARE(db.scalar(snapshotRows + " AND session_id='fork'"), 1);
        QCOMPARE(replay(journal, "fork").tasks, expected.tasks);
    }

    void manifestsAndTheirPayloadsStay() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        LocalJournal journal(path);
        Database db(path);
        QVERIFY(addSession(journal, "a"));
        // A list over the event limit is refused, so no writer makes a manifest of this type.
        QString error;
        QVERIFY(journal.appendEvent("a", 1, "tasks.changed", {{"tasks", QString(300 * 1024, 'x')}},
                                    &error) < 1);
        QVERIFY(addTurns(journal, "a", 2));
        // Text that only looks like a manifest's key is still an ordinary list.
        QVERIFY(journal.appendEvent("a", 1, "tasks.changed",
                                    {{"tasks", QJsonArray{"\"large_event\""}}}) > 0);
        QVERIFY(journal.appendEvent("a", 1, "tasks.changed",
                                    {{"tasks", QJsonArray{"large_event"}}}) > 0);
        QVERIFY(journal.appendEvent("a", 1, "tasks.changed", {{"tasks", QJsonArray{}}}) > 0);
        QVERIFY(acknowledge(journal, db, "a", lastCursor(db, "a")));
        // One is put there by hand, with its payload.
        QVERIFY(db.exec("UPDATE replay_events SET payload='{\"large_event\":{\"transfer_id\":"
                        "\"t\"}}' WHERE cursor=4"));
        QVERIFY(db.exec("INSERT INTO large_event_payloads(session_id,generation,transfer_id,"
                        "event_type,item_id,revision,digest_sha256,payload,created_at,total_bytes)"
                        " VALUES('a',1,'t','tasks.changed','',1,'d',X'','2020-01-01',10)"));
        QVERIFY(db.exec("INSERT INTO large_event_payload_chunks "
                        "VALUES('a',1,'t',0,zeroblob(10))"));
        QCOMPARE(sweep(journal), 7);
        QCOMPARE(db.scalar(snapshotRows + " AND cursor=4"), 1);
        for (int pass = 0; pass < 4; ++pass)
            QVERIFY(journal.pruneLargePayloadGarbage());
        QCOMPARE(db.scalar("SELECT count(*) FROM large_event_payloads"), 1);
        QCOMPARE(db.scalar("SELECT count(*) FROM large_event_payload_chunks"), 1);
    }

    void rowsThatStayDoNotHideThoseBehindThem() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        LocalJournal journal(path);
        Database db(path);
        // 600 rows at the start, more than two passes look at, then four ordinary lists.
        const auto fill = [&](const QString& id, const QString& payload) {
            return db.exec(QString("WITH RECURSIVE n(x) AS (VALUES(1) UNION ALL SELECT x+1 FROM n "
                                   "WHERE x<604) INSERT INTO replay_events(session_id,generation,"
                                   "cursor,event_type,item_id,payload,sent_at) SELECT '%1',1,x,"
                                   "'tasks.changed','',CASE WHEN x<=600 THEN '%2' ELSE "
                                   "'{\"tasks\":[]}' END,'' FROM n")
                               .arg(id, payload));
        };
        for (const QString id : {"manifests", "values"})
            QVERIFY(addSession(journal, id));
        QVERIFY(fill("manifests", "{\"large_event\":{\"transfer_id\":\"t\"}}"));
        // The same word as a value is an ordinary list.
        QVERIFY(fill("values", "{\"tasks\":[\"large_event\"]}"));
        QCOMPARE(sweep(journal), 3 + 603);
        QCOMPARE(db.scalar(snapshotRows + " AND session_id='manifests' AND cursor<=600"), 600);
        QCOMPARE(db.scalar(snapshotRows + " AND cursor=604"), 2);
        QCOMPARE(db.scalar(snapshotRows), 602);
        QCOMPARE(sweep(journal), 0);
        // Stopped inside a conversation that is then deleted, the sweep starts the next one
        // at its first row.
        QVERIFY(addSession(journal, "next"));
        QVERIFY(fill("next", "{\"tasks\":[]}"));
        const auto pass = journal.pruneSupersededTaskSnapshots();
        QVERIFY(pass && pass->more);
        QCOMPARE(pass->rows, 0);
        QVERIFY(db.exec("DELETE FROM sessions WHERE id='manifests'"));
        QCOMPARE(sweep(journal), 603);
        QCOMPARE(db.scalar(snapshotRows + " AND session_id='next'"), 1);
    }

    void otherGenerationsAndUnlistedRowsStay() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        LocalJournal journal(path);
        Database db(path);
        QVERIFY(addSession(journal, "a"));
        QVERIFY(addTurns(journal, "a", 2));
        QVERIFY(acknowledge(journal, db, "a", lastCursor(db, "a")));
        QVERIFY(db.exec("UPDATE sessions SET generation=2 WHERE id='a'"));
        QCOMPARE(sweep(journal), 0);
        QVERIFY(db.exec("DELETE FROM sessions"));
        QCOMPARE(sweep(journal), 0);
        QCOMPARE(db.scalar(snapshotRows), 6);
    }

    void detailRetentionSettingDoesNotMatter() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        LocalJournal journal(path);
        Database db(path);
        QVERIFY(addSession(journal, "a"));
        QVERIFY(addTurns(journal, "a", 2));
        QVERIFY(acknowledge(journal, db, "a", lastCursor(db, "a")));
        auto policy = journal.retentionPolicy();
        QVERIFY(policy);
        policy->fullDetailDays = 0; // forever
        QVERIFY2(journal.setRetentionPolicy(*policy, policy->revision),
                 qPrintable(journal.errorString()));
        QCOMPARE(sweep(journal), 5);
    }

    void lookupsReadOneIndexRange() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        LocalJournal journal(path);
        Database db(path);
        for (const auto& plan : {db.plan(detail::newestTaskSnapshot(), {"a", 1}),
                                 db.plan(detail::oldestTaskSnapshots(), {"a", 1, 0, 256})}) {
            QVERIFY2(plan.contains("replay_events_item (session_id=? AND generation=? AND "
                                   "item_id=? AND event_type=?"),
                     qPrintable(plan));
            QVERIFY2(!plan.contains("TEMP B-TREE"), qPrintable(plan));
        }
        // A pass that goes on in a conversation does not read its first rows again.
        const auto resumed = db.plan(detail::oldestTaskSnapshots(), {"a", 1, 0, 256});
        QVERIFY2(resumed.contains("rowid>?"), qPrintable(resumed));
        const auto fence = db.plan(detail::oldestUnacknowledged(), {"a", 1, "a", 1});
        QVERIFY2(fence.contains("SEARCH events") && fence.contains("SEARCH client_cursors"),
                 qPrintable(fence));
    }

    void aSlowPassIsFollowedByARest() {
        const auto delay = &DaemonService::taskSnapshotDelayMs;
        QCOMPARE(delay(true, 0), DaemonService::taskSnapshotSweepMs);
        QCOMPARE(delay(true, 50), DaemonService::taskSnapshotSweepMs);
        QCOMPARE(delay(true, 51), DaemonService::taskSnapshotRestMs);
        QCOMPARE(delay(false, 0), DaemonService::taskSnapshotRestMs);
    }

    void theEngineCleansAnOldJournal() {
        QTemporaryDir dir(QDir::tempPath() + "/kp-ts-XXXXXX"); // a socket path is short
        const auto path = dir.filePath("journal.sqlite3");
        Replay before;
        {
            LocalJournal journal(path);
            Database db(path);
            QVERIFY(addSession(journal, "a"));
            QVERIFY(addTurns(journal, "a", 4));
            QVERIFY(acknowledge(journal, db, "a", lastCursor(db, "a")));
            before = replay(journal, "a");
        }
        DaemonService service(
            {path, dir.filePath("test.token"), dir.filePath("test.sock"), {}, {}, {}});
        QVERIFY2(service.start(), qPrintable(service.errorString()));
        Database db(path);
        // The restart ends the running task with a list of its own, which replaces all of these.
        QCOMPARE(db.scalar(snapshotRows + " AND cursor<=28"), 12);
        QTRY_COMPARE_WITH_TIMEOUT(db.scalar(snapshotRows + " AND cursor<=28"), 0, 20000);
        QVERIFY(db.scalar(snapshotRows) > 0);
        QCOMPARE(replay(LocalJournal(path), "a").events.mid(0, before.events.size()),
                 before.events);
    }

    // Size and pass times on a journal shaped like a real one (2026-12-27): by bytes 52%
    // completed items, 33% task lists of about 28 KB, 12% started items. Takes a few GB of disk.
    void measuresASyntheticJournal() {
        if (!qEnvironmentVariableIsSet("FAIFOCODE_MEASURE_TASK_SNAPSHOTS"))
            QSKIP("Set FAIFOCODE_MEASURE_TASK_SNAPSHOTS=<lists per conversation> to measure.");
        const int rounds =
            qMax(2, qEnvironmentVariableIntValue("FAIFOCODE_MEASURE_TASK_SNAPSHOTS"));
        constexpr int conversations = 120;
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        {
            LocalJournal journal(path);
            for (int i = 0; i < conversations; ++i)
                QVERIFY(addSession(journal, QString("s%1").arg(i, 3, 10, QChar('0'))));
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
        {
            Database db(path);
            QVERIFY(db.exec("PRAGMA synchronous=OFF"));
            QVERIFY(db.exec("CREATE TEMP TABLE generate(value INTEGER PRIMARY KEY)"));
            QVERIFY(db.exec(QString("WITH RECURSIVE n(x) AS (VALUES(0) UNION ALL SELECT x+1 FROM n "
                                    "WHERE x<%1) INSERT INTO generate SELECT x FROM n")
                                .arg(qMax(rounds, conversations))));
            QVERIFY(db.exec("BEGIN"));
            QVERIFY(db.exec(fill("tasks.changed", "''", 0, 1, 28000)));
            QVERIFY(db.exec(fill("item.completed", itemId, 1, 10, 4400)));
            QVERIFY(db.exec(fill("item.started", itemId, 11, 10, 1000)));
            QVERIFY(db.exec(fill("turn.started", "''", 21, 3, 400)));
            QVERIFY(db.exec("INSERT INTO replay_projection_state(session_id,generation,"
                            "first_cursor,last_cursor) SELECT session_id,1,min(cursor),max(cursor) "
                            "FROM replay_events GROUP BY session_id"));
            QVERIFY(db.exec("UPDATE sessions SET last_cursor=(SELECT last_cursor FROM "
                            "replay_projection_state p WHERE p.session_id=sessions.id)"));
            QVERIFY(db.exec("COMMIT"));
            QVERIFY(db.exec("PRAGMA wal_checkpoint(TRUNCATE)"));
        }
        LocalJournal journal(path);
        Database db(path);
        const auto live = [&] {
            const auto space = journal.space();
            return space ? (space->pageCount - space->freePages) * space->pageSize / 1e6 : -1.0;
        };
        const auto total = [&] { return QFile(path).size() / 1e6; };
        const auto rows = db.scalar(snapshotRows);
        const auto others = db.scalar("SELECT count(*) FROM replay_events") - rows;
        const auto liveBefore = live();
        const auto totalBefore = total();
        // For comparison, what recording events costs on the same disk.
        QList<double> writes;
        const QJsonObject text{{"text", QString(28000, 'x')}};
        const auto write = [&](QList<double>& times) {
            QElapsedTimer timer;
            timer.start();
            const bool written = journal.appendEvent("s000", 1, "user.message", text) > 0;
            times.append(timer.nsecsElapsed() / 1e6);
            return written;
        };
        // Over about as long as the passes take, so both meet the same other work on the disk.
        for (int i = 0; i < 1000; ++i) {
            QVERIFY(write(writes));
            QTest::qSleep(10);
        }
        QVERIFY(db.exec("DELETE FROM events"));
        QVERIFY(db.exec("PRAGMA wal_checkpoint(TRUNCATE)"));
        const int budget =
            qEnvironmentVariableIntValue("FAIFOCODE_MEASURE_TASK_SNAPSHOT_PASS_ROWS");
        // Events are recorded all the while the log is copied back, and once after it, when a
        // write may have to copy what the others added.
        QList<double> passes, copies, beside, behind;
        JournalCheckpoint checkpoint(journal, path);
        for (bool more = true; more;) {
            std::optional<LocalJournal::TaskSnapshotPass> pass;
            QElapsedTimer timer;
            timer.start();
            checkpoint.after([&] {
                pass = journal.pruneSupersededTaskSnapshots(
                    budget > 0 ? budget : LocalJournal::taskSnapshotPassRows);
                return pass && pass->rows > 0;
            });
            passes.append(timer.nsecsElapsed() / 1e6);
            QVERIFY(pass);
            more = pass->more;
            if (!checkpoint.running())
                continue;
            timer.start();
            while (checkpoint.running()) {
                QVERIFY(write(beside));
                QCoreApplication::processEvents();
            }
            copies.append(timer.nsecsElapsed() / 1e6);
            QVERIFY(write(behind));
        }
        QCOMPARE(db.scalar(snapshotRows), conversations);
        QCOMPARE(db.scalar("SELECT count(*) FROM replay_events") - conversations,
                 others + writes.size() + beside.size() + behind.size());
        // The sizes are those of the journal without the events recorded here.
        QVERIFY(db.exec("DELETE FROM events"));
        QVERIFY(db.exec("DELETE FROM replay_events WHERE event_type='user.message'"));
        const auto liveAfter = live();
        while (journal.reclaimFreePages(4096).value_or(0) > 0) {
        }
        QElapsedTimer rest;
        rest.start();
        QVERIFY(journal.pruneSupersededTaskSnapshots());
        const auto idle = rest.nsecsElapsed() / 1e6;
        const auto times = [](QList<double> values) {
            std::sort(values.begin(), values.end());
            const auto slow = std::count_if(values.cbegin(), values.cend(),
                                            [](double value) { return value > 50; });
            return QString("%1, median %2 ms, longest %3 ms, %4 over 50 ms")
                .arg(values.size())
                .arg(values.at(values.size() / 2), 0, 'f', 1)
                .arg(values.last(), 0, 'f', 1)
                .arg(slow);
        };
        qInfo("task snapshots: %lld lists, %lld other rows; in use %.0f -> %.0f MB; "
              "file %.0f -> %.0f MB",
              rows, others, liveBefore, liveAfter, totalBefore, total());
        qInfo("task snapshot passes: %s; nothing to do %.1f ms", qPrintable(times(passes)), idle);
        qInfo("task snapshots, copies of the log: %s", qPrintable(times(copies)));
        qInfo("task snapshots, event writes before them: %s", qPrintable(times(writes)));
        qInfo("task snapshots, event writes during a copy: %s", qPrintable(times(beside)));
        qInfo("task snapshots, first event write after one: %s", qPrintable(times(behind)));
    }
};

QTEST_GUILESS_MAIN(JournalTaskSnapshotTest)
#include "JournalTaskSnapshotTest.moc"
