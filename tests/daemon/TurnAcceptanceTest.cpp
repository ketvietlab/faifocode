#include "FakeClaude.h"
#include "FakeCodex.h"
#include "cloud/CloudEventProjection.h"
#include "protocol/DaemonProtocol.h"
#include "providers/ClaudeAdapter.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"

#include <QCryptographicHash>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>

#include <algorithm>
#include <limits>
#ifdef Q_OS_MACOS
#include <malloc/malloc.h>
#endif

using namespace faifocode::daemon;

namespace {
QJsonObject request(const QString& messageId, const QString& sessionId) {
    return {
        {"protocol_version", protocol::currentVersion},
        {"message_id", messageId},
        {"message_type", "session.start_turn"},
        {"session_id", sessionId},
        {"session_generation", 1},
        {"sent_at", protocol::timestamp()},
        {"payload", QJsonObject{{"prompt", "synthetic prompt"}, {"client_message_id", messageId}}}};
}
QSqlDatabase journalConnection(const QString& path) {
    for (const auto& name : QSqlDatabase::connectionNames())
        if (name.startsWith("faifoengine-") && QSqlDatabase::database(name).databaseName() == path)
            return QSqlDatabase::database(name);
    return {};
}
int eventCount(const QJsonArray& events, const QString& type) {
    return std::count_if(events.begin(), events.end(), [&](const QJsonValue& value) {
        return value.toObject().value("event_type") == type;
    });
}
} // namespace

class TurnAcceptanceTest final : public QObject {
    Q_OBJECT
  private slots:
    void failureRollsBackAcceptedPair_data() {
        QTest::addColumn<QString>("fault");
        for (const auto& fault :
             {"prompt-abort", "prompt-ignore", "queued-abort", "queued-ignore", "projection-abort",
              "projection-ignore", "state-abort", "state-ignore", "config-state-abort",
              "config-state-ignore", "config-event-abort", "config-event-ignore",
              "config-exhaustion", "commit"})
            QTest::newRow(fault) << QString(fault);
    }
    void failureRollsBackAcceptedPair() {
        QFETCH(QString, fault);
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite3");
        const auto executable = dir.filePath(fixtureName("fake-codex"));
        QVERIFY(writeFakeCodex(executable, dir.filePath("provider.log")));
        LocalJournal journal(path);
        StoredSession seed;
        seed.id = "atomic-accept";
        seed.generation = 1;
        seed.worktreePath = dir.path();
        seed.adapter = "codex";
        seed.state = "idle";
        if (fault == "config-exhaustion")
            seed.configurationRevision = std::numeric_limits<qint64>::max();
        QVERIFY(journal.upsertSession(seed));
        CodexAdapter adapter(executable);
        SessionHost host(&journal, &adapter);
        const auto stop = qScopeGuard([&] { adapter.stop(); });
        QSignalSpy events(&host, &SessionHost::eventReady);
        auto db = journalConnection(path);
        QVERIFY(db.isOpen());
        QSqlQuery q(db);
        QString table = "events";
        QString condition = "NEW.event_type='turn.queued'";
        QString action = fault.endsWith("ignore")
                             ? "SELECT RAISE(IGNORE);"
                             : "SELECT RAISE(ABORT,'synthetic_acceptance_failure');";
        QString operation = "INSERT";
        if (fault.startsWith("prompt"))
            condition = "NEW.event_type='user.message'";
        if (fault.startsWith("projection"))
            table = "replay_events";
        if (fault.startsWith("state")) {
            table = "sessions";
            operation = "UPDATE";
            condition = "NEW.state='starting'";
        }
        if (fault.startsWith("config-state")) {
            table = "sessions";
            operation = "UPDATE";
            condition = "NEW.model='synthetic-model'";
        }
        if (fault.startsWith("config-event"))
            condition = "NEW.event_type='session.configuration_changed'";
        if (fault == "commit") {
            QVERIFY(q.exec("PRAGMA foreign_keys=ON"));
            QVERIFY(q.exec("CREATE TABLE acceptance_parent(id INTEGER PRIMARY KEY)"));
            QVERIFY(q.exec("CREATE TABLE acceptance_child(id INTEGER REFERENCES "
                           "acceptance_parent(id) DEFERRABLE INITIALLY DEFERRED)"));
            action = "INSERT INTO acceptance_child VALUES(99);";
        }
        QVERIFY2(q.exec("CREATE TRIGGER acceptance_fault BEFORE " + operation + " ON " + table +
                        " WHEN " + condition + " BEGIN " + action + " END"),
                 qPrintable(q.lastError().text()));
        const auto repair = qScopeGuard([&] {
            QSqlQuery cleanup(db);
            cleanup.exec("DROP TRIGGER IF EXISTS acceptance_fault");
        });
        auto submitted = request("rejected", seed.id);
        if (fault.startsWith("config-")) {
            auto payload = submitted.value("payload").toObject();
            payload.insert("options", QJsonObject{{"model", "synthetic-model"}});
            submitted.insert("payload", payload);
        }
        const auto failed = host.handleCommand(submitted, "desktop-test");
        QVERIFY(!failed.value("ok").toBool());
        QCOMPARE(failed.value("error_code").toString(), QString("journal_error"));
        const auto persisted = journal.eventsAfter(seed.id, 1, 0);
        QCOMPARE(eventCount(persisted, "user.message"), 0);
        QCOMPARE(eventCount(persisted, "turn.queued"), 0);
        for (const auto& arguments : events) {
            const auto type = arguments.first().toJsonObject().value("event_type").toString();
            QVERIFY(type != "user.message" && type != "turn.queued");
        }
        const auto after = journal.sessions().first();
        QCOMPARE(after.state, QString("idle"));
        QCOMPARE(after.lastCursor, qint64(0));
        QCOMPARE(after.currentTurnSequence, qint64(0));
        QCOMPARE(after.model, seed.model);
        QCOMPARE(after.configurationRevision, seed.configurationRevision);
        QVERIFY(after.lastTurnStartedAt.isEmpty());
        QVERIFY(q.exec("SELECT count(*) FROM replay_events"));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toInt(), 0);
        q.finish();
        if (fault == "commit") {
            QVERIFY(q.exec("SELECT count(*) FROM acceptance_child"));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toInt(), 0);
            q.finish();
        }
        QVERIFY(!QFileInfo::exists(dir.filePath("provider.log")));
        QVERIFY(q.exec("DROP TRIGGER acceptance_fault"));
        {
            LocalJournal reopened(path);
            QVERIFY(reopened.isOpen());
            QCOMPARE(reopened.eventsAfter(seed.id, 1, 0).size(), 0);
            QCOMPARE(reopened.sessions().first().currentTurnSequence, qint64(0));
        }
        const auto accepted = host.handleCommand(request("repaired", seed.id), "desktop-test");
        QVERIFY2(accepted.value("ok").toBool(), qPrintable(accepted.value("error").toString()));
        QTRY_COMPARE_WITH_TIMEOUT(eventCount(journal.eventsAfter(seed.id, 1, 0), "turn.completed"),
                                  1, 10000);
        const auto history = journal.eventsAfter(seed.id, 1, 0);
        QCOMPARE(eventCount(history, "user.message"), 1);
        QCOMPARE(eventCount(history, "turn.queued"), 1);
        QCOMPARE(history.first().toObject().value("payload").toObject().value("client_message_id"),
                 QJsonValue("repaired"));
        QCOMPARE(journal.sessions().first().currentTurnSequence, qint64(1));
        const auto duplicate = host.handleCommand(request("repaired", seed.id), "desktop-test");
        QVERIFY(duplicate.value("ok").toBool());
        QCOMPARE(eventCount(journal.eventsAfter(seed.id, 1, 0), "user.message"), 1);
        QVERIFY(q.exec("PRAGMA integrity_check"));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toString(), QString("ok"));
    }

    void boundedAcceptance_data() {
        QTest::addColumn<QString>("fault");
        for (const auto& fault : {"cursor-full", "cursor-one-slot", "cursor-two-slots",
                                  "cursor-three-slots", "configuration-needs-three", "turn-full",
                                  "oversized-prompt", "oversized-configuration"})
            QTest::newRow(fault) << QString(fault);
    }
    void boundedAcceptance() {
        QFETCH(QString, fault);
        QTemporaryDir dir;
        LocalJournal journal(dir.filePath("journal.sqlite3"));
        StoredSession seed;
        seed.id = "bounded";
        seed.worktreePath = dir.path();
        seed.adapter = "codex";
        seed.state = "idle";
        const qint64 max = std::numeric_limits<qint64>::max();
        if (fault == "cursor-full")
            seed.lastCursor = max;
        if (fault == "cursor-one-slot")
            seed.lastCursor = max - 1;
        if (fault == "cursor-two-slots" || fault == "configuration-needs-three")
            seed.lastCursor = max - 2;
        if (fault == "cursor-three-slots")
            seed.lastCursor = max - 3;
        if (fault == "turn-full")
            seed.currentTurnSequence = max;
        // Seed valid context metadata before setting synthetic extreme counters.
        const auto wantedCursor = seed.lastCursor;
        const auto wantedTurn = seed.currentTurnSequence;
        seed.lastCursor = 0;
        seed.currentTurnSequence = 0;
        QVERIFY(journal.upsertSession(seed));
        QSqlQuery q(journalConnection(dir.filePath("journal.sqlite3")));
        q.prepare("UPDATE sessions SET last_cursor=?,current_turn_sequence=? WHERE id='bounded'");
        q.addBindValue(wantedCursor);
        q.addBindValue(wantedTurn);
        QVERIFY(q.exec());
        q.finish();
        seed.lastCursor = wantedCursor;
        seed.currentTurnSequence = wantedTurn;
        auto accepted = seed;
        accepted.state = "starting";
        QJsonObject prompt{{"text", "synthetic"}};
        QJsonObject config;
        if (fault == "configuration-needs-three" || fault == "cursor-three-slots")
            config = {{"revision", 2}};
        if (fault == "oversized-prompt")
            prompt.insert("text", QString(protocol::maximumEventPayloadBytes + 1, 'p'));
        if (fault == "oversized-configuration")
            config = {{"unexpected", QString(protocol::maximumEventPayloadBytes + 1, 'c')}};
        QString error;
        const auto events = journal.appendTurnStart(accepted, prompt, config, &error);
        const bool success = fault == "cursor-two-slots" || fault == "cursor-three-slots";
        QCOMPARE(!events.isEmpty(), success);
        if (success) {
            QVERIFY(error.isEmpty());
            QCOMPARE(events.size(), config.isEmpty() ? 2 : 3);
            QCOMPARE(journal.sessions().first().lastCursor, max);
            QCOMPARE(journal.sessions().first().currentTurnSequence, qint64(1));
            QVERIFY(journal.appendEvent(seed.id, 1, "turn.completed", {}, &error) < 0);
        } else {
            QVERIFY(!error.isEmpty());
            QCOMPARE(journal.eventsAfter(seed.id, 1, 0).size(), 0);
            const auto current = journal.sessions().first();
            QCOMPARE(current.lastCursor, wantedCursor);
            QCOMPARE(current.currentTurnSequence, wantedTurn);
            QCOMPARE(current.state, QString("idle"));
            auto repair = seed;
            repair.lastCursor = 0;
            repair.currentTurnSequence = 0;
            QVERIFY(q.exec(
                "UPDATE sessions SET last_cursor=0,current_turn_sequence=0 WHERE id='bounded'"));
            error.clear();
            QCOMPARE(journal.appendTurnStart(repair, {{"text", "repaired"}}, {}, &error).size(), 2);
            QVERIFY(error.isEmpty());
        }
    }

    void firstPublishedEventSeesCommittedPair_data() {
        QTest::addColumn<bool>("configuration");
        QTest::newRow("unchanged") << false;
        QTest::newRow("changed") << true;
    }
    void firstPublishedEventSeesCommittedPair() {
        QFETCH(bool, configuration);
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite3");
        const auto executable = dir.filePath(fixtureName("fake-codex"));
        QVERIFY(writeFakeCodex(executable, dir.filePath("provider.log")));
        LocalJournal journal(path);
        StoredSession seed;
        seed.id = "publication";
        seed.generation = 1;
        seed.worktreePath = dir.path();
        seed.adapter = "codex";
        seed.state = "idle";
        QVERIFY(journal.upsertSession(seed));
        CodexAdapter adapter(executable);
        SessionHost host(&journal, &adapter);
        const auto stop = qScopeGuard([&] { adapter.stop(); });
        const QString readerName = "acceptance-reader";
        const auto removeReader = qScopeGuard([&] { QSqlDatabase::removeDatabase(readerName); });
        auto reader = QSqlDatabase::addDatabase("QSQLITE", readerName);
        reader.setDatabaseName(path);
        QVERIFY(reader.open());
        int promptCallbacks = 0;
        connect(&host, &SessionHost::eventReady, this, [&](const QJsonObject& event) {
            if (event.value("event_type") != "user.message")
                return;
            ++promptCallbacks;
            QSqlQuery query(reader);
            QVERIFY(query.exec(
                "SELECT event_type FROM events WHERE session_id='publication' ORDER BY cursor"));
            QStringList types;
            while (query.next())
                types.append(query.value(0).toString());
            QStringList expected{"user.message", "turn.queued"};
            if (configuration)
                expected.append("session.configuration_changed");
            QCOMPARE(types, expected);
        });
        auto submitted = request("accepted", seed.id);
        if (configuration) {
            auto payload = submitted.value("payload").toObject();
            payload.insert("options", QJsonObject{{"model", "synthetic-model"}});
            submitted.insert("payload", payload);
        }
        const auto accepted = host.handleCommand(submitted, "desktop-test");
        QVERIFY(accepted.value("ok").toBool());
        QCOMPARE(promptCallbacks, 1);
        const auto history = journal.eventsAfter(seed.id, 1, 0);
        QCOMPARE(history.size(), configuration ? 3 : 2);
        QCOMPARE(history.at(0).toObject().value("turn_sequence"),
                 history.at(1).toObject().value("turn_sequence"));
        QCOMPARE(history.at(0).toObject().value("payload").toObject().value("context_revision"),
                 history.at(1).toObject().value("payload").toObject().value("context_revision"));
    }
    void stopDuringAFailedStartDoesNotReachTheNextTurn() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite3");
        const auto executable = dir.filePath(fixtureName("fake-codex"));
        const auto providerLog = dir.filePath("provider.log");
        QVERIFY(writeFakeCodex(executable, providerLog));
        LocalJournal journal(path);
        StoredSession seed;
        seed.id = "stop-while-starting";
        seed.generation = 1;
        seed.worktreePath = dir.path();
        seed.adapter = "codex";
        seed.state = "idle";
        QVERIFY(journal.upsertSession(seed));
        CodexAdapter adapter(executable);
        SessionHost host(&journal, &adapter);
        const auto stop = qScopeGuard([&] { adapter.stop(); });
        const auto state = [&journal] { return journal.sessions().first().state; };
        const auto turn = [&](const QString& messageId, const QString& prompt) {
            auto submitted = request(messageId, seed.id);
            submitted.insert("payload",
                             QJsonObject{{"prompt", prompt}, {"client_message_id", messageId}});
            return host.handleCommand(submitted, "desktop-test");
        };
        QVERIFY(turn("first", "fail-start").value("ok").toBool());
        // Stop while the turn is still starting is kept for its turn.started.
        auto interrupt = request("stop", seed.id);
        interrupt.insert("message_type", "session.interrupt");
        interrupt.insert("payload", QJsonObject{});
        QVERIFY(host.handleCommand(interrupt, "desktop-test").value("ok").toBool());
        // That turn never starts.
        QTRY_COMPARE_WITH_TIMEOUT(state(), QString("failed"), 5000);
        // The next turn runs to its end instead of being stopped as soon as it starts.
        QVERIFY(turn("second", "hello").value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(state(), QString("ready"), 5000);
        QFile log(providerLog);
        QVERIFY(log.open(QIODevice::ReadOnly));
        QVERIFY2(!log.readAll().contains("interrupt:"), "the next turn was interrupted");
    }
    void staleCompletionDoesNotEndTheActiveTurn() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite3");
        const auto executable = dir.filePath(fixtureName("fake-codex"));
        QVERIFY(writeFakeCodex(executable, dir.filePath("provider.log")));
        LocalJournal journal(path);
        StoredSession seed;
        seed.id = "stale-completion";
        seed.generation = 1;
        seed.worktreePath = dir.path();
        seed.adapter = "codex";
        seed.state = "idle";
        QVERIFY(journal.upsertSession(seed));
        CodexAdapter adapter(executable);
        SessionHost host(&journal, &adapter);
        const auto stop = qScopeGuard([&] { adapter.stop(); });
        const auto stored = [&journal] { return journal.sessions().first(); };
        const auto turn = [&](const QString& messageId, const QString& prompt) {
            auto submitted = request(messageId, seed.id);
            submitted.insert("payload",
                             QJsonObject{{"prompt", prompt}, {"client_message_id", messageId}});
            return host.handleCommand(submitted, "desktop-test");
        };
        QVERIFY(turn("first", "hello").value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(stored().state, QString("ready"), 5000);
        QVERIFY(turn("second", "hang").value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(stored().state, QString("running"), 5000);
        const auto active = stored();
        QCOMPARE(active.turnId, QString("turn-2"));
        const auto completed = [&](const QString& turnId) {
            emit adapter.notificationReceived(
                "turn/completed", {{"threadId", active.threadId},
                                   {"turn", QJsonObject{{"id", turnId}, {"status", "completed"}}}});
        };
        // A late or repeated completion of an earlier turn leaves the second one running.
        completed("turn-1");
        completed("turn-0");
        QCOMPARE(stored().state, QString("running"));
        QCOMPARE(stored().turnId, QString("turn-2"));
        // Its own completion ends it; a repeat and a late turn/started do not change that.
        completed("turn-2");
        QCOMPARE(stored().state, QString("ready"));
        QVERIFY(stored().turnId.isEmpty());
        completed("turn-2");
        emit adapter.notificationReceived(
            "turn/started",
            {{"threadId", active.threadId}, {"turn", QJsonObject{{"id", "turn-2"}}}});
        QCOMPARE(stored().state, QString("ready"));
        QVERIFY(stored().turnId.isEmpty());
        // Only the two real completions are in the history.
        QCOMPARE(eventCount(journal.eventsAfter(seed.id, 1, 0), "turn.completed"), 2);
        // The session still takes the next turn.
        QVERIFY(turn("third", "hello").value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(stored().state, QString("ready"), 5000);
    }
    void deltaAfterItsItemCompletedIsDropped() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite3");
        const auto executable = dir.filePath(fixtureName("fake-codex"));
        QVERIFY(writeFakeCodex(executable, dir.filePath("provider.log")));
        LocalJournal journal(path);
        StoredSession seed;
        seed.id = "late-delta";
        seed.generation = 1;
        seed.worktreePath = dir.path();
        seed.adapter = "codex";
        seed.state = "idle";
        QVERIFY(journal.upsertSession(seed));
        CodexAdapter adapter(executable);
        SessionHost host(&journal, &adapter);
        const auto stop = qScopeGuard([&] { adapter.stop(); });
        auto submitted = request("hang", seed.id);
        submitted.insert("payload", QJsonObject{{"prompt", "hang"}, {"client_message_id", "hang"}});
        QVERIFY(host.handleCommand(submitted, "desktop-test").value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(journal.sessions().first().state, QString("running"), 5000);
        const QString thread = journal.sessions().first().threadId;
        const auto notify = [&](const QString& method, QJsonObject params) {
            params.insert("threadId", thread);
            emit adapter.notificationReceived(method, params);
        };
        const auto item = [](const QString& id, const QString& type, const QString& status) {
            return QJsonObject{{"item", QJsonObject{{"id", id},
                                                    {"type", type},
                                                    {"text", status == "completed" ? "Hello" : ""},
                                                    {"status", status}}}};
        };
        const auto deltas = [&journal, &seed] {
            QStringList found;
            for (const auto& value : journal.eventsAfter(seed.id, 1, 0)) {
                const auto event = value.toObject();
                const auto type = event.value("event_type").toString();
                if (type == "assistant.delta" || type == "command.output_delta")
                    found.append(event.value("payload").toObject().value("delta").toString());
            }
            return found;
        };
        notify("item/started", item("a1", "agentMessage", "inProgress"));
        notify("item/agentMessage/delta", {{"itemId", "a1"}, {"delta", "Hello"}});
        notify("item/completed", item("a1", "agentMessage", "completed"));
        notify("item/agentMessage/delta", {{"itemId", "a1"}, {"delta", " late"}});
        notify("item/started", item("c1", "commandExecution", "inProgress"));
        notify("item/completed", item("c1", "commandExecution", "completed"));
        notify("item/commandExecution/outputDelta", {{"itemId", "c1"}, {"delta", "late output"}});
        // An item started again under the same id streams again.
        notify("item/started", item("a1", "agentMessage", "inProgress"));
        notify("item/agentMessage/delta", {{"itemId", "a1"}, {"delta", "again"}});
        QTRY_COMPARE_WITH_TIMEOUT(deltas(), QStringList({"Hello", "again"}), 3000);
        QTest::qWait(300);
        QCOMPARE(deltas(), QStringList({"Hello", "again"}));
        // A new provider process may reuse item ids, even without an item.started first.
        emit adapter.stopped("provider exited");
        notify("item/commandExecution/outputDelta", {{"itemId", "c1"}, {"delta", "new process"}});
        QTRY_COMPARE_WITH_TIMEOUT(deltas(), QStringList({"Hello", "again", "new process"}), 3000);
    }
    void completedItemsAreRememberedInBoundedMemory() {
#ifdef Q_OS_MACOS
        QTemporaryDir dir;
        const auto executable = dir.filePath(fixtureName("fake-codex"));
        QVERIFY(writeFakeCodex(executable, dir.filePath("provider.log")));
        LocalJournal journal(dir.filePath("journal.sqlite3"));
        StoredSession seed;
        seed.id = "long-item-ids";
        seed.generation = 1;
        seed.worktreePath = dir.path();
        seed.adapter = "codex";
        seed.state = "idle";
        QVERIFY(journal.upsertSession(seed));
        CodexAdapter adapter(executable);
        SessionHost host(&journal, &adapter);
        const auto stop = qScopeGuard([&] { adapter.stop(); });
        auto submitted = request("hang", seed.id);
        submitted.insert("payload", QJsonObject{{"prompt", "hang"}, {"client_message_id", "hang"}});
        QVERIFY(host.handleCommand(submitted, "desktop-test").value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(journal.sessions().first().state, QString("running"), 5000);
        const QString thread = journal.sessions().first().threadId;
        const auto heap = [] {
            malloc_statistics_t stats{};
            malloc_zone_statistics(nullptr, &stats);
            return qint64(stats.size_in_use);
        };
        const auto complete = [&](const QString& id) {
            emit adapter.notificationReceived("item/completed", {{"threadId", thread},
                                                                 { "item",
                                                                   QJsonObject {
                                                                       {"id", id},
                                                                       {"type", "agentMessage"},
                                                                       {"text", "done"},
                                                                       {"status", "completed"}
                                                                   } }});
        };
        // 512 ids of 4 KiB the journal accepts, then 128 of 64 KiB it rejects and queues until
        // its recovery budget is full. Only the remembered set is released by a provider stop.
        for (int n = 0; n < 512; ++n)
            complete(QString(4 * 1024, QChar('a')) + QString::number(n));
        for (int n = 0; n < 128; ++n)
            complete(QString(64 * 1024, QChar('b')) + QString::number(n));
        const qint64 remembered = heap();
        emit adapter.stopped("provider exited");
        const qint64 released = remembered - heap();
        QVERIFY2(released < 1024 * 1024,
                 qPrintable(QStringLiteral("completed items held %1 bytes").arg(released)));
#else
        QSKIP("malloc zone statistics are macOS only");
#endif
    }
    void twoClientsActingOnOneSessionSettleOnce() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite3");
        const auto executable = dir.filePath(fixtureName("fake-codex"));
        const auto providerLog = dir.filePath("provider.log");
        QVERIFY(writeFakeCodex(executable, providerLog));
        LocalJournal journal(path);
        StoredSession seed;
        seed.id = "two-clients";
        seed.generation = 1;
        seed.worktreePath = dir.path();
        seed.adapter = "codex";
        seed.state = "idle";
        QVERIFY(journal.upsertSession(seed));
        CodexAdapter adapter(executable);
        SessionHost host(&journal, &adapter);
        const auto stop = qScopeGuard([&] { adapter.stop(); });
        const auto command = [&](const QString& client, const QString& type,
                                 const QString& messageId, const QJsonObject& payload) {
            auto submitted = request(messageId, seed.id);
            submitted.insert("message_type", type);
            submitted.insert("payload", payload);
            return host.handleCommand(submitted, client);
        };
        const auto history = [&] { return journal.eventsAfter(seed.id, 1, 0); };
        // Desktop and a phone (through the relay) send a prompt at the same moment: one turn, one
        // prompt.
        QVERIFY(command("desktop", "session.start_turn", "desktop-turn",
                        {{"prompt", "approve"}, {"client_message_id", "desktop-turn"}})
                    .value("ok")
                    .toBool());
        const auto busy = command("cloud-control-v2", "session.start_turn", "phone-turn",
                                  {{"prompt", "hello"}, {"client_message_id", "phone-turn"}});
        QCOMPARE(busy.value("error_code").toString(), QString("session_busy"));
        QCOMPARE(eventCount(history(), "user.message"), 1);
        // Both answer the one approval: the first answer wins, the second is refused.
        QString approvalId;
        QTRY_VERIFY_WITH_TIMEOUT(
            [&] {
                for (const auto& value : history()) {
                    const auto event = value.toObject();
                    if (event.value("event_type") == "approval.requested")
                        approvalId =
                            event.value("payload").toObject().value("approval_id").toString();
                }
                return !approvalId.isEmpty();
            }(),
            5000);
        const QJsonObject accept{{"approval_id", approvalId},
                                 {"resolution", QJsonObject{{"decision", "accept"}}}};
        const QJsonObject decline{{"approval_id", approvalId},
                                  {"resolution", QJsonObject{{"decision", "decline"}}}};
        QVERIFY(
            command("desktop", "approval.resolve", "desktop-answer", accept).value("ok").toBool());
        QCOMPARE(command("cloud-control-v2", "approval.resolve", "phone-answer", decline)
                     .value("error_code")
                     .toString(),
                 QString("already_resolved"));
        QTRY_COMPARE_WITH_TIMEOUT(journal.sessions().first().state, QString("ready"), 5000);
        QFile log(providerLog);
        QVERIFY(log.open(QIODevice::ReadOnly));
        QCOMPARE(log.readAll().count("approval:"), 1);
        QCOMPARE(eventCount(history(), "approval.resolved"), 1);
        // Read markers only move forward, whichever client reports last.
        const qint64 last = journal.sessions().first().lastCursor;
        QVERIFY(command("desktop", "session.mark_seen", "desktop-seen", {{"cursor", last}})
                    .value("ok")
                    .toBool());
        QVERIFY(command("cloud-control-v2", "session.mark_seen", "phone-seen", {{"cursor", 1}})
                    .value("ok")
                    .toBool());
        QCOMPARE(journal.sessions().first().lastSeenCursor, last);
        // The refused prompt can be sent again once the turn is over.
        QVERIFY(command("cloud-control-v2", "session.start_turn", "phone-retry",
                        {{"prompt", "hello"}, {"client_message_id", "phone-retry"}})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(eventCount(history(), "turn.completed"), 2, 5000);
    }
    void rejectedTurnAfterAProviderSwitchKeepsTheHandoff() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite3");
        const auto codexPath = dir.filePath(fixtureName("fake-codex"));
        const auto claudePath = dir.filePath(fixtureName("fake-claude"));
        const auto claudeLog = dir.filePath("claude.log");
        QVERIFY(writeFakeCodex(codexPath, dir.filePath("codex.log")));
        QVERIFY(writeFakeClaude(claudePath, claudeLog));
        LocalJournal journal(path);
        StoredSession seed;
        seed.id = "handoff-retry";
        seed.generation = 1;
        seed.worktreePath = dir.path();
        seed.adapter = "codex";
        seed.state = "idle";
        QVERIFY(journal.upsertSession(seed));
        CodexAdapter codex(codexPath);
        ClaudeAdapter claude(claudePath);
        SessionHost host(&journal, &codex, &claude);
        const auto stop = qScopeGuard([&] {
            codex.stop();
            claude.stop();
        });
        const auto turn = [&](const QString& messageId, const QString& prompt,
                              const QString& provider) {
            auto submitted = request(messageId, seed.id);
            submitted.insert("payload",
                             QJsonObject{{"prompt", prompt},
                                         {"client_message_id", messageId},
                                         {"options", QJsonObject{{"provider", provider}}}});
            return host.handleCommand(submitted, "desktop-test");
        };
        QVERIFY(turn("codex-turn", "hello", "codex").value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(journal.sessions().first().state, QString("ready"), 5000);
        // The switch to Claude is journaled, then the prompt itself cannot be.
        auto db = journalConnection(path);
        QVERIFY(db.isOpen());
        QSqlQuery q(db);
        QVERIFY(q.exec("CREATE TRIGGER reject_prompt BEFORE INSERT ON events WHEN "
                       "NEW.event_type='user.message' BEGIN SELECT RAISE(ABORT,'full'); END"));
        const auto rejected = turn("claude-rejected", "continue please", "claude");
        QCOMPARE(rejected.value("error_code").toString(), QString("journal_error"));
        QVERIFY(q.exec("DROP TRIGGER reject_prompt"));
        // The retry still tells Claude where the conversation so far is.
        QVERIFY(turn("claude-retry", "continue please", "claude").value("ok").toBool());
        // One "turn:" line per Claude turn, with the prompt it was given.
        const auto prompts = [&claudeLog] {
            QList<QByteArray> turns;
            QFile log(claudeLog);
            if (log.open(QIODevice::ReadOnly))
                for (const auto& line : log.readAll().split('\n'))
                    if (line.startsWith("turn:"))
                        turns.append(line);
            return turns;
        };
        QTRY_COMPARE_WITH_TIMEOUT(prompts().size(), qsizetype(1), 5000);
        QVERIFY2(prompts().first().contains("[FaifoCode handoff]"), prompts().first().constData());
        QCOMPARE(eventCount(journal.eventsAfter(seed.id, 1, 0), "session.provider_changed"), 1);
        // Delivered once: the next Claude turn carries no second note.
        QTRY_COMPARE_WITH_TIMEOUT(journal.sessions().first().state, QString("ready"), 5000);
        QVERIFY(turn("claude-next", "and more", "claude").value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(prompts().size(), qsizetype(2), 5000);
        QVERIFY(!prompts().last().contains("[FaifoCode handoff]"));
    }
    void failedProviderSwitchStaysWithThePreviousProvider() {
        QTemporaryDir dir;
        const auto path = dir.filePath("journal.sqlite3");
        const auto codexPath = dir.filePath(fixtureName("fake-codex"));
        const auto claudePath = dir.filePath(fixtureName("fake-claude"));
        QVERIFY(writeFakeCodex(codexPath, dir.filePath("codex.log")));
        QVERIFY(writeFakeClaude(claudePath, dir.filePath("claude.log")));
        LocalJournal journal(path);
        StoredSession seed;
        seed.id = "switch-rollback";
        seed.generation = 1;
        seed.worktreePath = dir.path();
        seed.adapter = "codex";
        seed.state = "idle";
        QVERIFY(journal.upsertSession(seed));
        CodexAdapter codex(codexPath);
        ClaudeAdapter claude(claudePath);
        SessionHost host(&journal, &codex, &claude);
        const auto stop = qScopeGuard([&] {
            codex.stop();
            claude.stop();
        });
        const auto turn = [&](const QString& messageId, const QString& provider) {
            auto submitted = request(messageId, seed.id);
            submitted.insert("payload",
                             QJsonObject{{"prompt", "hello"},
                                         {"client_message_id", messageId},
                                         {"options", QJsonObject{{"provider", provider}}}});
            return host.handleCommand(submitted, "desktop-test");
        };
        QVERIFY(turn("codex-turn", "codex").value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(journal.sessions().first().state, QString("ready"), 5000);
        const QString thread = journal.sessions().first().threadId;
        QVERIFY(!thread.isEmpty());
        auto db = journalConnection(path);
        QVERIFY(db.isOpen());
        QSqlQuery q(db);
        QVERIFY(
            q.exec("CREATE TRIGGER reject_switch BEFORE INSERT ON events WHEN "
                   "NEW.event_type='session.provider_changed' BEGIN SELECT RAISE(ABORT,'full'); "
                   "END"));
        QCOMPARE(turn("claude-rejected", "claude").value("error_code").toString(),
                 QString("handoff_failed"));
        QVERIFY(q.exec("DROP TRIGGER reject_switch"));
        // Nothing was journaled, so the next Codex turn continues the same Codex thread.
        QVERIFY(turn("codex-again", "codex").value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(eventCount(journal.eventsAfter(seed.id, 1, 0), "turn.completed"),
                                  2, 5000);
        QCOMPARE(eventCount(journal.eventsAfter(seed.id, 1, 0), "session.provider_changed"), 0);
        QCOMPARE(journal.sessions().first().adapter, QString("codex"));
        QCOMPARE(journal.sessions().first().threadId, thread);
    }
    void providerRejectedStartKeepsTheHandoff() {
        QTemporaryDir dir;
        const auto codexPath = dir.filePath(fixtureName("fake-codex"));
        const auto claudePath = dir.filePath(fixtureName("fake-claude"));
        const auto claudeLog = dir.filePath("claude.log");
        QVERIFY(writeFakeCodex(codexPath, dir.filePath("codex.log")));
        QVERIFY(writeFakeClaude(claudePath, claudeLog));
        LocalJournal journal(dir.filePath("journal.sqlite3"));
        StoredSession seed;
        seed.id = "handoff-provider-retry";
        seed.generation = 1;
        seed.worktreePath = dir.path();
        seed.adapter = "codex";
        seed.state = "idle";
        QVERIFY(journal.upsertSession(seed));
        CodexAdapter codex(codexPath);
        ClaudeAdapter claude(claudePath);
        SessionHost host(&journal, &codex, &claude);
        const auto stop = qScopeGuard([&] {
            codex.stop();
            claude.stop();
        });
        const auto turn = [&](const QString& messageId, const QString& prompt,
                              const QString& provider) {
            auto submitted = request(messageId, seed.id);
            submitted.insert("payload",
                             QJsonObject{{"prompt", prompt},
                                         {"client_message_id", messageId},
                                         {"options", QJsonObject{{"provider", provider}}}});
            return host.handleCommand(submitted, "desktop-test");
        };
        const auto prompts = [&claudeLog] {
            QList<QByteArray> turns;
            QFile log(claudeLog);
            if (log.open(QIODevice::ReadOnly))
                for (const auto& line : log.readAll().split('\n'))
                    if (line.startsWith("turn:"))
                        turns.append(line);
            return turns;
        };
        QVERIFY(turn("codex-turn", "hello", "codex").value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(journal.sessions().first().state, QString("ready"), 5000);
        // The journal accepts the switch and the prompt, then Claude refuses to start the turn.
        QVERIFY(turn("claude-refused", "fail-start", "claude").value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(journal.sessions().first().state, QString("failed"), 5000);
        QVERIFY(prompts().isEmpty());
        // The retry still tells Claude where the conversation so far is, once.
        QVERIFY(turn("claude-retry", "continue please", "claude").value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(prompts().size(), qsizetype(1), 5000);
        QVERIFY2(prompts().first().contains("[FaifoCode handoff]"), prompts().first().constData());
        QTRY_COMPARE_WITH_TIMEOUT(journal.sessions().first().state, QString("ready"), 5000);
        QVERIFY(turn("claude-next", "and more", "claude").value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(prompts().size(), qsizetype(2), 5000);
        QVERIFY(!prompts().last().contains("[FaifoCode handoff]"));
        QCOMPARE(eventCount(journal.eventsAfter(seed.id, 1, 0), "session.provider_changed"), 1);
    }
    void codexReconnectPreservesTurnAndStagedImage() {
        QTemporaryDir dir;
        const auto executable = dir.filePath(fixtureName("fake-codex"));
        const auto providerLog = dir.filePath("provider.log");
        QVERIFY(writeFakeCodex(executable, providerLog));
        LocalJournal journal(dir.filePath("journal.sqlite3"));
        StoredSession seed;
        seed.id = "reconnecting";
        seed.generation = 1;
        seed.worktreePath = dir.path();
        seed.adapter = "codex";
        seed.state = "idle";
        QVERIFY(journal.upsertSession(seed));
        const QString attachmentId = "screenshot";
        const auto png = QByteArray::fromBase64("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0"
                                                "lEQVR42mP8/x8AAwMCAO+aWQ0AAAAASUVORK5CYII=");
        const auto digest =
            QString::fromLatin1(QCryptographicHash::hash(png, QCryptographicHash::Sha256).toHex());
        QVERIFY(journal.beginAttachment(seed.id, 1, attachmentId, 0, "test.png", "image/png",
                                        png.size(), 1, digest));
        QVERIFY(journal.appendAttachmentChunk(seed.id, 1, attachmentId, 1, 0, png, digest));
        QVERIFY(journal.commitAttachment(seed.id, 1, attachmentId, 1));
        CodexAdapter adapter(executable);
        SessionHost host(&journal, &adapter);
        const auto stop = qScopeGuard([&] { adapter.stop(); });

        QJsonObject reconnect;
        QString imagePath;
        connect(&host, &SessionHost::eventReady, &host, [&](const QJsonObject& event) {
            if (event.value("event_type") == "turn.completed") {
                // Completion is published before cleanup. This checks that the reconnect
                // left the original image available until the provider finished.
                QVERIFY(QFileInfo::exists(imagePath));
                QCOMPARE(journal.attachment(seed.id, 1, attachmentId).status, QString("ready"));
                QCOMPARE(event.value("payload").toObject().value("status"),
                         QJsonValue("completed"));
            }
            if (event.value("event_type") != "runtime.error")
                return;
            reconnect = event.value("payload").toObject();
            QCOMPARE(reconnect.value("will_retry"), QJsonValue(true));
            QCOMPARE(journal.sessions().first().state, QString("running"));
            QCOMPARE(journal.attachment(seed.id, 1, attachmentId).status, QString("ready"));
            QFile log(providerLog);
            QVERIFY(log.open(QIODevice::ReadOnly));
            // The fake writes text mode, so its lines end in CRLF on Windows.
            for (const auto& line : log.readAll().replace("\r\n", "\n").split('\n'))
                if (line.startsWith("image:"))
                    imagePath = QString::fromUtf8(line.mid(6));
            QFile image(imagePath);
            QVERIFY(image.open(QIODevice::ReadOnly));
            QCOMPARE(image.readAll(), png);
            QSqlQuery running(journalConnection(journal.databasePath()));
            QVERIFY(
                running.exec("SELECT running FROM activity_items WHERE item_id='running-tool'"));
            QVERIFY(running.next());
            QCOMPARE(running.value(0).toInt(), 1);
        });
        auto submitted = request("original-message", seed.id);
        submitted.insert("payload", QJsonObject{{"prompt", "reconnect-image"},
                                                {"attachment_ids", QJsonArray{attachmentId}}});
        QVERIFY(host.handleCommand(submitted, "desktop-test").value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(journal.sessions().first().state, QString("ready"), 5000);
        QVERIFY(!reconnect.isEmpty());
        QVERIFY(!imagePath.isEmpty());
        QVERIFY(!QFileInfo::exists(imagePath));
        QVERIFY(journal.attachment(seed.id, 1, attachmentId).id.isEmpty());
        const auto history = journal.eventsAfter(seed.id, 1, 0);
        QCOMPARE(eventCount(history, "user.message"), 1);
        QCOMPARE(eventCount(history, "runtime.error"), 1);
        QCOMPARE(eventCount(history, "turn.completed"), 1);
    }

    void finalErrorEndsItsApprovals() {
        QTemporaryDir dir;
        const auto executable = dir.filePath(fixtureName("fake-codex"));
        const auto providerLog = dir.filePath("provider.log");
        QVERIFY(writeFakeCodex(executable, providerLog));
        LocalJournal journal(dir.filePath("journal.sqlite3"));
        StoredSession seed;
        seed.id = "approval-after-error";
        seed.generation = 1;
        seed.worktreePath = dir.path();
        seed.adapter = "codex";
        seed.state = "idle";
        QVERIFY(journal.upsertSession(seed));
        CodexAdapter adapter(executable);
        SessionHost host(&journal, &adapter);
        const auto stop = qScopeGuard([&] { adapter.stop(); });
        const auto command = [&](const QString& type, const QString& messageId,
                                 const QJsonObject& payload) {
            auto submitted = request(messageId, seed.id);
            submitted.insert("message_type", type);
            submitted.insert("payload", payload);
            return host.handleCommand(submitted, "desktop-test");
        };
        QVERIFY(command("session.start_turn", "turn",
                        {{"prompt", "approve"}, {"client_message_id", "turn"}})
                    .value("ok")
                    .toBool());
        const auto pending = [&] {
            return command("session.pending_approvals", "pending", {})
                .value("pending_approvals")
                .toArray();
        };
        QTRY_COMPARE_WITH_TIMEOUT(pending().size(), qsizetype(1), 5000);
        const QString approvalId = pending().first().toObject().value("approval_id").toString();
        const auto active = journal.sessions().first();
        QVERIFY(!active.turnId.isEmpty());
        const auto error = [&](const QString& turnId, bool willRetry) {
            emit adapter.notificationReceived(
                "error", {{"threadId", active.threadId},
                          {"turnId", turnId},
                          {"willRetry", willRetry},
                          {"error", QJsonObject{{"message", "stream failed"}}}});
        };
        // A retried error and a final error of an earlier turn leave the approval waiting.
        error(active.turnId, true);
        error("earlier-turn", false);
        QCOMPARE(pending().size(), qsizetype(1));
        QCOMPARE(eventCount(journal.eventsAfter(seed.id, 1, 0), "runtime.error"), 1);
        // The final error ends the turn without turn/completed; its approval ends with it, so
        // a client answering as soon as it hears of the error is refused.
        QJsonObject atError;
        const auto boundary =
            connect(&host, &SessionHost::eventReady, &host, [&](const QJsonObject& event) {
                if (event.value("event_type") == "runtime.error" && atError.isEmpty())
                    atError = command("approval.resolve", "at-error",
                                      {{"approval_id", approvalId},
                                       {"resolution", QJsonObject{{"decision", "accept"}}}});
            });
        error(active.turnId, false);
        disconnect(boundary);
        QVERIFY(!atError.isEmpty());
        QVERIFY2(!atError.value("ok").toBool(), qPrintable(QJsonDocument(atError).toJson()));
        QCOMPARE(pending().size(), qsizetype(0));
        const auto late = command(
            "approval.resolve", "late",
            {{"approval_id", approvalId}, {"resolution", QJsonObject{{"decision", "accept"}}}});
        QVERIFY2(!late.value("ok").toBool(), qPrintable(QJsonDocument(late).toJson()));
        // A request for the failed turn that arrives afterwards, with or without its turn id,
        // is declined instead of offered.
        const auto declines = [&] {
            int count = 0;
            for (const QJsonValue& event : journal.eventsAfter(seed.id, 1, 0))
                if (event.toObject().value("event_type") == "provider.request_declined" &&
                    event.toObject().value("payload").toObject().value("reason") == "stale_turn")
                    ++count;
            return count;
        };
        for (const QString& turnId : {active.turnId, QString()}) {
            emit adapter.requestReceived("after-error-" + turnId,
                                         "item/commandExecution/requestApproval",
                                         {{"threadId", active.threadId},
                                          {"turnId", turnId},
                                          {"itemId", "after-error-" + turnId},
                                          {"command", "echo"}});
            QCOMPARE(pending().size(), qsizetype(0));
        }
        QCOMPARE(declines(), 2);
        QTest::qWait(100);
        QFile log(providerLog);
        QVERIFY(log.open(QIODevice::ReadOnly));
        QVERIFY(!log.readAll().contains("approval:accept"));
        // The turn that follows is not fenced.
        emit adapter.notificationReceived(
            "turn/completed", {{"threadId", active.threadId},
                               {"turn", QJsonObject{{"id", active.turnId}, {"status", "failed"}}}});
        QVERIFY(command("session.start_turn", "next-turn",
                        {{"prompt", "hang"}, {"client_message_id", "next-turn"}})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(journal.sessions().first().state, QString("running"), 5000);
        const auto next = journal.sessions().first();
        QVERIFY(!next.turnId.isEmpty() && next.turnId != active.turnId);
        emit adapter.requestReceived("next-turn-request", "item/commandExecution/requestApproval",
                                     {{"threadId", next.threadId},
                                      {"turnId", next.turnId},
                                      {"itemId", "next-turn-command"},
                                      {"command", "echo"}});
        QCOMPARE(pending().size(), qsizetype(1));
    }

    void approvalsEndWithTheirTurn() {
        QTemporaryDir dir;
        const auto executable = dir.filePath(fixtureName("fake-codex"));
        const auto providerLog = dir.filePath("provider.log");
        QVERIFY(writeFakeCodex(executable, providerLog));
        LocalJournal journal(dir.filePath("journal.sqlite3"));
        StoredSession seed;
        seed.id = "approval-after-turn";
        seed.generation = 1;
        seed.worktreePath = dir.path();
        seed.adapter = "codex";
        seed.state = "idle";
        QVERIFY(journal.upsertSession(seed));
        CodexAdapter adapter(executable);
        SessionHost host(&journal, &adapter);
        const auto stop = qScopeGuard([&] { adapter.stop(); });
        const auto command = [&](const QString& type, const QString& messageId,
                                 const QJsonObject& payload) {
            auto submitted = request(messageId, seed.id);
            submitted.insert("message_type", type);
            submitted.insert("payload", payload);
            return host.handleCommand(submitted, "desktop-test");
        };
        QVERIFY(command("session.start_turn", "turn",
                        {{"prompt", "approve"}, {"client_message_id", "turn"}})
                    .value("ok")
                    .toBool());
        const auto pending = [&] {
            return command("session.pending_approvals", "pending", {})
                .value("pending_approvals")
                .toArray();
        };
        QTRY_COMPARE_WITH_TIMEOUT(pending().size(), qsizetype(1), 5000);
        const QString approvalId = pending().first().toObject().value("approval_id").toString();
        QVERIFY(!approvalId.isEmpty());
        const auto active = journal.sessions().first();
        // A client that hears of the completion answers at once; the turn is already over.
        QJsonObject atCompletion;
        const auto boundary =
            connect(&host, &SessionHost::eventReady, &host, [&](const QJsonObject& event) {
                if (event.value("event_type") == "turn.completed" && atCompletion.isEmpty())
                    atCompletion = command("approval.resolve", "at-completion",
                                           {{"approval_id", approvalId},
                                            {"resolution", QJsonObject{{"decision", "accept"}}}});
            });
        // The provider ends the turn without waiting for the answer (it failed or gave up).
        emit adapter.notificationReceived(
            "turn/completed", {{"threadId", active.threadId},
                               {"turn", QJsonObject{{"id", active.turnId}, {"status", "failed"}}}});
        disconnect(boundary);
        QCOMPARE(journal.sessions().first().state, QString("failed"));
        QVERIFY(!atCompletion.isEmpty());
        QVERIFY2(!atCompletion.value("ok").toBool(),
                 qPrintable(QJsonDocument(atCompletion).toJson()));
        // Its approval ended with it: nobody is offered it, and a late answer is refused.
        QTRY_COMPARE_WITH_TIMEOUT(pending().size(), qsizetype(0), 2000);
        const auto late = command(
            "approval.resolve", "late",
            {{"approval_id", approvalId}, {"resolution", QJsonObject{{"decision", "accept"}}}});
        QVERIFY2(!late.value("ok").toBool(), qPrintable(QJsonDocument(late).toJson()));
        QFile log(providerLog);
        QVERIFY(log.open(QIODevice::ReadOnly));
        QVERIFY(!log.readAll().contains("approval:accept"));

        // During the next turn, a request naming the ended turn is declined, not offered.
        QVERIFY(command("session.start_turn", "next-turn",
                        {{"prompt", "hang"}, {"client_message_id", "next-turn"}})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(journal.sessions().first().state, QString("running"), 5000);
        const auto next = journal.sessions().first();
        QVERIFY(!next.turnId.isEmpty() && next.turnId != active.turnId);
        const auto commandRequest = [&](const QString& turnId) {
            return QJsonObject{{"threadId", next.threadId},
                               {"turnId", turnId},
                               {"itemId", "command-" + turnId},
                               {"command", "echo"}};
        };
        emit adapter.requestReceived("old-turn-request", "item/commandExecution/requestApproval",
                                     commandRequest(active.turnId));
        QCOMPARE(pending().size(), qsizetype(0));
        QJsonObject declined;
        for (const QJsonValue& event : journal.eventsAfter(seed.id, 1, 0))
            if (event.toObject().value("event_type") == "provider.request_declined")
                declined = event.toObject().value("payload").toObject();
        QCOMPARE(declined.value("reason").toString(), QString("stale_turn"));
        // The running turn's own request is offered as before.
        emit adapter.requestReceived("next-turn-request", "item/commandExecution/requestApproval",
                                     commandRequest(next.turnId));
        QCOMPARE(pending().size(), qsizetype(1));
    }
    void claudeApprovalsEndWithTheirTurn() {
        QTemporaryDir dir;
        const auto codexPath = dir.filePath(fixtureName("fake-codex"));
        const auto claudePath = dir.filePath(fixtureName("fake-claude"));
        QVERIFY(writeFakeCodex(codexPath, dir.filePath("codex.log")));
        QVERIFY(writeFakeClaude(claudePath, dir.filePath("claude.log")));
        LocalJournal journal(dir.filePath("journal.sqlite3"));
        StoredSession seed;
        seed.id = "claude-approval-after-turn";
        seed.generation = 1;
        seed.worktreePath = dir.path();
        seed.adapter = "claude";
        seed.state = "idle";
        QVERIFY(journal.upsertSession(seed));
        CodexAdapter codex(codexPath);
        ClaudeAdapter claude(claudePath);
        SessionHost host(&journal, &codex, &claude);
        const auto stop = qScopeGuard([&] {
            codex.stop();
            claude.stop();
        });
        const auto command = [&](const QString& type, const QString& messageId,
                                 const QJsonObject& payload) {
            auto submitted = request(messageId, seed.id);
            submitted.insert("message_type", type);
            submitted.insert("payload", payload);
            return host.handleCommand(submitted, "desktop-test");
        };
        QVERIFY(command("session.start_turn", "turn",
                        {{"prompt", "needs-approval"},
                         {"client_message_id", "turn"},
                         {"options", QJsonObject{{"provider", "claude"}}}})
                    .value("ok")
                    .toBool());
        const auto pending = [&] {
            return command("session.pending_approvals", "pending", {})
                .value("pending_approvals")
                .toArray();
        };
        QTRY_COMPARE_WITH_TIMEOUT(pending().size(), qsizetype(1), 5000);
        const QString approvalId = pending().first().toObject().value("approval_id").toString();
        QJsonObject atCompletion;
        const auto boundary =
            connect(&host, &SessionHost::eventReady, &host, [&](const QJsonObject& event) {
                if (event.value("event_type") == "turn.completed" && atCompletion.isEmpty())
                    atCompletion = command("approval.resolve", "at-completion",
                                           {{"approval_id", approvalId},
                                            {"resolution", QJsonObject{{"decision", "accept"}}}});
            });
        emit claude.canonicalEvent(seed.id, "turn.completed", {{"status", "failed"}});
        disconnect(boundary);
        QVERIFY(!atCompletion.isEmpty());
        QVERIFY(!atCompletion.value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(pending().size(), qsizetype(0), 2000);
        QVERIFY(!command("approval.resolve", "late",
                         {{"approval_id", approvalId},
                          {"resolution", QJsonObject{{"decision", "accept"}}}})
                     .value("ok")
                     .toBool());
    }
    // A turn or a helper that ends mid-compaction must not leave its item running.
    void aCompactionLeftOpenIsClosedWithItsTurn_data() {
        QTest::addColumn<QString>("end");
        QTest::addColumn<QString>("status");
        QTest::addColumn<QString>("closed");
        QTest::newRow("failed turn") << "turn.completed" << "failed" << "failed";
        QTest::newRow("stopped turn") << "turn.completed" << "interrupted" << "interrupted";
        QTest::newRow("helper gone") << "runtime.stopped" << "" << "failed";
    }
    void aCompactionLeftOpenIsClosedWithItsTurn() {
        QFETCH(QString, end);
        QFETCH(QString, status);
        QFETCH(QString, closed);
        QTemporaryDir dir;
        const auto codexPath = dir.filePath(fixtureName("fake-codex"));
        const auto claudePath = dir.filePath(fixtureName("fake-claude"));
        QVERIFY(writeFakeCodex(codexPath, dir.filePath("codex.log")));
        QVERIFY(writeFakeClaude(claudePath, dir.filePath("claude.log")));
        LocalJournal journal(dir.filePath("journal.sqlite3"));
        StoredSession seed;
        seed.id = "claude-open-compaction";
        seed.generation = 1;
        seed.worktreePath = dir.path();
        seed.adapter = "claude";
        seed.state = "idle";
        QVERIFY(journal.upsertSession(seed));
        CodexAdapter codex(codexPath);
        ClaudeAdapter claude(claudePath);
        SessionHost host(&journal, &codex, &claude);
        const auto stop = qScopeGuard([&] {
            codex.stop();
            claude.stop();
        });
        auto submitted = request("turn", seed.id);
        submitted.insert("message_type", "session.start_turn");
        submitted.insert("payload", QJsonObject{{"prompt", "hang"},
                                                {"client_message_id", "turn"},
                                                {"options", QJsonObject{{"provider", "claude"}}}});
        QVERIFY(host.handleCommand(submitted, "desktop-test").value("ok").toBool());
        QStringList seen;
        connect(&host, &SessionHost::eventReady, &host, [&](const QJsonObject& event) {
            const auto type = event.value("event_type").toString();
            const auto item = event.value("payload").toObject().value("item").toObject();
            if (item.value("type") == "contextCompaction")
                seen.append(type + ":" + item.value("status").toString());
            else if (type == end)
                seen.append(type);
        });
        const QJsonObject item{
            {"id", "c1"}, {"type", "contextCompaction"}, {"status", "inProgress"}};
        QTRY_VERIFY(journal.sessions().first().state == "running");
        emit claude.canonicalEvent(seed.id, "item.started", {{"item_id", "c1"}, {"item", item}});
        emit claude.canonicalEvent(
            seed.id, end, status.isEmpty() ? QJsonObject{} : QJsonObject{{"status", status}});
        QTRY_COMPARE(seen,
                     (QStringList{"item.started:inProgress", "item.completed:" + closed, end}));
    }
    // The words and signature a thought arrives with must be in neither the journal nor what the
    // phone is sent, so this feeds them to the real Claude helper and follows its events through.
    void aThoughtsTextReachesNeitherTheJournalNorThePhone() {
#ifndef FAIFOCODE_TEST_NODE
        QSKIP("Node.js runs the Claude helper");
#else
        const auto helper =
            QUrl::fromLocalFile(QStringLiteral(FAIFOCODE_TEST_CLAUDE_TRANSCRIPT)).toString();
        const auto script = QStringLiteral(R"JS(
import { ClaudeTranscript } from "%1";
const transcript = new ClaudeTranscript("turn-1",
  (type, payload) => console.log(JSON.stringify({ type, payload })));
const stream = (event) => transcript.accept({ type: "stream_event", event });
stream({ type: "message_start", message: { id: "msg_a" } });
stream({ type: "content_block_start", index: 0,
  content_block: { type: "thinking", thinking: "SECRET-thought", signature: "SECRET-signature" } });
stream({ type: "content_block_delta", index: 0,
  delta: { type: "thinking_delta", thinking: "SECRET-more" } });
stream({ type: "content_block_delta", index: 0,
  delta: { type: "signature_delta", signature: "SECRET-signature" } });
transcript.accept({ type: "assistant", message: { id: "msg_a",
  content: [{ type: "thinking", thinking: "SECRET-thought", signature: "SECRET-signature" }] } });
stream({ type: "content_block_stop", index: 0 });
stream({ type: "content_block_start", index: 1,
  content_block: { type: "redacted_thinking", data: "SECRET-redacted" } });
stream({ type: "content_block_stop", index: 1 });
transcript.finish();
)JS")
                                .arg(helper);
        QProcess node;
        node.start(QStringLiteral(FAIFOCODE_TEST_NODE),
                   {QStringLiteral("--input-type=module"), QStringLiteral("-e"), script});
        QVERIFY(node.waitForFinished(30000));
        QVERIFY2(node.exitCode() == 0, node.readAllStandardError().constData());
        const auto published = node.readAllStandardOutput().trimmed().split('\n');
        QCOMPARE(published.size(), 4);

        QTemporaryDir dir;
        const auto codexPath = dir.filePath(fixtureName("fake-codex"));
        const auto claudePath = dir.filePath(fixtureName("fake-claude"));
        QVERIFY(writeFakeCodex(codexPath, dir.filePath("codex.log")));
        QVERIFY(writeFakeClaude(claudePath, dir.filePath("claude.log")));
        LocalJournal journal(dir.filePath("journal.sqlite3"));
        StoredSession seed;
        seed.id = "claude-private-thought";
        seed.generation = 1;
        seed.worktreePath = dir.path();
        seed.adapter = "claude";
        seed.state = "idle";
        QVERIFY(journal.upsertSession(seed));
        CodexAdapter codex(codexPath);
        ClaudeAdapter claude(claudePath);
        SessionHost host(&journal, &codex, &claude);
        const auto stop = qScopeGuard([&] {
            codex.stop();
            claude.stop();
        });
        auto submitted = request("turn", seed.id);
        submitted.insert("message_type", "session.start_turn");
        submitted.insert("payload", QJsonObject{{"prompt", "hang"},
                                                {"client_message_id", "turn"},
                                                {"options", QJsonObject{{"provider", "claude"}}}});
        QVERIFY(host.handleCommand(submitted, "desktop-test").value("ok").toBool());
        QTRY_VERIFY(journal.sessions().first().state == "running");
        for (const auto& line : published) {
            const auto event = QJsonDocument::fromJson(line).object();
            emit claude.canonicalEvent(seed.id, event.value("type").toString(),
                                       event.value("payload").toObject());
        }
        const auto thoughts = [&] {
            QList<QJsonObject> found;
            for (const auto& value : journal.eventsAfter(seed.id, 1, 0)) {
                const auto event = value.toObject();
                const auto item = event.value("payload").toObject().value("item").toObject();
                if (item.value("type") == "reasoning")
                    found.append(event);
            }
            return found;
        };
        QTRY_COMPARE(thoughts().size(), 4);
        const auto journaled = journal.eventsAfter(seed.id, 1, 0);
        QVERIFY(!QJsonDocument(journaled).toJson().contains("SECRET"));
        for (const auto& event : thoughts()) {
            const auto projected = projectEventPayloadForCloud(event.value("event_type").toString(),
                                                               event.value("payload").toObject());
            QCOMPARE(projected.value("transcript").toString(), QStringLiteral("hidden"));
            QVERIFY(!QJsonDocument(projected).toJson().contains("SECRET"));
        }
#endif
    }
    void claudeBackgroundTaskKeepsItsApprovals() {
        QTemporaryDir dir;
        const auto codexPath = dir.filePath(fixtureName("fake-codex"));
        const auto claudePath = dir.filePath(fixtureName("fake-claude"));
        QVERIFY(writeFakeCodex(codexPath, dir.filePath("codex.log")));
        QVERIFY(writeFakeClaude(claudePath, dir.filePath("claude.log")));
        LocalJournal journal(dir.filePath("journal.sqlite3"));
        StoredSession seed;
        seed.id = "claude-background-approval";
        seed.generation = 1;
        seed.worktreePath = dir.path();
        seed.adapter = "claude";
        seed.state = "idle";
        QVERIFY(journal.upsertSession(seed));
        CodexAdapter codex(codexPath);
        ClaudeAdapter claude(claudePath);
        SessionHost host(&journal, &codex, &claude);
        const auto stop = qScopeGuard([&] {
            codex.stop();
            claude.stop();
        });
        const auto command = [&](const QString& type, const QString& messageId,
                                 const QJsonObject& payload) {
            auto submitted = request(messageId, seed.id);
            submitted.insert("message_type", type);
            submitted.insert("payload", payload);
            return host.handleCommand(submitted, "desktop-test");
        };
        QVERIFY(command("session.start_turn", "turn",
                        {{"prompt", "needs-approval"},
                         {"client_message_id", "turn"},
                         {"options", QJsonObject{{"provider", "claude"}}}})
                    .value("ok")
                    .toBool());
        const auto pending = [&] {
            return command("session.pending_approvals", "pending", {})
                .value("pending_approvals")
                .toArray();
        };
        QTRY_COMPARE_WITH_TIMEOUT(pending().size(), qsizetype(1), 5000);
        // A background task outlives its turn and may still be waiting for this answer.
        emit claude.canonicalEvent(
            seed.id, "tasks.changed",
            {{"tasks", QJsonArray{QJsonObject{
                           {"task_id", "shell-1"}, {"kind", "shell"}, {"status", "running"}}}}});
        emit claude.canonicalEvent(seed.id, "turn.completed", {{"status", "completed"}});
        QCOMPARE(pending().size(), qsizetype(1));
    }
};
QTEST_GUILESS_MAIN(TurnAcceptanceTest)
#include "TurnAcceptanceTest.moc"
