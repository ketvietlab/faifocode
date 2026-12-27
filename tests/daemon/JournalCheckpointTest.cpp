#include "storage/JournalCheckpoint.h"
#include "DaemonWireClient.h"
#include "service/DaemonService.h"
#include "storage/JournalSpace.h"
#include "storage/LocalJournal.h"

#include <QFile>
#include <QFileInfo>
#include <QSemaphore>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>
#include <atomic>
#include <memory>

using namespace faifocode::daemon;

namespace {
constexpr int automaticPages = 1000; // SQLite's default

QStringList connections(const QString& prefix) {
    return QSqlDatabase::connectionNames().filter(QRegularExpression("^" + prefix));
}

// The setting is one of the journal's own connection, the only one of this thread.
QVariant journalValue(const QString& statement) {
    const auto names = connections("faifoengine-(?!checkpoint)");
    if (names.size() != 1)
        return {};
    QSqlQuery query(QSqlDatabase::database(names.first(), false));
    return query.exec(statement) && query.next() ? query.value(0) : QVariant();
}
int checkpointPages() {
    const auto value = journalValue("PRAGMA wal_autocheckpoint");
    return value.isValid() ? value.toInt() : -1;
}

bool addLists(LocalJournal& journal, const QString& id, int lists) {
    StoredSession session;
    session.id = id;
    session.generation = 1;
    session.worktreePath = "synthetic";
    session.adapter = "codex";
    session.state = "ready";
    if (!journal.upsertSession(session))
        return false;
    for (int n = 1; n <= lists; ++n)
        if (journal.appendEvent(id, 1, "tasks.changed",
                                {{"tasks", QJsonArray{QJsonObject{{"task_id", "job-1"},
                                                                  {"kind", "shell"},
                                                                  {"status", "completed"},
                                                                  {"revision", n}}}}}) < 1)
            return false;
    // Everything is acknowledged, so all but the newest may go.
    if (!journal.acknowledgeCursor("relay", id, 1, lists))
        return false;
    for (int pass = 0; pass < 64; ++pass)
        if (!journal.pruneAcknowledgedEvents())
            return false;
    return true;
}

// A copy that stands still until it is let go. It gives up by itself, so a failed test ends.
struct HeldCopy {
    std::atomic<int> started{0};
    std::atomic<int> ended{0};
    std::atomic<QThread*> thread{nullptr};
    QSemaphore gate;

    JournalCheckpoint::Copy copy() {
        return [this](const QString& path) {
            thread = QThread::currentThread();
            ++started;
            const bool released = gate.tryAcquire(1, 60'000);
            const QString error = JournalCheckpoint::copyLog(path);
            ++ended;
            return released ? error : QStringLiteral("not released");
        };
    }
};

DaemonConfiguration configuration(const QTemporaryDir& dir) {
    return {dir.filePath("journal.sqlite3"),
            dir.filePath("test.token"),
            dir.filePath("test.sock"),
            {},
            {},
            {}};
}
} // namespace

class JournalCheckpointTest : public QObject {
    Q_OBJECT
  private slots:
    void theLogIsCopiedOnAnotherThread() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        LocalJournal journal(path);
        QVERIFY(addLists(journal, "a", 1));
        QCOMPARE(JournalCheckpoint::copyLog(path), QString());
        const auto before = QFileInfo(path).size();
        JournalCheckpoint checkpoint(journal, path);
        HeldCopy held;
        checkpoint.setCopyForTest(held.copy());
        QCOMPARE(checkpointPages(), automaticPages);
        checkpoint.after([&] {
            // Enough to have SQLite checkpoint by itself several times.
            for (int n = 0; n < 40; ++n)
                if (journal.appendEvent("a", 1, "user.message", {{"text", QString(200'000, 'x')}}) <
                    1)
                    return false;
            return checkpointPages() == 0;
        });
        QVERIFY(checkpoint.running());
        QTRY_COMPARE(held.started.load(), 1);
        QVERIFY(held.thread.load() != QThread::currentThread());
        QCOMPARE(checkpointPages(), 0);
        QCOMPARE(QFileInfo(path).size(), before);
        held.gate.release();
        QTRY_VERIFY(!checkpoint.running());
        QCOMPARE(checkpointPages(), automaticPages);
        QVERIFY(QFileInfo(path).size() > before + 40 * 200'000);
        QVERIFY(connections("faifoengine-checkpoint").isEmpty());
    }

    void nothingWrittenMeansNoCopy() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        LocalJournal journal(path);
        JournalCheckpoint checkpoint(journal, path);
        HeldCopy held;
        checkpoint.setCopyForTest(held.copy());
        checkpoint.after([] { return false; });
        QVERIFY(!checkpoint.running());
        QCOMPARE(held.started.load(), 0);
        QCOMPARE(checkpointPages(), automaticPages);
    }

    void aFailedCopyBringsAutomaticCheckpointsBack() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        LocalJournal journal(path);
        // The real copy, unable to open its connection.
        JournalCheckpoint checkpoint(journal, dir.filePath("missing/journal.sqlite"));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("journal: checkpoint failed: .+"));
        checkpoint.after([] { return true; });
        QCOMPARE(checkpointPages(), 0);
        QTRY_VERIFY(!checkpoint.running());
        QCOMPARE(checkpointPages(), automaticPages);
        QVERIFY(connections("faifoengine-checkpoint").isEmpty());
    }

    void aStuckCopyBringsAutomaticCheckpointsBack() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        LocalJournal journal(path);
        JournalCheckpoint checkpoint(journal, path);
        HeldCopy held;
        checkpoint.setCopyForTest(held.copy(), 100);
        QTest::ignoreMessage(QtWarningMsg, "journal: a checkpoint is taking longer than 100 ms");
        checkpoint.after([] { return true; });
        QCOMPARE(checkpointPages(), 0);
        QTRY_COMPARE(checkpointPages(), automaticPages);
        // It still counts as running, which keeps the next pass and a second copy away.
        QVERIFY(checkpoint.running());
        QCOMPARE(held.ended.load(), 0);
        held.gate.release();
        QTRY_VERIFY(!checkpoint.running());
        QCOMPARE(checkpointPages(), automaticPages);
    }

    void theEngineAnswersWhileTheLogIsCopied() {
        HeldCopy held;
        QTemporaryDir dir(QDir::tempPath() + "/kp-cp-XXXXXX"); // a socket path is short
        const auto options = configuration(dir);
        {
            LocalJournal journal(options.statePath);
            QVERIFY(addLists(journal, "a", 3 * LocalJournal::taskSnapshotPassRows));
        }
        DaemonService service(options);
        QVERIFY2(service.start(), qPrintable(service.errorString()));
        service.checkpointForTest()->setCopyForTest(held.copy());
        QFile token(options.tokenPath);
        QVERIFY(token.open(QIODevice::ReadOnly));
        daemon_wire::WireClient client;
        daemon_wire::authenticate(client, options.socketName, token.readAll().trimmed());
        QTRY_COMPARE_WITH_TIMEOUT(held.started.load(), 1, 20'000);

        const QString lists =
            "SELECT count(*) FROM replay_events WHERE event_type='tasks.changed' AND cursor<=96";
        const int left = journalValue(lists).toInt();
        QCOMPARE(left, 2 * LocalJournal::taskSnapshotPassRows);
        const QString cursor =
            "SELECT cursor FROM client_cursors WHERE client_id='wire-test' AND session_id='a'";
        QVERIFY(!journalValue(cursor).isValid());
        auto request = daemon_wire::request("client.ack_cursor", "ack", {{"cursor", 96}});
        request.insert("session_id", "a");
        request.insert("session_generation", 1);
        client.send(request);
        QTRY_VERIFY_WITH_TIMEOUT(client.hasResponse("ack"), 5000);
        QCOMPARE(held.ended.load(), 0);
        QCOMPARE(journalValue(cursor).toInt(), 96);

        // The next pass waits for the copy, then the sweep goes on.
        QTest::qWait(DaemonService::taskSnapshotSweepMs + 1000);
        QCOMPARE(journalValue(lists).toInt(), left);
        QCOMPARE(held.started.load(), 1);
        held.gate.release(1000);
        QTRY_VERIFY_WITH_TIMEOUT(journalValue(lists).toInt() < left, 20'000);
    }

    void theEngineStopsWhileTheLogIsCopied() {
        HeldCopy held;
        QTemporaryDir dir(QDir::tempPath() + "/kp-cp-XXXXXX");
        const auto options = configuration(dir);
        {
            LocalJournal journal(options.statePath);
            QVERIFY(addLists(journal, "a", 10));
        }
        auto service = std::make_unique<DaemonService>(options);
        QVERIFY2(service->start(), qPrintable(service->errorString()));
        service->checkpointForTest()->setCopyForTest(held.copy());
        QTRY_COMPARE_WITH_TIMEOUT(held.started.load(), 1, 20'000);
        const std::unique_ptr<QThread> release(QThread::create([&] {
            QThread::msleep(500);
            held.gate.release();
        }));
        release->start();
        service.reset();
        QCOMPARE(held.ended.load(), 1);
        release->wait();
        QVERIFY(connections("faifoengine-").isEmpty());
        // What the next start does first, with the file to itself.
        const auto space = journal_space::migrateToIncrementalVacuum(options.statePath);
        QVERIFY2(space.outcome == journal_space::Migration::NotNeeded, qPrintable(space.error));
        DaemonService next(options);
        QVERIFY2(next.start(), qPrintable(next.errorString()));
        QCOMPARE(journalValue("PRAGMA integrity_check").toString(), QString("ok"));
        QCOMPARE(journalValue("SELECT count(*) FROM replay_events WHERE cursor<10").toInt(), 0);
    }
};

QTEST_GUILESS_MAIN(JournalCheckpointTest)
#include "JournalCheckpointTest.moc"
