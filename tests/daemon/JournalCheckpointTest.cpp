#include "storage/JournalCheckpoint.h"
#include "DaemonWireClient.h"
#include "PassSteps.h"
#include "SyntheticJournal.h"
#include "cloud/OpenSslProvider.h"
#include "service/DaemonService.h"
#include "storage/JournalSpace.h"
#include "storage/LocalJournal.h"

#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QSemaphore>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>
#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <utility>

using namespace faifocode::daemon;
using namespace synthetic_journal;

namespace {
constexpr int automaticPages = 1000; // SQLite's default
constexpr int normalSync = 1;
constexpr int fullSync = 2;
const QRegularExpression replaced("^journal: replacing the connection");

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
int journalSetting(const QString& name) {
    const auto value = journalValue("PRAGMA " + name);
    return value.isValid() ? value.toInt() : -1;
}
int checkpointPages() { return journalSetting("wal_autocheckpoint"); }
int commitSync() { return journalSetting("synchronous"); }
bool journalExec(const QString& statement) {
    const auto names = connections("faifoengine-(?!checkpoint)");
    return names.size() == 1 &&
           QSqlQuery(QSqlDatabase::database(names.first(), false)).exec(statement);
}

bool addLists(LocalJournal& journal, const QString& id, int lists) {
    if (!addSession(journal, id))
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

// From the moment a client sent a request until it read the answer, on one clock.
struct Span {
    qint64 from;
    qint64 to;
    [[nodiscard]] double ms() const { return (to - from) / 1e6; }
    [[nodiscard]] bool meets(const Span& other) const {
        return from <= other.to && to >= other.from;
    }
};
bool meetsAny(const Span& span, const QList<Span>& others) {
    return std::any_of(others.cbegin(), others.cend(),
                       [&](const Span& other) { return span.meets(other); });
}

// Notes when a timer is about to call its slots.
class BeforeTimeout final : public QObject {
  public:
    explicit BeforeTimeout(std::function<void()> note) : note_(std::move(note)) {}
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() == QEvent::Timer)
            note_();
        return false;
    }

  private:
    std::function<void()> note_;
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

    void onlyThePassCommitsWithoutWaitingForTheDisk() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        LocalJournal journal(path);
        QVERIFY(addLists(journal, "a", 3));
        QCOMPARE(commitSync(), fullSync);
        QVERIFY(journalExec("CREATE TEMP TABLE seen(sync)"));
        QVERIFY(journalExec("CREATE TEMP TRIGGER look AFTER DELETE ON main.replay_events BEGIN "
                            "INSERT INTO seen SELECT synchronous FROM pragma_synchronous; END"));
        auto pass = unhurriedPass(journal);
        QVERIFY2(pass, qPrintable(journal.errorString()));
        QCOMPARE(pass->rows, 2);
        QCOMPARE(journalValue("SELECT count(*) FROM seen").toInt(), 2);
        QCOMPARE(journalValue("SELECT max(sync) FROM seen").toInt(), normalSync);
        QCOMPARE(commitSync(), fullSync);
        // Nothing left to remove.
        pass = unhurriedPass(journal);
        QVERIFY(pass);
        QCOMPARE(pass->rows, 0);
        QCOMPARE(commitSync(), fullSync);
    }

    void commitsWaitAgainAfterAPassThatRemovedNothing() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        LocalJournal journal(path);
        QVERIFY(addLists(journal, "a", 3));
        QVERIFY(journalExec("CREATE TEMP TRIGGER refuse BEFORE DELETE ON main.replay_events BEGIN "
                            "SELECT RAISE(ABORT,'refused'); END"));
        QVERIFY(!journal.pruneSupersededTaskSnapshots());
        QVERIFY(journal.errorString().contains("refused"));
        QCOMPARE(commitSync(), fullSync);
        QVERIFY(journalExec("DROP TRIGGER refuse"));

        Database other(path);
        QVERIFY(other.exec("BEGIN IMMEDIATE"));
        const auto pass = journal.pruneSupersededTaskSnapshots();
        QVERIFY(pass && pass->more);
        QCOMPARE(pass->rows, 0);
        QCOMPARE(commitSync(), fullSync);
        QVERIFY(other.exec("COMMIT"));
    }

    void anEventAfterAFailedRestoreWaitsForTheDisk() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        qint64 cursor = 0;
        {
            LocalJournal journal(path);
            QVERIFY(addLists(journal, "a", 3));
            QVERIFY(journal.relaxCommits());
            QCOMPARE(commitSync(), normalSync);
            // SQLite refuses the change inside a transaction, as after a rollback that failed.
            QVERIFY(journalExec("BEGIN"));
            QVERIFY(journalExec("DELETE FROM replay_events"));
            QTest::ignoreMessage(QtWarningMsg, replaced);
            QVERIFY2(journal.restoreCommits(), qPrintable(journal.errorString()));
            QVERIFY(journal.isOpen());
            QCOMPARE(commitSync(), fullSync);
            QCOMPARE(journalSetting("foreign_keys"), 1);
            cursor = journal.appendEvent("a", 1, "item.completed", {{"text", "after"}});
            QVERIFY2(cursor > 0, qPrintable(journal.errorString()));
            QCOMPARE(commitSync(), fullSync);
            QCOMPARE(journalValue("SELECT count(*) FROM replay_events").toInt(), 4);
            // The passes go on over the new connection.
            const auto pass = unhurriedPass(journal);
            QVERIFY2(pass, qPrintable(journal.errorString()));
            QCOMPARE(pass->rows, 2);
            QCOMPARE(commitSync(), fullSync);
        }
        LocalJournal next(path);
        QCOMPARE(journalValue("SELECT max(cursor) FROM replay_events").toLongLong(), cursor);
    }

    void nothingIsStoredWhileCommitsCannotBeMadeToWait() {
#if defined(Q_OS_WIN)
        QSKIP("An open journal cannot be renamed here.");
#endif
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        LocalJournal journal(path);
        QVERIFY(addLists(journal, "a", 3));
        QVERIFY(journal.relaxCommits());
        QVERIFY(journalExec("BEGIN"));
        QVERIFY(QFile::rename(path, path + ".away"));
        QTest::ignoreMessage(QtWarningMsg, replaced);
        QVERIFY(!journal.restoreCommits());
        QVERIFY(!journal.isOpen());
        QVERIFY(!QFile::exists(path)); // no empty journal in its place
        QVERIFY(journal.appendEvent("a", 1, "item.completed", {{"text", "lost"}}) < 1);
        QVERIFY(!journal.pruneSupersededTaskSnapshots());
        QVERIFY(journal.appendEvent("a", 1, "item.completed", {{"text", "lost"}}) < 1);

        // The next pass opens it again.
        QVERIFY(QFile::rename(path + ".away", path));
        const auto pass = unhurriedPass(journal);
        QVERIFY2(pass, qPrintable(journal.errorString()));
        QCOMPARE(pass->rows, 2);
        QCOMPARE(commitSync(), fullSync);
        QVERIFY(journal.appendEvent("a", 1, "item.completed", {{"text", "kept"}}) > 0);
        QCOMPARE(journalValue("SELECT count(*) FROM replay_events").toInt(), 2);
    }

    void aJournalThatIsGoneIsNotMadeAnewByTheCopy() {
#if defined(Q_OS_WIN)
        QSKIP("An open journal cannot be renamed here.");
#endif
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite");
        LocalJournal journal(path);
        QVERIFY(addLists(journal, "a", 3));
        JournalCheckpoint checkpoint(journal, path);
        QTest::ignoreMessage(QtWarningMsg, replaced);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("journal: checkpoint failed: .+"));
        // The pass removes its rows, then neither the setting nor the journal comes back, and the
        // real copy still runs.
        checkpoint.after([&] {
            const auto pass = unhurriedPass(journal);
            return pass && pass->rows == 2 && journal.relaxCommits() && journalExec("BEGIN") &&
                   QFile::rename(path, path + ".away") && !journal.restoreCommits();
        });
        QVERIFY(checkpoint.running());
        QTRY_VERIFY(!checkpoint.running());
        QVERIFY(!QFile::exists(path));
        QVERIFY(!journal.restoreCommits());
        QVERIFY(!QFile::exists(path));

        // The log holds what the journal's file does not have yet. An empty file in its place
        // would have SQLite delete it.
        const auto log = path + "-wal";
        const auto logged = QFileInfo(log).size();
        QVERIFY(logged > 0);
        {
            QFile empty(path);
            QVERIFY(empty.open(QIODevice::WriteOnly));
        }
        QVERIFY(!journal.restoreCommits());
        QVERIFY(!JournalCheckpoint::copyLog(path).isEmpty());
        QCOMPARE(QFileInfo(log).size(), logged);
        QVERIFY(QFile::remove(path));

        // Nor is a database that someone else made the journal.
        QVERIFY(QFile::rename(log, path + ".away-wal"));
        QFile::remove(path + "-shm");
        {
            Database other(path);
            QVERIFY(other.exec("CREATE TABLE something(id)"));
        }
        QVERIFY(!journal.restoreCommits());
        QVERIFY(!journal.isOpen());
        QVERIFY(journal.appendEvent("a", 1, "item.completed", {{"text", "lost"}}) < 1);

        QVERIFY(QFile::remove(path));
        QVERIFY(QFile::rename(path + ".away", path));
        QVERIFY(QFile::rename(path + ".away-wal", log));
        QVERIFY2(journal.restoreCommits(), qPrintable(journal.errorString()));
        QCOMPARE(commitSync(), fullSync);
        QCOMPARE(checkpointPages(), automaticPages);
        QCOMPARE(journal.databasePath(), path);
        QVERIFY(journal.appendEvent("a", 1, "item.completed", {{"text", "kept"}}) > 0);
        QCOMPARE(journalValue("SELECT count(*) FROM replay_events").toInt(), 2);
        QCOMPARE(journalValue("PRAGMA integrity_check").toString(), QString("ok"));
    }

    void theCopyOpensOnlyAJournalThatExists() {
        QTemporaryDir dir;
        // Characters with a meaning in the URI that names the file.
        const auto path = dir.filePath(QStringLiteral("a#b %41 \u00e9&c.sqlite"));
        QVERIFY(!JournalCheckpoint::copyLog(path).isEmpty());
        QCOMPARE(QDir(dir.path()).entryList(QDir::Files), QStringList());
        LocalJournal journal(path);
        QVERIFY2(journal.isOpen(), qPrintable(journal.errorString()));
        const auto before = QFileInfo(path).size();
        QVERIFY(addLists(journal, "a", 200));
        QCOMPARE(JournalCheckpoint::copyLog(path), QString());
        QVERIFY(QFileInfo(path).size() > before);
        QCOMPARE(QDir(dir.path()).entryList({"*.sqlite"}, QDir::Files).size(), 1);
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
        // One pass, which may have run out of time before it had all of its rows.
        QVERIFY(left < 96);
        QVERIFY(left >= 96 - LocalJournal::taskSnapshotPassRows);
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

        // The next pass waits for the copy.
        QTest::qWait(DaemonService::taskSnapshotSweepMs + 1000);
        QCOMPARE(journalValue(lists).toInt(), left);
        QCOMPARE(held.started.load(), 1);

        // A copy this slow keeps the disk busy, so the longer rest follows, from its end on.
        const auto* timer = service.findChild<QTimer*>("task-snapshots");
        QVERIFY(timer);
        QCOMPARE(timer->interval(), DaemonService::taskSnapshotSweepMs);
        held.gate.release(1000);
        QTRY_COMPARE_WITH_TIMEOUT(timer->interval(), DaemonService::taskSnapshotRestMs, 20'000);
        QVERIFY(!service.checkpointForTest()->running());
        QVERIFY(timer->remainingTime() > DaemonService::taskSnapshotRestMs - 5'000);
        QCOMPARE(journalValue(lists).toInt(), left);
    }

    void theSweepGoesOnAfterAFastCopy() {
        QTemporaryDir dir(QDir::tempPath() + "/kp-cp-XXXXXX");
        const auto options = configuration(dir);
        {
            LocalJournal journal(options.statePath);
            QVERIFY(addLists(journal, "a", 3 * LocalJournal::taskSnapshotPassRows));
        }
        DaemonService service(options);
        QVERIFY2(service.start(), qPrintable(service.errorString()));
        std::atomic<int> copies{0};
        service.checkpointForTest()->setCopyForTest([&](const QString&) {
            ++copies;
            return QString();
        });
        const auto* timer = service.findChild<QTimer*>("task-snapshots");
        QVERIFY(timer);
        QTRY_COMPARE_WITH_TIMEOUT(copies.load(), 1, 20'000);
        QTRY_VERIFY(!service.checkpointForTest()->running());
        QCOMPARE(timer->interval(), DaemonService::taskSnapshotSweepMs);
        QTRY_COMPARE_WITH_TIMEOUT(copies.load(), 2, 20'000);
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
        // What the pass removed is gone: all nine, or fewer where it ran out of time.
        QVERIFY(journalValue("SELECT count(*) FROM replay_events WHERE cursor<10").toInt() < 9);
    }

    // How long a client waits for a started engine that sweeps a journal shaped like a real one.
    // The client is on a thread of its own and sends the next request as soon as it has the
    // answer to the last, so requests also arrive while a pass has the engine's main thread.
    // Passes come 50 ms after the last copy instead of 5 or 60 seconds.
    void measuresRequestsDuringASweep() {
        if (measuredRounds() == 0)
            QSKIP("Set FAIFOCODE_MEASURE_TASK_SNAPSHOTS=<lists per conversation> to measure.");
        // As the engine does when it starts: without it every hash is slower than the last, and
        // session.list makes one for each conversation.
        QVERIFY(faifocode::control_crypto::keepDefaultProviderLoaded());
        constexpr int conversations = 120;
        constexpr int quietMs = 10'000;
        QTemporaryDir dir;                           // TMPDIR chooses the disk
        QTemporaryDir endpoint("/tmp/kp-cp-XXXXXX"); // a socket path is short
        QVERIFY(dir.isValid() && endpoint.isValid());
        auto options = configuration(endpoint);
        options.statePath = dir.filePath("journal.sqlite3");
        QVERIFY(createLikeARealOne(options.statePath, conversations, measuredRounds()));
        {
            // The client acknowledges in a conversation of its own, which holds no list back.
            LocalJournal journal(options.statePath);
            QVERIFY(addSession(journal, "ipc"));
            QVERIFY(Database(options.statePath)
                        .exec("UPDATE sessions SET last_cursor=100000000 WHERE id='ipc'"));
        }
        DaemonService service(options);
        QVERIFY2(service.start(), qPrintable(service.errorString()));
        auto* timer = service.findChild<QTimer*>("task-snapshots");
        QVERIFY(timer);
        timer->stop();
        // The started engine first indexes the activity of a journal it has not seen.
        QTRY_COMPARE_WITH_TIMEOUT(journalValue("SELECT (SELECT count(*) FROM activity_backfill)+"
                                               "(SELECT count(*) FROM activity_files_backfill)")
                                      .toInt(),
                                  0, 300'000);
        QFile token(options.tokenPath);
        QVERIFY(token.open(QIODevice::ReadOnly));
        const auto secret = QString::fromUtf8(token.readAll().trimmed());

        QElapsedTimer clock;
        clock.start();
        QList<Span> passes, copies;
        QList<PassSteps> steps;
        PassTrace trace(connections("faifoengine-(?!checkpoint)").value(0));
        qint64 passStart = 0;
        BeforeTimeout before([&] {
            trace.begin();
            passStart = clock.nsecsElapsed();
        });
        timer->installEventFilter(&before);
        // Connected after the engine's own slot, so it runs when the pass is over.
        const auto counted = connect(timer, &QTimer::timeout, this, [&] {
            passes.append({passStart, clock.nsecsElapsed()});
            steps.append(trace.end());
            steps.last().rested = timer->interval() == DaemonService::taskSnapshotRestMs;
        });
        connect(service.checkpointForTest(), &JournalCheckpoint::copied, this,
                [&] { copies.append({passes.last().to, clock.nsecsElapsed()}); });

        // Half of the requests read the journal, half write to it.
        QList<Span> reads, writes;
        QString problem;
        std::atomic<bool> stop{false};
        const std::unique_ptr<QThread> client(QThread::create([&] {
            daemon_wire::WireClient wire;
            const auto ask = [&](const QJsonObject& request, const QString& id) {
                const qint64 sent = clock.nsecsElapsed();
                wire.send(request);
                while (!wire.hasResponse(id))
                    if (!wire.socket_.waitForReadyRead(120'000)) {
                        problem = "no answer: " + wire.socket_.errorString();
                        return Span{-1, -1};
                    }
                const Span span{sent, clock.nsecsElapsed()};
                const auto answer = wire.takeResponse(id).value("payload").toObject();
                if (answer.contains("error_code"))
                    problem = id + ": " + answer.value("error_code").toString();
                return span;
            };
            wire.connectTo(options.socketName);
            if (!wire.socket_.waitForConnected(5000)) {
                problem = "not connected";
                return;
            }
            ask(daemon_wire::request("daemon.hello", "hello",
                                     {{"token", secret}, {"client_id", "wire-test"}}),
                "hello");
            for (int n = 1; !stop && problem.isEmpty(); ++n) {
                const QString id = QString::number(n);
                reads.append(ask(daemon_wire::request("session.list", "r" + id), "r" + id));
                auto write = daemon_wire::request("client.ack_cursor", "w" + id, {{"cursor", n}});
                write.insert("session_id", "ipc");
                write.insert("session_generation", 1);
                writes.append(ask(write, "w" + id));
            }
        }));
        client->start();
        QTest::qWait(quietMs);
        const qint64 from = clock.nsecsElapsed();
        // The engine rests after a slow pass and at the end of the sweep.
        const auto ended = [&] {
            return !steps.isEmpty() && steps.last().rested &&
                   steps.last().total <= DaemonService::taskSnapshotSlowPassMs;
        };
        while (!ended() && client->isRunning()) {
            const auto pass = passes.size() + 1;
            timer->start(0);
            QTRY_COMPARE_WITH_TIMEOUT(passes.size(), pass, 120'000);
            timer->stop();
            QTRY_VERIFY_WITH_TIMEOUT(!service.checkpointForTest()->running(), 120'000);
            timer->stop(); // a slow copy asked for a rest
            QTest::qWait(50);
        }
        const qint64 to = clock.nsecsElapsed();
        QTest::qWait(quietMs);
        stop = true;
        QTRY_VERIFY_WITH_TIMEOUT(client->isFinished(), 120'000);
        disconnect(counted);
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
        QVERIFY(copies.size() >= passes.size() - 1); // the last one may find nothing to remove
        QCOMPARE(journalValue("SELECT count(*) FROM replay_events WHERE "
                              "event_type='tasks.changed'")
                     .toInt(),
                 conversations);
        QCOMPARE(commitSync(), fullSync);

        QList<double> passTimes, copyTimes;
        for (const Span& pass : std::as_const(passes))
            passTimes.append(pass.ms());
        for (const Span& copy : std::as_const(copies))
            copyTimes.append(copy.ms());
        qInfo("requests: %lld passes: %s", qint64(passes.size()), qPrintable(times(passTimes)));
        const std::pair<const char*, double PassSteps::*> parts[]{{"find", &PassSteps::find},
                                                                  {"remove", &PassSteps::remove},
                                                                  {"commit", &PassSteps::commit},
                                                                  {"computing", &PassSteps::cpu}};
        for (const auto& [name, part] : parts) {
            QList<double> values;
            for (const PassSteps& pass : std::as_const(steps))
                values.append(pass.*part);
            qInfo("requests: passes, %s: %s", name,
                  trace.seesStatements() || part == &PassSteps::cpu ? qPrintable(times(values))
                                                                    : "not seen");
        }
        std::sort(steps.begin(), steps.end(), [](const PassSteps& one, const PassSteps& other) {
            return one.total > other.total;
        });
        for (qsizetype n = 0; n < steps.size(); ++n)
            if (n < 5 || steps.at(n).total > DaemonService::taskSnapshotSlowPassMs)
                qInfo("requests: slowest pass %lld, %s", qint64(n + 1),
                      qPrintable(describe(steps.at(n))));
        qInfo("requests: copies of the log: %s", qPrintable(times(copyTimes)));
        const std::pair<const char*, const QList<Span>*> kinds[]{{"reads", &reads},
                                                                 {"writes", &writes}};
        for (const auto& [name, spans] : kinds) {
            QList<double> quiet, duringPass, duringCopy, between;
            for (const Span& span : *spans) {
                if (span.to < from || span.from > to)
                    quiet.append(span.ms());
                else if (meetsAny(span, passes))
                    duringPass.append(span.ms());
                else if (meetsAny(span, copies))
                    duringCopy.append(span.ms());
                else
                    between.append(span.ms());
            }
            QVERIFY(!duringPass.isEmpty());
            qInfo("requests: %s without a sweep: %s", name, qPrintable(times(quiet)));
            qInfo("requests: %s that met a pass: %s", name, qPrintable(times(duringPass)));
            qInfo("requests: %s during a copy: %s", name, qPrintable(times(duringCopy)));
            qInfo("requests: %s between passes: %s", name, qPrintable(times(between)));
        }
    }
};

QTEST_GUILESS_MAIN(JournalCheckpointTest)
#include "JournalCheckpointTest.moc"
