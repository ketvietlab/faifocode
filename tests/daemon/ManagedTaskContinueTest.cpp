#include "FakeCodex.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "storage/BackgroundTaskLedger.h"
#include "storage/LocalJournal.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QScopeGuard>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

// ADR 0143 §1: background_task_continue gives an ended agent job's child its next job.
using namespace faifocode::daemon;

namespace {
QString taskId(const QJsonObject& reply) {
    return reply.value("task").toObject().value("task_id").toString();
}
BackgroundTaskIntent agentIntent(const QString& key, const QJsonObject& metadata = {}) {
    return {{"owner", 1, "turn"},
            key,
            "agent",
            "Review",
            QByteArray("fingerprint-") + key.toUtf8(),
            60000,
            metadata};
}
QJsonObject continuing(const QString& earlier, const QString& child) {
    return {{"continues_task_id", earlier},
            {"continued_child_session_id", child},
            {"continued_child_generation", 1}};
}
// Approves, claims, reserves and runs an agent job; returns its child.
QString runChild(BackgroundTaskLedger& ledger, QSqlDatabase database, const QString& id) {
    BackgroundTaskChange approve;
    approve.state = "queued";
    approve.permissionApproved = true;
    if (!ledger.change(id, 1, approve).value("ok").toBool() || taskId(ledger.claimNext()) != id)
        return {};
    const auto reserved = ledger.reserveChild(id, 3);
    const auto identity = reserved.value("task").toObject().value("execution_identity").toObject();
    const auto child = identity.value("child_session_id").toString();
    QSqlQuery query(database);
    query.prepare("INSERT OR IGNORE INTO sessions VALUES(?,1)");
    query.addBindValue(child);
    if (child.isEmpty() || !query.exec())
        return {};
    BackgroundTaskChange running;
    running.state = "running";
    running.handshakeCommitted = true;
    running.executionIdentity = identity;
    return ledger.change(id, 4, running).value("ok").toBool() ? child : QString();
}
bool complete(BackgroundTaskLedger& ledger, const QString& id) {
    BackgroundTaskChange done;
    done.state = "completed";
    done.cleanupConfirmed = true;
    return ledger.change(id, 5, done).value("ok").toBool();
}

QJsonObject command(SessionHost& host, const QString& type, const QJsonObject& payload) {
    auto result = std::make_shared<QJsonObject>();
    host.handleCommandDeferred({{"message_id", QUuid::createUuid().toString()},
                                {"message_type", type},
                                {"session_id", "owner"},
                                {"session_generation", 1},
                                {"payload", payload}},
                               "local-test",
                               [result](const QJsonObject& reply) { *result = reply; });
    QElapsedTimer timer;
    timer.start();
    while (result->isEmpty() && timer.elapsed() < 6000)
        QTest::qWait(10);
    return *result;
}
QJsonObject task(SessionHost& host, const QString& id) {
    return command(host, "session.task.get", {{"task_id", id}}).value("task").toObject();
}
// Provider turns by conversation thread.
QHash<QString, int> turnsByThread(const QString& path) {
    QFile file(path);
    QHash<QString, int> turns;
    if (file.open(QIODevice::ReadOnly))
        for (const auto& line : file.readAll().split('\n'))
            if (line.startsWith("turn:"))
                ++turns[QString::fromUtf8(line.mid(5).trimmed())];
    return turns;
}
QString childThread(const LocalJournal& journal, const QString& child) {
    for (const auto& session : journal.sessions())
        if (session.id == child)
            return session.threadId;
    return {};
}
} // namespace

class ManagedTaskContinueTest final : public QObject {
    Q_OBJECT
  private slots:
    // A registry from before ADR 0143 linked each child once, with child_session_id UNIQUE.
    void anOlderChildTableKeepsItsLinksAndAcceptsMore() {
        const auto name = QUuid::createUuid().toString();
        {
            auto db = QSqlDatabase::addDatabase("QSQLITE", name);
            db.setDatabaseName(":memory:");
            QVERIFY(db.open());
            QSqlQuery query(db);
            QVERIFY(query.exec("CREATE TABLE managed_job_children(task_id TEXT PRIMARY KEY,"
                               "child_session_id TEXT NOT NULL UNIQUE,child_generation INTEGER "
                               "NOT NULL)"));
            QVERIFY(query.exec("INSERT INTO managed_job_children VALUES('first','child',1),"
                               "('elsewhere','other',1)"));
            BackgroundTaskLedger ledger(db);
            QString error;
            QVERIFY2(ledger.initialize(&error), qPrintable(error));
            QVERIFY(query.exec("SELECT sql FROM sqlite_master WHERE name='managed_job_children'"));
            QVERIFY(query.next());
            QVERIFY(!query.value(0).toString().contains("UNIQUE"));
            query.finish();
            QVERIFY(query.exec("SELECT count(*) FROM managed_job_children"));
            QVERIFY(query.next());
            QCOMPARE(query.value(0).toInt(), 2);
            query.finish();
            QVERIFY(query.exec("INSERT INTO managed_job_children VALUES('second','child',1)"));
            // The newest link names the child's job; neither job is in the registry here.
            QCOMPARE(ledger.linkedTask("child", 1).value("task_id"), "second");
            QCOMPARE(ledger.linkedTask("other", 1).value("task_id"), "elsewhere");
            QVERIFY(ledger.initialize(&error)); // the rebuild runs once
        }
        QSqlDatabase::removeDatabase(name);
    }

    void aContinuationLinksTheEarlierChildAndOnlyOneRunsAtATime() {
        const auto name = QUuid::createUuid().toString();
        {
            auto db = QSqlDatabase::addDatabase("QSQLITE", name);
            db.setDatabaseName(":memory:");
            QVERIFY(db.open());
            BackgroundTaskLedger ledger(db);
            QString error;
            QVERIFY(ledger.initialize(&error));
            QSqlQuery query(db);
            QVERIFY(query.exec(
                "CREATE TABLE IF NOT EXISTS sessions(id TEXT PRIMARY KEY,generation INTEGER)"));
            QVERIFY(query.exec("INSERT INTO sessions VALUES('owner',1),('other',1)"));
            const auto earlier = taskId(ledger.create(agentIntent("review")));
            const auto child = runChild(ledger, db, earlier);
            QVERIFY(!child.isEmpty());
            // The earlier job is still running.
            QCOMPARE(ledger.create(agentIntent("too-soon", continuing(earlier, child)))
                         .value("error_code"),
                     "invalid_state");
            QVERIFY(complete(ledger, earlier));

            auto foreign = agentIntent("foreign", continuing(earlier, child));
            foreign.owner = {"other", 1, "turn"};
            QCOMPARE(ledger.create(foreign).value("error_code"), "task_not_found");
            auto wrongChild = continuing(earlier, "someone-else");
            QCOMPARE(ledger.create(agentIntent("wrong-child", wrongChild)).value("error_code"),
                     "task_not_found");
            auto notAgent = agentIntent("not-agent", continuing(earlier, child));
            notAgent.kind = "process";
            QCOMPARE(ledger.create(notAgent).value("error_code"), "invalid_request");

            const auto created = ledger.create(agentIntent("fix", continuing(earlier, child)));
            QVERIFY2(created.value("ok").toBool(),
                     qPrintable(created.value("error_message").toString()));
            const auto next = taskId(created);
            QCOMPARE(created.value("task").toObject().value("continues_task_id"), earlier);
            // A second continuation waits for the first to end, even before it has a child.
            QCOMPARE(ledger.create(agentIntent("fix-again", continuing(earlier, child)))
                         .value("error_code"),
                     "child_busy");

            QCOMPARE(runChild(ledger, db, next), child);
            QCOMPARE(taskId(ledger.linkedTask(child, 1)), next);
            QCOMPARE(ledger.runtimeTask(next)
                         .value("execution_identity")
                         .toObject()
                         .value("child_session_id"),
                     child);
            // Work the child starts now belongs to the job it is running.
            auto descendant = agentIntent("descendant");
            descendant.owner = {child, 1, "turn"};
            descendant.kind = "process";
            const auto nested = ledger.create(descendant);
            QVERIFY(nested.value("ok").toBool());
            QCOMPARE(nested.value("task").toObject().value("parent_task_id"), next);
            QCOMPARE(ledger.create(agentIntent("while-running", continuing(next, child)))
                         .value("error_code"),
                     "invalid_state");
        }
        QSqlDatabase::removeDatabase(name);
    }

    void aGoneChildCannotBeContinuedOrReserved() {
        const auto name = QUuid::createUuid().toString();
        {
            auto db = QSqlDatabase::addDatabase("QSQLITE", name);
            db.setDatabaseName(":memory:");
            QVERIFY(db.open());
            BackgroundTaskLedger ledger(db);
            QString error;
            QVERIFY(ledger.initialize(&error));
            QSqlQuery query(db);
            QVERIFY(query.exec(
                "CREATE TABLE IF NOT EXISTS sessions(id TEXT PRIMARY KEY,generation INTEGER)"));
            QVERIFY(query.exec("INSERT INTO sessions VALUES('owner',1)"));
            const auto earlier = taskId(ledger.create(agentIntent("review")));
            const auto child = runChild(ledger, db, earlier);
            QVERIFY(complete(ledger, earlier));
            const auto next = taskId(ledger.create(agentIntent("fix", continuing(earlier, child))));
            QVERIFY(!next.isEmpty());
            BackgroundTaskChange approve;
            approve.state = "queued";
            approve.permissionApproved = true;
            QVERIFY(ledger.change(next, 1, approve).value("ok").toBool());
            QCOMPARE(taskId(ledger.claimNext()), next);
            // The child was deleted while the continuation waited.
            query.prepare("UPDATE sessions SET generation=2 WHERE id=?");
            query.addBindValue(child);
            QVERIFY(query.exec());
            QCOMPARE(ledger.reserveChild(next, 3).value("error_code"), "child_unavailable");
            QCOMPARE(taskId(ledger.linkedTask(child, 1)), earlier);
            QCOMPARE(
                ledger.create(agentIntent("later", continuing(earlier, child))).value("error_code"),
                "child_unavailable");
        }
        QSqlDatabase::removeDatabase(name);
    }

    void continueSendsTheSameChildItsNextJob() {
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        const auto log = directory.filePath("provider.log");
        QVERIFY(writeFakeCodex(directory.filePath(fixtureName("fake-codex")), log));
        LocalJournal journal(directory.filePath("journal.sqlite"));
        StoredSession owner;
        owner.id = "owner";
        owner.worktreePath = cwd;
        owner.adapter = "codex";
        owner.state = "ready";
        owner.executionPolicy = "full";
        QVERIFY(journal.upsertSession(owner));
        CodexAdapter adapter(directory.filePath(fixtureName("fake-codex")));
        SessionHost host(&journal, &adapter);
        const auto cleanup = qScopeGuard([&] { adapter.stop(); });
        const auto started = command(host, "session.task.start",
                                     {{"client_request_id", "review-request"},
                                      {"kind", "agent"},
                                      {"title", "Review the parser"},
                                      {"timeout_ms", 10000},
                                      {"on_completion", "notify"},
                                      {"execution_spec", QJsonObject{{"prompt", "Review it"}}}});
        QVERIFY2(started.value("ok").toBool(),
                 qPrintable(started.value("error_message").toString()));
        const auto earlier = taskId(started);
        const QJsonObject fix{{"client_request_id", "fix-request"},
                              {"task_id", earlier},
                              {"prompt", "Fix what you found"},
                              {"timeout_ms", 10000},
                              {"on_completion", "notify"}};
        QTRY_COMPARE_WITH_TIMEOUT(task(host, earlier).value("state"), "completed", 7000);
        const auto child = task(host, earlier)
                               .value("execution_identity")
                               .toObject()
                               .value("child_session_id")
                               .toString();
        QVERIFY(!child.isEmpty());

        const auto continued = command(host, "session.task.continue", fix);
        QVERIFY2(continued.value("ok").toBool(),
                 qPrintable(continued.value("error_message").toString()));
        const auto next = taskId(continued);
        QVERIFY(next != earlier);
        QCOMPARE(continued.value("task").toObject().value("continues_task_id"), earlier);
        QCOMPARE(continued.value("task").toObject().value("title"), "Review the parser");
        QTRY_COMPARE_WITH_TIMEOUT(task(host, next).value("state"), "completed", 7000);
        QCOMPARE(task(host, next).value("execution_identity").toObject().value("child_session_id"),
                 child);
        QCOMPARE(taskId(journal.backgroundTasks().linkedTask(child, 1)), next);
        QCOMPARE(command(host, "session.task.output", {{"task_id", next}}).value("output"),
                 "finished");
        // Both jobs ran in the child's one provider thread: it kept its context.
        const auto thread = childThread(journal, child);
        QVERIFY(!thread.isEmpty());
        QCOMPARE(turnsByThread(log).value(thread), 2);

        // The request key deduplicates as for a start; a changed request under it is refused.
        const auto retried = command(host, "session.task.continue", fix);
        QCOMPARE(taskId(retried), next);
        QVERIFY(retried.value("reused").toBool());
        auto changed = fix;
        changed.insert("prompt", "Fix something else");
        QCOMPARE(command(host, "session.task.continue", changed).value("error_code"),
                 "idempotency_conflict");
        // A start cannot reuse a continue's key.
        QCOMPARE(command(host, "session.task.start",
                         {{"client_request_id", "fix-request"},
                          {"kind", "agent"},
                          {"title", "Fix"},
                          {"timeout_ms", 10000},
                          {"execution_spec", QJsonObject{{"prompt", "Fix what you found"}}}})
                     .value("error_code"),
                 "idempotency_conflict");

        auto unknown = fix;
        unknown.insert("client_request_id", "unknown");
        unknown.insert("task_id", QUuid::createUuid().toString(QUuid::WithoutBraces));
        QCOMPARE(command(host, "session.task.continue", unknown).value("error_code"),
                 "task_not_found");
        auto configured = fix;
        configured.insert("client_request_id", "configured");
        configured.insert("model", "another-model");
        QCOMPARE(command(host, "session.task.continue", configured).value("error_code"),
                 "invalid_request");
        QCOMPARE(turnsByThread(log).value(thread), 2);
    }
};
QTEST_GUILESS_MAIN(ManagedTaskContinueTest)
#include "ManagedTaskContinueTest.moc"
