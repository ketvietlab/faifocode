#include "FakeCodex.h"
#include "LocalJobSupport.h"
#include "TaskCommands.h"
#include "providers/CodexAdapter.h"
#include "runtime/BackgroundTaskSummary.h"
#include "runtime/ManagedTaskBridge.h"
#include "runtime/SessionHost.h"
#include "storage/BackgroundTaskLedger.h"
#include "storage/LocalJournal.h"
#include "teams/Team.h"

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QScopeGuard>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>
#include <QtTest>

using namespace faifocode::daemon;

namespace {
QJsonObject command(SessionHost& host, const QString& type, const QJsonObject& payload = {},
                    const QString& owner = "owner") {
    auto result = std::make_shared<QJsonObject>();
    host.handleCommandDeferred({{"message_id", QUuid::createUuid().toString()},
                                {"message_type", type},
                                {"session_id", owner},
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
bool seed(LocalJournal& journal, const QString& cwd, const QString& id = "owner",
          const QString& policy = "full") {
    StoredSession owner;
    owner.id = id;
    owner.worktreePath = cwd;
    owner.adapter = "codex";
    owner.state = "ready";
    owner.executionPolicy = policy;
    return journal.upsertSession(owner);
}
QJsonObject process(const QString& cwd, const QJsonArray& argv) {
    return {{"client_request_id", "request"},
            {"kind", "process"},
            {"title", "Fixture task"},
            {"timeout_ms", 10000},
            {"execution_spec",
             QJsonObject{{"argv", argv}, {"cwd", cwd}, {"env_delta", QJsonObject{}}}}};
}
int turns(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return 0;
    int count = 0;
    for (const auto& line : file.readAll().split('\n'))
        if (line.startsWith("turn:"))
            ++count;
    return count;
}
QJsonObject task(SessionHost& host, const QString& id, const QString& owner = "owner") {
    return command(host, "session.task.get", {{"task_id", id}}, owner).value("task").toObject();
}
bool git(const QString& directory, const QStringList& args) {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start("git",
                  QStringList{"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid",
                              "-c", "commit.gpgsign=false"} +
                      args);
    return process.waitForFinished(10000) && process.exitStatus() == QProcess::NormalExit &&
           process.exitCode() == 0;
}
} // namespace

class ManagedTaskHostTest final : public QObject {
    Q_OBJECT
  private slots:
    // ADR 0127 §8: the owner summary counts every live job, names the first for its title, and
    // leaves out a job stopping toward cancellation (no wake follows).
    void ownerSummaryCountsWhatTheTurnWaitsOn() {
        QList<QJsonObject> managed;
        for (int i = 0; i < 20; ++i)
            managed.append(
                {{"state", i < 15 ? "queued" : "running"}, {"title", QString("Job %1").arg(i)}});
        managed.append({{"state", "stopping"}, {"terminal_target", "cancelled"}, {"title", "x"}});
        managed.append({{"state", "stopping"}, {"terminal_target", "timed_out"}, {"title", "y"}});
        // A record an earlier daemon left in the retired state is no live job.
        managed.append({{"state", "needs_attention"}, {"title", "Retired"}});
        const QJsonArray legacy{QJsonObject{{"status", "running"}, {"title", "Legacy"}},
                                QJsonObject{{"status", "completed"}, {"title", "Done"}}};
        const auto summary = backgroundTaskSummary(managed, legacy);
        QCOMPARE(summary.value("live_jobs").toInt(), 22);
        QCOMPARE(summary.value("queued_jobs").toInt(), 15);
        QVERIFY(!summary.contains("attention_jobs"));
        QCOMPARE(summary.value("job_title").toString(), QStringLiteral("Job 0"));
        QCOMPARE(backgroundTaskSummary({}, {}), (QJsonObject{{"live_jobs", 0}}));
    }

    // The task projection stops at 16 rows; the summary in tasks.changed and the catalog
    // still counts every live job, and reads zero once they have ended.
    void ownerSummaryCoversJobsBeyondTheProjection() {
        REQUIRE_LOCAL_JOBS();
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        const auto log = directory.filePath("provider.log");
        QVERIFY(writeFakeCodex(directory.filePath(fixtureName("fake-codex")), log));
        LocalJournal journal(directory.filePath("journal.sqlite"));
        QVERIFY(seed(journal, cwd));
        CodexAdapter adapter(directory.filePath(fixtureName("fake-codex")));
        SessionHost host(&journal, &adapter);
        const auto cleanup = qScopeGuard([&] { adapter.stop(); });
        QStringList ids;
        for (int i = 0; i < 17; ++i) {
            auto input = process(cwd, task_commands::sleepFor(30));
            input.insert("client_request_id", QString("request-%1").arg(i));
            const auto started = command(host, "session.task.start", input);
            QVERIFY2(started.value("ok").toBool(),
                     qPrintable(started.value("error_message").toString()));
            ids << started.value("task").toObject().value("task_id").toString();
        }
        const auto latest = [&] {
            // A replay page is bounded in bytes, and each event carries 16 rows: page through.
            QJsonObject found;
            qint64 cursor = 0;
            for (auto page = journal.eventsAfter("owner", 1, cursor); !page.isEmpty();
                 page = journal.eventsAfter("owner", 1, cursor)) {
                for (const auto value : std::as_const(page)) {
                    const auto event = value.toObject();
                    cursor = event.value("cursor").toInteger();
                    if (event.value("event_type") == "tasks.changed")
                        found = event.value("payload").toObject();
                }
            }
            return found;
        };
        const auto listed = [&] {
            for (const auto value : command(host, "session.list").value("sessions").toArray())
                if (value.toObject().value("session_id") == "owner")
                    return value.toObject().value("background_task_summary").toObject();
            return QJsonObject{};
        };
        QTRY_COMPARE_WITH_TIMEOUT(latest().value("summary").toObject().value("live_jobs").toInt(),
                                  17, 5000);
        QCOMPARE(latest().value("tasks").toArray().size(), 16);
        QVERIFY(latest().value("summary").toObject().value("queued_jobs").toInt() > 0);
        QCOMPARE(listed().value("live_jobs").toInt(), 17);
        // The phone's sealed metadata counts the same jobs as the desktop's session.list.
        QCOMPARE(host.liveJobCounts().value("owner"), 17);
        for (const auto& id : std::as_const(ids))
            QVERIFY(command(host, "session.task.stop", {{"task_id", id}}).value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(latest().value("summary").toObject(),
                                  (QJsonObject{{"live_jobs", 0}}), 10000);
        QCOMPARE(listed(), (QJsonObject{{"live_jobs", 0}}));
        QVERIFY(host.liveJobCounts().contains("owner"));
        QCOMPARE(host.liveJobCounts().value("owner"), 0);
    }

    // The registry is read once for all conversations: each still counts only the jobs it
    // started itself, in its current generation.
    void liveJobsAreCountedPerOwnerAndGeneration() {
        REQUIRE_LOCAL_JOBS();
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        QVERIFY(writeFakeCodex(directory.filePath(fixtureName("fake-codex")),
                               directory.filePath("provider.log")));
        LocalJournal journal(directory.filePath("journal.sqlite"));
        for (const auto* id : {"owner", "second", "idle"})
            QVERIFY(seed(journal, cwd, id));
        CodexAdapter adapter(directory.filePath(fixtureName("fake-codex")));
        SessionHost host(&journal, &adapter);
        const auto cleanup = qScopeGuard([&] { adapter.stop(); });
        QList<std::pair<QString, QString>> started;
        for (const auto& [owner, count] : {std::pair{"owner", 2}, std::pair{"second", 1}}) {
            for (int i = 0; i < count; ++i) {
                auto input = process(cwd, task_commands::sleepFor(30));
                input.insert("client_request_id", QString("request-%1").arg(i));
                const auto reply = command(host, "session.task.start", input, owner);
                QVERIFY2(reply.value("ok").toBool(),
                         qPrintable(reply.value("error_message").toString()));
                started.append({owner, reply.value("task").toObject().value("task_id").toString()});
            }
        }
        const auto listed = [&] {
            QHash<QString, int> counts;
            for (const auto value : command(host, "session.list").value("sessions").toArray()) {
                const auto session = value.toObject();
                counts.insert(session.value("session_id").toString(),
                              session.value("background_task_summary")
                                  .toObject()
                                  .value("live_jobs")
                                  .toInt(-1));
            }
            return counts;
        };
        const QHash<QString, int> expected{{"owner", 2}, {"second", 1}, {"idle", 0}};
        QCOMPARE(host.liveJobCounts(), expected);
        QCOMPARE(listed(), expected);

        const ManagedTaskBridge::LiveJobs jobs{
            {"owner",
             {{{"task_id", "old"}, {"owner_generation", 1}},
              {{"task_id", "current"}, {"owner_generation", 2}}}}};
        const auto current = ManagedTaskBridge::jobsOf(jobs, {"owner", 2, {}});
        QCOMPARE(current.size(), 1);
        QCOMPARE(current.first().value("task_id").toString(), QStringLiteral("current"));
        QVERIFY(ManagedTaskBridge::jobsOf(jobs, {"second", 2, {}}).isEmpty());

        for (const auto& [owner, id] : std::as_const(started))
            QVERIFY(
                command(host, "session.task.stop", {{"task_id", id}}, owner).value("ok").toBool());
        const QHash<QString, int> ended{{"owner", 0}, {"second", 0}, {"idle", 0}};
        QTRY_COMPARE_WITH_TIMEOUT(host.liveJobCounts(), ended, 10000);
    }

    void ownerReceivesReadyCompletionsInOneTurnDuringFrequentEvents() {
        REQUIRE_LOCAL_JOBS();
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        const auto log = directory.filePath("provider.log");
        QVERIFY(writeFakeCodex(directory.filePath(fixtureName("fake-codex")), log));
        LocalJournal journal(directory.filePath("journal.sqlite"));
        QVERIFY(seed(journal, cwd));
        CodexAdapter adapter(directory.filePath(fixtureName("fake-codex")));
        SessionHost host(&journal, &adapter);
        const auto cleanup = qScopeGuard([&] { adapter.stop(); });
        QTimer events;
        connect(&events, &QTimer::timeout, &host, [&] { emit host.teamEvent("team.changed", {}); });
        events.start(40);
        QVERIFY(command(host, "session.start_turn", {{"prompt", "hang"}}).value("ok").toBool());
        QTRY_COMPARE(turns(log), 1);

        QHash<QString, QString> expected;
        for (const int code : {0, 1, 0}) {
            auto input = process(cwd, task_commands::script(QString("exit %1").arg(code),
                                                            {"exit", QString::number(code)}));
            input.insert("client_request_id", QString("burst-%1").arg(expected.size()));
            const auto started = command(host, "session.task.start", input);
            QVERIFY(started.value("ok").toBool());
            const auto id = started.value("task").toObject().value("task_id").toString();
            QVERIFY(!id.isEmpty());
            expected.insert(id, code == 0 ? "completed" : "failed");
        }

        for (auto it = expected.cbegin(); it != expected.cend(); ++it)
            QTRY_COMPARE_WITH_TIMEOUT(
                task(host, it.key()).value("completion").toObject().value("status"), "delivered",
                6000);
        QCOMPARE(turns(log), 1);
        for (const auto& current : journal.sessions())
            if (current.id == "owner")
                emit adapter.notificationReceived(
                    "turn/completed",
                    {{"threadId", current.threadId},
                     {"turn", QJsonObject{{"id", current.turnId}, {"status", "completed"}}}});
        QTRY_COMPARE_WITH_TIMEOUT(turns(log), 2, 6000);
        QHash<QString, int> dispatched;
        int completionTurns = 0;
        for (const auto& row : journal.eventsAfter("owner", 1, 0)) {
            const auto payload = row.toObject().value("payload").toObject();
            if (payload.value("kind") != "background_task_completion")
                continue;
            ++completionTurns;
            QCOMPARE(payload.value("background_task_event_ids").toArray().size(), 3);
            const auto results = payload.value("background_task_results").toArray();
            QCOMPARE(results.size(), 3);
            for (const auto& value : results) {
                const auto result = value.toObject();
                QCOMPARE(result.value("title"), "Fixture task");
                QCOMPARE(result.value("state"), expected.value(result.value("task_id").toString()));
                QVERIFY(result.value("duration_ms").toInteger(-1) >= 0);
            }
            for (const auto& id : payload.value("background_task_ids").toArray())
                ++dispatched[id.toString()];
        }
        QCOMPARE(completionTurns, 1);
        for (auto it = expected.cbegin(); it != expected.cend(); ++it) {
            const auto actual = task(host, it.key());
            QCOMPARE(actual.value("state"), it.value());
            QCOMPARE(actual.value("completion").toObject().value("status"), "delivered");
            QCOMPARE(dispatched.value(it.key()), 1);
        }
    }

    void explicitCompletionPolicyControlsInference_data() {
        QTest::addColumn<QString>("policy");
        QTest::addColumn<int>("exitCode");
        QTest::addColumn<bool>("wakes");
        QTest::newRow("notify-success") << QString("notify") << 0 << false;
        QTest::newRow("notify-failure") << QString("notify") << 7 << false;
        QTest::newRow("conditional-success") << QString("resume_on_failure") << 0 << false;
        QTest::newRow("conditional-failure") << QString("resume_on_failure") << 7 << true;
    }

    void explicitCompletionPolicyControlsInference() {
        REQUIRE_LOCAL_JOBS();
        QFETCH(QString, policy);
        QFETCH(int, exitCode);
        QFETCH(bool, wakes);
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        const auto log = directory.filePath("provider.log");
        const auto fake = directory.filePath(fixtureName("fake-codex"));
        QVERIFY(writeFakeCodex(fake, log));
        LocalJournal journal(directory.filePath("journal.sqlite"));
        QVERIFY(seed(journal, cwd));
        CodexAdapter adapter(fake);
        SessionHost host(&journal, &adapter);
        const auto cleanup = qScopeGuard([&] { adapter.stop(); });
        auto input = process(
            cwd, task_commands::script(QString("printf done; exit %1").arg(exitCode),
                                       {"print", "done", "exit", QString::number(exitCode)}));
        input.insert("on_completion", policy);
        const auto started = command(host, "session.task.start", input);
        QVERIFY2(started.value("ok").toBool(),
                 qPrintable(started.value("error_message").toString()));
        const auto id = started.value("task").toObject().value("task_id").toString();
        const QString status = wakes ? "delivered" : "suppressed";
        QTRY_COMPARE_WITH_TIMEOUT(task(host, id).value("completion").toObject().value("status"),
                                  status, 6000);
        QCOMPARE(task(host, id).value("on_completion"), policy);
        QCOMPARE(task(host, id).value("state"), exitCode == 0 ? "completed" : "failed");
        QCOMPARE(
            command(host, "session.task.output", {{"task_id", id}, {"tail", true}}).value("output"),
            "done");
        if (wakes)
            QTRY_COMPARE_WITH_TIMEOUT(turns(log), 1, 6000);
        else {
            QCOMPARE(task(host, id).value("completion").toObject().value("reason"), "notify_only");
            QVERIFY(
                journal.backgroundTasks().deliveryPage(true).value("events").toArray().isEmpty());
            QCOMPARE(turns(log), 0);
        }
    }

    void ownerApprovalHoldsCompletionUntilTheDecisionIsAnswered() {
        REQUIRE_LOCAL_JOBS();
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        const auto log = directory.filePath("provider.log");
        QVERIFY(writeFakeCodex(directory.filePath(fixtureName("fake-codex")), log));
        LocalJournal journal(directory.filePath("journal.sqlite"));
        QVERIFY(seed(journal, cwd));
        CodexAdapter adapter(directory.filePath(fixtureName("fake-codex")));
        SessionHost host(&journal, &adapter);
        const auto cleanup = qScopeGuard([&] { adapter.stop(); });
        QVERIFY(command(host, "session.start_turn", {{"prompt", "approve"}}).value("ok").toBool());
        QTRY_VERIFY(!command(host, "session.pending_approvals")
                         .value("pending_approvals")
                         .toArray()
                         .isEmpty());
        const auto approval = command(host, "session.pending_approvals")
                                  .value("pending_approvals")
                                  .toArray()
                                  .first()
                                  .toObject();
        const auto started =
            command(host, "session.task.start", process(cwd, task_commands::print("done")));
        const auto id = started.value("task").toObject().value("task_id").toString();
        QTRY_COMPARE_WITH_TIMEOUT(task(host, id).value("state"), "completed", 6000);
        QTRY_COMPARE(task(host, id).value("completion").toObject().value("reason"),
                     "waiting_for_approval");
        QCOMPARE(task(host, id).value("completion").toObject().value("status"), "pending");
        QCOMPARE(turns(log), 1);
        QVERIFY(journal.backgroundTasks().deliveryPage(true).value("events").toArray().isEmpty());
        QVERIFY(command(host, "approval.resolve",
                        {{"approval_id", approval.value("approval_id")}, {"decision", "accept"}})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(turns(log), 2, 6000);
        QCOMPARE(task(host, id).value("completion").toObject().value("status"), "delivered");
    }

    void busyOwnerEnqueuesCompletionWithoutSteeringItsCurrentTurn() {
        REQUIRE_LOCAL_JOBS();
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        const auto log = directory.filePath("provider.log");
        QVERIFY(writeFakeCodex(directory.filePath(fixtureName("fake-codex")), log));
        LocalJournal journal(directory.filePath("journal.sqlite"));
        QVERIFY(seed(journal, cwd));
        CodexAdapter adapter(directory.filePath(fixtureName("fake-codex")));
        SessionHost host(&journal, &adapter);
        const auto cleanup = qScopeGuard([&] { adapter.stop(); });
        QVERIFY(command(host, "session.start_turn", {{"prompt", "hang"}}).value("ok").toBool());
        QTRY_COMPARE(turns(log), 1);
        const auto started =
            command(host, "session.task.start", process(cwd, task_commands::print("done")));
        const auto id = started.value("task").toObject().value("task_id").toString();
        QTRY_COMPARE_WITH_TIMEOUT(task(host, id).value("completion").toObject().value("status"),
                                  "delivered", 6000);
        QCOMPARE(turns(log), 1);
        QVERIFY(!journal.backgroundTasks().deliveryPage(true).value("events").toArray().isEmpty());
        StoredSession current;
        for (const auto& session : journal.sessions())
            if (session.id == "owner")
                current = session;
        emit adapter.notificationReceived(
            "turn/completed",
            {{"threadId", current.threadId},
             {"turn", QJsonObject{{"id", current.turnId}, {"status", "completed"}}}});
        QTRY_COMPARE_WITH_TIMEOUT(turns(log), 2, 6000);
        QTest::qWait(700);
        QCOMPARE(turns(log), 2);
    }

    // Without a systemd user manager no Linux machine can contain a job: the start is refused
    // with what is missing, and leaves no task behind. Root is refused before the manager is
    // asked. The other causes: LinuxProbeWaitTest.
    void aMachineThatCannotContainAJobSaysWhy() {
#ifndef Q_OS_LINUX
        QSKIP("Only Linux jobs need the systemd user manager.");
#else
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        LocalJournal journal(directory.filePath("journal.sqlite"));
        QVERIFY(seed(journal, cwd));
        CodexAdapter adapter(directory.filePath("never-start-provider"));
        SessionHost host(&journal, &adapter);
        const auto bus = qgetenv("DBUS_SESSION_BUS_ADDRESS");
        const bool hadBus = qEnvironmentVariableIsSet("DBUS_SESSION_BUS_ADDRESS");
        const auto restore = qScopeGuard([&] {
            hadBus ? qputenv("DBUS_SESSION_BUS_ADDRESS", bus)
                   : qunsetenv("DBUS_SESSION_BUS_ADDRESS");
        });
        qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent/faifocode-test-bus");
        const auto refused =
            command(host, "session.task.start", process(cwd, task_commands::print("done")));
        QCOMPARE(refused.value("error_code"), "containment_unavailable");
        const auto shown = QJsonDocument(refused).toJson();
        QVERIFY2(shown.contains("Background commands cannot run on this Linux machine: "),
                 shown.constData());
        const bool root = geteuid() == 0;
        QCOMPARE(shown.contains("FaifoEngine runs as root"), root);
        QCOMPARE(shown.contains("loginctl enable-linger"), !root);
        QVERIFY(journal.backgroundTasks().nonterminal().value("tasks").toArray().isEmpty());
#endif
    }

    void childKeepsItsOwnApprovalBrokerAfterOwnerApprovesStart() {
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        const auto log = directory.filePath("provider.log");
        QVERIFY(writeFakeCodex(directory.filePath(fixtureName("fake-codex")), log));
        LocalJournal journal(directory.filePath("journal.sqlite"));
        QVERIFY(seed(journal, cwd, "owner", "ask"));
        CodexAdapter adapter(directory.filePath(fixtureName("fake-codex")));
        SessionHost host(&journal, &adapter);
        const auto cleanup = qScopeGuard([&] { adapter.stop(); });
        const QJsonObject input{{"client_request_id", "child"},
                                {"kind", "agent"},
                                {"title", "Own approval"},
                                {"timeout_ms", 15000},
                                {"execution_spec", QJsonObject{{"prompt", "approve"}}}};
        const auto started = command(host, "session.task.start", input);
        const auto id = started.value("task").toObject().value("task_id").toString();
        QVERIFY2(!id.isEmpty(), qPrintable(QJsonDocument(started).toJson()));
        QTRY_VERIFY(!command(host, "session.pending_approvals")
                         .value("pending_approvals")
                         .toArray()
                         .isEmpty());
        const auto approval = command(host, "session.pending_approvals")
                                  .value("pending_approvals")
                                  .toArray()
                                  .first()
                                  .toObject();
        QVERIFY(command(host, "approval.resolve",
                        {{"approval_id", approval.value("approval_id")}, {"decision", "accept"}})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(task(host, id).value("state"), "running", 5000);
        const auto child = task(host, id)
                               .value("execution_identity")
                               .toObject()
                               .value("child_session_id")
                               .toString();
        QVERIFY(child != "owner");
        QTRY_VERIFY_WITH_TIMEOUT(!command(host, "session.pending_approvals", {}, child)
                                      .value("pending_approvals")
                                      .toArray()
                                      .isEmpty(),
                                 5000);
        QCOMPARE(task(host, id).value("state"), "running");
        const auto childApproval = command(host, "session.pending_approvals", {}, child)
                                       .value("pending_approvals")
                                       .toArray()
                                       .first()
                                       .toObject();
        QVERIFY(childApproval.value("approval_id") != approval.value("approval_id"));
        QCOMPARE(turns(log), 1);
        QVERIFY(
            command(host, "approval.resolve",
                    {{"approval_id", childApproval.value("approval_id")}, {"decision", "accept"}},
                    child)
                .value("ok")
                .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(task(host, id).value("state"), "completed", 6000);
        QTRY_COMPARE_WITH_TIMEOUT(turns(log), 2, 6000);
    }

    void jobApprovalSurvivesOwnerTurnEndAndIsNotAProviderRequest() {
        REQUIRE_LOCAL_JOBS();
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        const auto log = directory.filePath("provider.log");
        QVERIFY(writeFakeCodex(directory.filePath(fixtureName("fake-codex")), log));
        LocalJournal journal(directory.filePath("journal.sqlite"));
        QVERIFY(seed(journal, cwd, "owner", "ask"));
        CodexAdapter adapter(directory.filePath(fixtureName("fake-codex")));
        SessionHost host(&journal, &adapter);
        const auto cleanup = qScopeGuard([&] { adapter.stop(); });
        QVERIFY(command(host, "session.start_turn", {{"prompt", "hang"}}).value("ok").toBool());
        QTRY_COMPARE(turns(log), 1);
        const auto start =
            command(host, "session.task.start", process(cwd, task_commands::print("approved")));
        QVERIFY2(start.value("ok").toBool(),
                 qPrintable(QJsonDocument(start).toJson(QJsonDocument::Compact)));
        const auto id = start.value("task").toObject().value("task_id").toString();
        const auto pending = [&] {
            return command(host, "session.pending_approvals").value("pending_approvals").toArray();
        };
        QTRY_COMPARE(pending().size(), 1);
        const auto approval = pending().first().toObject().value("approval_id").toString();
        QCOMPARE(task(host, id).value("state"), "queued");
        StoredSession active;
        for (const auto& session : journal.sessions())
            if (session.id == "owner")
                active = session;
        emit adapter.notificationReceived(
            "turn/completed",
            {{"threadId", active.threadId},
             {"turn", QJsonObject{{"id", active.turnId}, {"status", "completed"}}}});
        QCOMPARE(pending().size(), 1);
        QCOMPARE(task(host, id).value("state"), "queued");
        const auto granted = command(
            host, "approval.resolve",
            {{"approval_id", approval}, {"resolution", QJsonObject{{"decision", "accept"}}}});
        QVERIFY2(granted.value("ok").toBool(),
                 qPrintable(granted.value("error_message").toString()));
        QTRY_COMPARE_WITH_TIMEOUT(task(host, id).value("state"), "completed", 5000);
        QCOMPARE(command(host, "session.task.output", {{"task_id", id}}).value("output"),
                 "approved");
        QTRY_COMPARE_WITH_TIMEOUT(turns(log), 2, 6000);
    }

    void processCompletionUsesDurableOwnerWakeAndNeverDuplicatesInference() {
        REQUIRE_LOCAL_JOBS();
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        const auto log = directory.filePath("provider.log");
        QVERIFY(writeFakeCodex(directory.filePath(fixtureName("fake-codex")), log));
        LocalJournal journal(directory.filePath("journal.sqlite"));
        QVERIFY(seed(journal, cwd));
        CodexAdapter adapter(directory.filePath(fixtureName("fake-codex")));
        SessionHost host(&journal, &adapter);
        const auto cleanup = qScopeGuard([&] { adapter.stop(); });
        const auto input = process(cwd, task_commands::print("hello"));
        const auto started = command(host, "session.task.start", input);
        QVERIFY2(started.value("ok").toBool(),
                 qPrintable(started.value("error_message").toString()));
        const auto id = started.value("task").toObject().value("task_id").toString();
        QVERIFY(!id.isEmpty());
        QVERIFY(started.value("accepted").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(task(host, id).value("state"), "completed", 5000);
        QTRY_COMPARE_WITH_TIMEOUT(task(host, id).value("completion").toObject().value("status"),
                                  "delivered", 6000);
        QTRY_COMPARE_WITH_TIMEOUT(turns(log), 1, 6000);
        QCOMPARE(command(host, "session.task.output", {{"task_id", id}}).value("output"), "hello");
        QCOMPARE(
            command(host, "session.task.start", input).value("task").toObject().value("task_id"),
            id);
        const auto event = task(host, id).value("completion_event_id").toString();
        QVERIFY(journal.backgroundTasks()
                    .acceptCompletion(event, {"owner", 1, {}})
                    .value("duplicate")
                    .toBool());
        QTest::qWait(1200);
        QCOMPARE(turns(log), 1);
        int messages = 0;
        for (const auto value : journal.eventsAfter("owner", 1, 0)) {
            const auto row = value.toObject();
            if (row.value("event_type") == "user.message" &&
                row.value("payload").toObject().value("background_task_event_id") == event)
                ++messages;
        }
        QCOMPARE(messages, 1);
    }

    // ADR 0127 §7a: a job held behind its root's full slots wakes its idle owner once with a
    // notice that names why, before the job's timeout and through the durable wake path.
    void queuedJobWakesItsOwnerOnceWithANoticeBeforeItsTimeout() {
        REQUIRE_LOCAL_JOBS();
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        const auto log = directory.filePath("provider.log");
        QVERIFY(writeFakeCodex(directory.filePath(fixtureName("fake-codex")), log));
        LocalJournal journal(directory.filePath("journal.sqlite"));
        QVERIFY(seed(journal, cwd));
        CodexAdapter adapter(directory.filePath(fixtureName("fake-codex")));
        SessionHost host(&journal, &adapter);
        const auto cleanup = qScopeGuard([&] { adapter.stop(); });
        QStringList holders;
        for (int i = 0; i < BackgroundTaskLedger::rootSlotLimit; ++i) {
            auto input = process(cwd, task_commands::sleepFor(30));
            input.insert("client_request_id", "holder" + QString::number(i));
            input.insert("timeout_ms", 60000);
            const auto started = command(host, "session.task.start", input);
            QVERIFY2(started.value("ok").toBool(),
                     qPrintable(started.value("error_message").toString()));
            holders.append(started.value("task").toObject().value("task_id").toString());
        }
        for (const auto& id : holders)
            QTRY_COMPARE_WITH_TIMEOUT(task(host, id).value("state"), "running", 6000);
        auto input = process(cwd, task_commands::print("late"));
        input.insert("client_request_id", "queued");
        input.insert("timeout_ms", 4000);
        const auto started = command(host, "session.task.start", input);
        QVERIFY(started.value("ok").toBool());
        const auto id = started.value("task").toObject().value("task_id").toString();
        const auto event = id + ":queued";
        const auto noticeTurns = [&] {
            int count = 0;
            for (const auto value : journal.eventsAfter("owner", 1, 0)) {
                const auto row = value.toObject();
                if (row.value("event_type") == "user.message" &&
                    row.value("payload").toObject().value("background_task_event_id") == event)
                    ++count;
            }
            return count;
        };
        QTRY_COMPARE_WITH_TIMEOUT(noticeTurns(), 1, 3800);
        QCOMPARE(task(host, id).value("state"), "queued");
        QTRY_COMPARE_WITH_TIMEOUT(turns(log), 1, 6000);
        QTRY_COMPARE_WITH_TIMEOUT(task(host, id).value("state"), "timed_out", 6000);
        QCOMPARE(noticeTurns(), 1);
        for (const auto& holder : holders)
            QVERIFY(command(host, "session.task.stop", {{"task_id", holder}}).value("ok").toBool());
        for (const auto& holder : holders)
            QTRY_COMPARE_WITH_TIMEOUT(task(host, holder).value("state"), "cancelled", 6000);
    }

    void teamFencesReportOneHeldWakeAndResumeIt_data() {
        QTest::addColumn<bool>("budget");
        QTest::addColumn<bool>("restart");
        QTest::addColumn<bool>("read");
        QTest::newRow("paused_in_process") << false << false << false;
        QTest::newRow("paused_after_restart") << false << true << false;
        QTest::newRow("budget_in_process") << true << false << false;
        QTest::newRow("budget_after_restart") << true << true << false;
        // Every client reads the notice and the journal drops it from its delivery rows.
        QTest::newRow("budget_read_in_process") << true << false << true;
        QTest::newRow("budget_read_after_restart") << true << true << true;
    }

    void teamFencesReportOneHeldWakeAndResumeIt() {
        REQUIRE_LOCAL_JOBS();
        QFETCH(bool, budget);
        QFETCH(bool, restart);
        QFETCH(bool, read);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        const auto path = directory.filePath("journal.sqlite");
        const auto log = directory.filePath("provider.log");
        const auto provider = directory.filePath(fixtureName("fake-codex"));
        QVERIFY(writeFakeCodex(provider, log));
        QString taskId;
        QString teamId;
        const auto notices = [&](LocalJournal& journal) {
            QJsonArray result;
            for (const auto value : journal.eventsAfter("owner", 1, 0)) {
                const auto row = value.toObject();
                const auto payload = row.value("payload").toObject();
                if (row.value("event_type") == "agent_message.state" &&
                    payload.value("kind") == "background_wake_held" &&
                    payload.value("task_id") == taskId)
                    result.append(payload);
            }
            return result;
        };
        // Held notices in a journal table: `events` loses a row once every client has read it,
        // `replay_events` keeps every notice that was written.
        const auto heldRows = [&](const QString& table) {
            const QString name = QStringLiteral("held-notices-") + QUuid::createUuid().toString();
            qint64 count = -1;
            {
                auto database = QSqlDatabase::addDatabase("QSQLITE", name);
                database.setDatabaseName(path);
                if (database.open()) {
                    QSqlQuery query(database);
                    query.prepare(
                        QStringLiteral("SELECT count(*) FROM %1 WHERE session_id='owner' AND "
                                       "event_type='agent_message.state' AND "
                                       "json_extract(payload,'$.kind')='background_wake_held' "
                                       "AND json_extract(payload,'$.task_id')=?")
                            .arg(table));
                    query.addBindValue(taskId);
                    if (query.exec() && query.next())
                        count = query.value(0).toLongLong();
                }
            }
            QSqlDatabase::removeDatabase(name);
            return count;
        };
        const auto readAndDrop = [&](LocalJournal& journal) {
            QVERIFY(journal.acknowledgeCursor("reader", "owner", 1,
                                              journal.sessionHead("owner").cursor));
            for (int pass = 0; pass < 8 && heldRows("events") > 0; ++pass)
                QVERIFY(journal.pruneAcknowledgedEvents());
            QCOMPARE(heldRows("events"), 0);
            QCOMPARE(heldRows("replay_events"), 1);
        };
        const auto resumeAndVerify = [&](SessionHost& host, LocalJournal& journal) {
            QVERIFY(command(host, "team.update", {{"team_id", teamId}, {"paused", false}})
                        .value("ok")
                        .toBool());
            QTRY_COMPARE_WITH_TIMEOUT(turns(log), 1, 6000);
            const auto completion = task(host, taskId).value("completion").toObject();
            QCOMPARE(completion.value("status"), "delivered");
            QVERIFY(completion.value("reason").isNull());
            QCOMPARE(heldRows("replay_events"), 1);
            if (!read)
                QCOMPARE(notices(journal).size(), 1);
        };
        {
            LocalJournal journal(path);
            QVERIFY(seed(journal, cwd));
            teams::Team team;
            team.repository = cwd;
            team.name = "Fixture";
            team.executionPolicy = "full";
            team.paused = !budget;
            team.pausedReason = budget ? QString{} : QStringLiteral("user");
            team.automaticTurns = budget ? team.turnBudget : 0;
            team.members.append(
                {.sessionId = "owner", .role = teams::role::leader, .name = "Owner"});
            const auto inserted = journal.insertTeam(cwd, toJson(team), {"owner"});
            QVERIFY(inserted);
            teamId = QString::number(*inserted);
            CodexAdapter adapter(provider);
            SessionHost host(&journal, &adapter);
            const auto stop = qScopeGuard([&] { adapter.stop(); });
            const auto started =
                command(host, "session.task.start", process(cwd, task_commands::print("done")));
            QVERIFY(started.value("ok").toBool());
            taskId = started.value("task").toObject().value("task_id").toString();
            QTRY_COMPARE_WITH_TIMEOUT(notices(journal).size(), 1, 6000);
            const auto notice = notices(journal).first().toObject();
            QCOMPARE(notice.value("reason"), budget ? "team_budget" : "team_paused");
            QCOMPARE(task(host, taskId).value("completion").toObject().value("reason"),
                     notice.value("reason"));
            QVERIFY(!notice.value("event_id").toString().isEmpty());
            QCOMPARE(turns(log), 0);
            if (read) {
                readAndDrop(journal);
                QTest::qWait(1100); // Let the dispatcher revisit the held wake.
                QCOMPARE(heldRows("replay_events"), 1);
            }
            if (!restart) {
                resumeAndVerify(host, journal);
                return;
            }
        }
        {
            LocalJournal journal(path);
            CodexAdapter adapter(provider);
            SessionHost host(&journal, &adapter);
            const auto stop = qScopeGuard([&] { adapter.stop(); });
            QTest::qWait(1100); // Let the reopened dispatcher revisit the held wake.
            QCOMPARE(heldRows("replay_events"), 1);
            QCOMPARE(notices(journal).size(), read ? 0 : 1);
            QCOMPARE(turns(log), 0);
            resumeAndVerify(host, journal);
        }
    }

    // A team leader's turn starts in its integration checkout. A job that ends while that
    // checkout is not ready, as after any pause of more than ten seconds, waits for it and
    // then wakes the leader; it does not end as a follow-up that could not start.
    void leaderWakeWaitsForItsIntegrationCheckout() {
        REQUIRE_LOCAL_JOBS();
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto root = QFileInfo(directory.path()).canonicalFilePath();
        const auto repo = root + "/project";
        QVERIFY(QDir().mkpath(repo));
        QVERIFY(git(repo, {"init", "-q", "-b", "main"}));
        QVERIFY(git(repo, {"commit", "-qm", "seed", "--allow-empty"}));
        QVERIFY(git(repo, {"init", "-q", "--bare", repo + ".git"}));
        QVERIFY(git(repo, {"remote", "add", "origin", repo + ".git"}));
        QVERIFY(git(repo, {"push", "-q", "origin", "HEAD:refs/heads/main",
                           "HEAD:refs/heads/release/team"}));
        const auto log = root + "/provider.log";
        const auto provider = root + "/" + fixtureName("fake-codex");
        QVERIFY(writeFakeCodex(provider, log));
        LocalJournal journal(root + "/journal.sqlite");
        QVERIFY(seed(journal, repo));
        teams::Team team;
        team.repository = repo;
        team.name = "Fixture";
        team.executionPolicy = "full";
        team.integrationBranch = "release/team";
        team.members.append({.sessionId = "owner", .role = teams::role::leader, .name = "Owner"});
        QVERIFY(journal.insertTeam(repo, toJson(team), {"owner"}));
        CodexAdapter adapter(provider);
        SessionHost host(&journal, &adapter);
        const auto stop = qScopeGuard([&] { adapter.stop(); });

        const auto started =
            command(host, "session.task.start", process(repo, task_commands::print("done")));
        QVERIFY2(started.value("ok").toBool(), QJsonDocument(started).toJson().constData());
        const auto taskId = started.value("task").toObject().value("task_id").toString();
        QTRY_COMPARE_WITH_TIMEOUT(turns(log), 1, 15000);
        QCOMPARE(task(host, taskId).value("completion").toObject().value("status"), "delivered");
        for (const auto value : journal.eventsAfter("owner", 1, 0))
            QVERIFY(value.toObject().value("payload").toObject().value("kind") !=
                    "background_wake_failed");
        for (const auto& stored : journal.sessions())
            if (stored.id == "owner")
                QVERIFY2(stored.worktreePath != repo, qPrintable(stored.worktreePath));
    }

    void stoppedOwnerKeepsProcessAndHoldsWakeUntilExplicitUserTurn() {
        REQUIRE_LOCAL_JOBS();
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        const auto log = directory.filePath("provider.log");
        QVERIFY(writeFakeCodex(directory.filePath(fixtureName("fake-codex")), log));
        LocalJournal journal(directory.filePath("journal.sqlite"));
        QVERIFY(seed(journal, cwd));
        CodexAdapter adapter(directory.filePath(fixtureName("fake-codex")));
        SessionHost host(&journal, &adapter);
        const auto cleanup = qScopeGuard([&] { adapter.stop(); });
        QElapsedTimer elapsed;
        elapsed.start();
        QJsonObject milestones;
        QString id;
        const auto diagnostics = qScopeGuard([&] {
            if (!QTest::currentTestFailed() &&
                !qEnvironmentVariableIsSet("FAIFOCODE_MANAGED_TASK_DIAGNOSTICS"))
                return;
            const auto record =
                journal.backgroundTasks().get(id, {"owner", 1, {}}).value("task").toObject();
            QJsonObject summary{{"elapsed_ms", elapsed.elapsed()}, {"milestones", milestones}};
            for (const auto* key : {"state", "reason", "created_at", "updated_at", "finished_at",
                                    "timeout_ms", "exit_code", "cleanup_status"})
                summary.insert(key, record.value(key));
            const auto executorDirectory =
                record.value("execution_identity").toObject().value("directory").toString();
            QFile executorMetadata(executorDirectory + "/executor.json");
            QJsonObject executorSummary{{"event_timestamps", "not_recorded_by_executor"}};
            if (!executorDirectory.isEmpty() && executorMetadata.open(QIODevice::ReadOnly)) {
                const auto bytes = executorMetadata.read(128 * 1024);
                QJsonParseError parseError;
                const auto document = QJsonDocument::fromJson(bytes, &parseError);
                const bool readable = executorMetadata.atEnd() &&
                                      parseError.error == QJsonParseError::NoError &&
                                      document.isObject();
                executorSummary.insert("metadata_read_ok", readable);
                if (readable) {
                    const auto metadata = document.object();
                    for (const auto* key :
                         {"launch_attempted", "root_started", "root_exited", "exit_code", "state",
                          "stop_reason", "cleanup_status", "executor_stopped"})
                        executorSummary.insert(key, metadata.value(key));
                }
            } else {
                executorSummary.insert("metadata_read_ok", false);
            }
            summary.insert("executor", executorSummary);
            qWarning().noquote() << "Managed owner Stop timing:"
                                 << QJsonDocument(summary).toJson(QJsonDocument::Compact);
        });
        QVERIFY(command(host, "session.start_turn", {{"prompt", "hang"}}).value("ok").toBool());
        QTRY_COMPARE(turns(log), 1);
        milestones.insert("before_task_start", elapsed.elapsed());
        const auto start =
            command(host, "session.task.start", process(cwd, task_commands::sleepFor(2)));
        id = start.value("task").toObject().value("task_id").toString();
        milestones.insert("accepted", elapsed.elapsed());
        QTRY_COMPARE_WITH_TIMEOUT(task(host, id).value("state"), "running", 4000);
        milestones.insert("running", elapsed.elapsed());
        StoredSession active;
        for (const auto& session : journal.sessions())
            if (session.id == "owner")
                active = session;
        QVERIFY(command(host, "session.interrupt").value("ok").toBool());
        milestones.insert("interrupt_returned", elapsed.elapsed());
        // FakeCodex acknowledges interrupts but deliberately leaves completion
        // notifications to the test, matching the existing lifecycle fixtures.
        emit adapter.notificationReceived(
            "turn/completed",
            {{"threadId", active.threadId},
             {"turn", QJsonObject{{"id", active.turnId}, {"status", "interrupted"}}}});
        QTRY_COMPARE_WITH_TIMEOUT(task(host, id).value("state"), "completed", 6000);
        milestones.insert("completed", elapsed.elapsed());
        QTRY_COMPARE(task(host, id).value("completion").toObject().value("reason"), "user_stopped");
        const auto completed = task(host, id);
        const auto began = completed.value("started_at").toInteger();
        QVERIFY(began > 0);
        QVERIFY(completed.value("ended_at").toInteger() - began >= 1000);
        QCOMPARE(turns(log), 1);
        QCOMPARE(completed.value("completion").toObject().value("status"), "pending");
        QVERIFY(command(host, "session.start_turn", {{"prompt", "Resume fixture"}})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(turns(log), 3, 6000);
        const auto completion = task(host, id).value("completion").toObject();
        QCOMPARE(completion.value("status"), "delivered");
        QVERIFY(completion.value("reason").isNull());
    }

    void agentTokenCannotChooseAnotherOwnerOrUseRetiredCommands() {
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        LocalJournal journal(directory.filePath("journal.sqlite"));
        QVERIFY(seed(journal, cwd));
        QVERIFY(seed(journal, cwd, "other"));
        CodexAdapter adapter(directory.filePath("never-start-provider"));
        SessionHost host(&journal, &adapter);
        const auto token = host.agentToken("owner");
        QVERIFY(!token.isEmpty());
        QJsonObject result;
        auto forged = process(cwd, task_commands::sleepFor(60));
        forged.insert("owner_session_id", "other");
        host.handleAgentCommandDeferred(token, "session.task.start", forged,
                                        [&](const QJsonObject& value) { result = value; });
        QCOMPARE(result.value("error_code"), "stale_origin");
        host.handleAgentCommandDeferred(token, "session.task.resolve_cleanup",
                                        {{"task_id", "anything"}, {"revision", 1}},
                                        [&](const QJsonObject& value) { result = value; });
        QCOMPARE(result.value("error_code"), "unsupported_operation");
        QCOMPARE(journal.backgroundTasks().nonterminal().value("tasks").toArray().size(), 0);
    }

    void providerExitDoesNotOwnTheProcessJobLifetime() {
        REQUIRE_LOCAL_JOBS();
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        const auto log = directory.filePath("provider.log");
        QVERIFY(writeFakeCodex(directory.filePath(fixtureName("fake-codex")), log));
        LocalJournal journal(directory.filePath("journal.sqlite"));
        QVERIFY(seed(journal, cwd));
        CodexAdapter adapter(directory.filePath(fixtureName("fake-codex")));
        SessionHost host(&journal, &adapter);
        const auto cleanup = qScopeGuard([&] { adapter.stop(); });
        QVERIFY(command(host, "session.start_turn", {{"prompt", "hang"}}).value("ok").toBool());
        QTRY_COMPARE(turns(log), 1);
        const auto started = command(
            host, "session.task.start",
            process(cwd, task_commands::script(
                             "printf started > marker; sleep 1; printf survived",
                             {"write", "marker", "started", "sleep", "1", "print", "survived"})));
        const auto id = started.value("task").toObject().value("task_id").toString();
        QTRY_COMPARE_WITH_TIMEOUT(task(host, id).value("state"), "running", 6000);
        QTRY_VERIFY(QFileInfo::exists(directory.filePath("marker")));
        QProcess* fakeProvider = nullptr;
        for (auto* process : adapter.findChildren<QProcess*>())
            if (process->state() == QProcess::Running)
                fakeProvider = process;
        QVERIFY(fakeProvider);
        fakeProvider->kill(); // The fixture owns this provider; exercise unexpected exit.
        QVERIFY(fakeProvider->waitForFinished(2000));
        QTRY_COMPARE_WITH_TIMEOUT(task(host, id).value("state"), "completed", 7000);
        QCOMPARE(command(host, "session.task.output", {{"task_id", id}}).value("output"),
                 "survived");
        QTRY_COMPARE_WITH_TIMEOUT(task(host, id).value("completion").toObject().value("status"),
                                  "delivered", 6000);
        QTRY_COMPARE_WITH_TIMEOUT(turns(log), 2, 6000);
    }

    void successfulDescendantResumesParkedChild_data() {
        QTest::addColumn<int>("fillers");
        QTest::addColumn<bool>("deferProviderStart");
        QTest::newRow("available-slots") << 0 << false;
        QTest::newRow("root-quota-pressure") << 3 << false;
        QTest::newRow("deferred-provider-start") << 0 << true;
    }

    void successfulDescendantResumesParkedChild() {
        REQUIRE_LOCAL_JOBS();
        QFETCH(int, fillers);
        QFETCH(bool, deferProviderStart);
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        const auto log = directory.filePath("provider.log");
        const auto provider = directory.filePath(fixtureName("fake-codex"));
        QVERIFY(writeFakeCodex(provider, log));
        // The fixture's own source path: `__file__` in the script, so the release file the
        // gated start waits for sits next to it on every platform.
        const auto startRelease = scriptSourcePath(provider) + QStringLiteral(".release");
        if (deferProviderStart) {
            QFile script(scriptSourcePath(provider));
            QVERIFY(script.open(QIODevice::ReadWrite));
            auto source = script.readAll();
            const QByteArray marker("        log('turn:' + thread_id)\n");
            QCOMPARE(source.count(marker), 1);
            source.replace(marker,
                           marker + "        if text == 'hang':\n"
                                    "            while not os.path.exists(__file__ + '.release'):\n"
                                    "                time.sleep(0.005)\n");
            QVERIFY(script.resize(0));
            QVERIFY(script.seek(0));
            QCOMPARE(script.write(source), source.size());
        }
        LocalJournal journal(directory.filePath("journal.sqlite"));
        QVERIFY(seed(journal, cwd));
        CodexAdapter adapter(directory.filePath(fixtureName("fake-codex")));
        SessionHost host(&journal, &adapter);
        const auto cleanup = qScopeGuard([&] { adapter.stop(); });
        const auto started = command(host, "session.task.start",
                                     {{"client_request_id", "parent"},
                                      {"kind", "agent"},
                                      {"title", "Nested work"},
                                      {"timeout_ms", 60000},
                                      {"execution_spec", QJsonObject{{"prompt", "hang"}}}});
        const auto id = started.value("task").toObject().value("task_id").toString();
        QVERIFY2(!id.isEmpty(), qPrintable(QJsonDocument(started).toJson()));
        QTRY_COMPARE_WITH_TIMEOUT(turns(log), 1, 6000);
        const auto child = task(host, id)
                               .value("execution_identity")
                               .toObject()
                               .value("child_session_id")
                               .toString();
        QStringList occupied;
        for (int i = 0; i < fillers; ++i) {
            auto input = process(cwd, task_commands::sleepFor(60));
            input.insert("client_request_id", "filler-" + QString::number(i));
            input.insert("timeout_ms", 60000);
            const auto reply = command(host, "session.task.start", input);
            const auto other = reply.value("task").toObject().value("task_id").toString();
            QVERIFY2(!other.isEmpty(), qPrintable(QJsonDocument(reply).toJson()));
            occupied.append(other);
            QTRY_COMPARE_WITH_TIMEOUT(task(host, other).value("state"), "running", 7000);
        }
        const auto descendant = command(host, "session.task.start",
                                        process(cwd, task_commands::print("child result")), child);
        const auto leaf = descendant.value("task").toObject().value("task_id").toString();
        QVERIFY2(!leaf.isEmpty(), qPrintable(QJsonDocument(descendant).toJson()));
        const auto failureDiagnostics = qScopeGuard([&] {
            if (!QTest::currentTestFailed())
                return;
            QJsonArray sessions;
            for (const auto& session : journal.sessions())
                sessions.append(QJsonObject{{"id", session.id},
                                            {"state", session.state},
                                            {"turn_id", session.turnId},
                                            {"turn_sequence", session.currentTurnSequence},
                                            {"awaiting_reply", session.awaitingReply}});
            qWarning().noquote() << "Descendant completion diagnostics:"
                                 << QJsonDocument(QJsonObject{{"parent", task(host, id)},
                                                              {"leaf", task(host, leaf, child)},
                                                              {"sessions", sessions},
                                                              {"provider_turns", turns(log)}})
                                        .toJson(QJsonDocument::Compact);
        });
        if (fillers == 3)
            QCOMPARE(task(host, leaf, child).value("state"), "queued");
        if (deferProviderStart) {
            QFile release(startRelease);
            QVERIFY(release.open(QIODevice::WriteOnly));
        }
        const auto activeChild = [&] {
            for (const auto& session : journal.sessions())
                if (session.id == child)
                    return session;
            return StoredSession{};
        };
        // The fixture logs the request before replying to turn/start. A log line
        // does not prove the host has received the turn ID we are completing.
        QTRY_VERIFY_WITH_TIMEOUT(!activeChild().turnId.isEmpty(), 6000);
        const auto active = activeChild();
        emit adapter.notificationReceived(
            "turn/completed",
            {{"threadId", active.threadId},
             {"turn", QJsonObject{{"id", active.turnId}, {"status", "completed"}}}});
        QTRY_COMPARE_WITH_TIMEOUT(task(host, leaf, child).value("state"), "completed", 10000);
        QTRY_COMPARE_WITH_TIMEOUT(task(host, id).value("state"), "completed", 10000);
        QTRY_COMPARE_WITH_TIMEOUT(turns(log), 3, 6000); // Child, child wake, owner wake.
        QCOMPARE(task(host, leaf, child).value("completion").toObject().value("status"),
                 "delivered");
        for (const auto& other : occupied)
            QVERIFY(command(host, "session.task.stop", {{"task_id", other}}).value("ok").toBool());
        for (const auto& other : occupied)
            QTRY_COMPARE_WITH_TIMEOUT(task(host, other).value("state"), "cancelled", 7000);
    }

    void failedChildCancelsDescendantsWithoutReceivingTheirWake() {
        REQUIRE_LOCAL_JOBS();
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        const auto log = directory.filePath("provider.log");
        QVERIFY(writeFakeCodex(directory.filePath(fixtureName("fake-codex")), log));
        LocalJournal journal(directory.filePath("journal.sqlite"));
        QVERIFY(seed(journal, cwd));
        CodexAdapter adapter(directory.filePath(fixtureName("fake-codex")));
        SessionHost host(&journal, &adapter);
        const auto cleanup = qScopeGuard([&] { adapter.stop(); });
        const auto started = command(host, "session.task.start",
                                     {{"client_request_id", "failed-child"},
                                      {"kind", "agent"},
                                      {"title", "Fail with descendants"},
                                      {"timeout_ms", 20000},
                                      {"execution_spec", QJsonObject{{"prompt", "hang"}}}});
        const auto id = started.value("task").toObject().value("task_id").toString();
        QTRY_COMPARE_WITH_TIMEOUT(task(host, id).value("state"), "running", 6000);
        const auto child = task(host, id)
                               .value("execution_identity")
                               .toObject()
                               .value("child_session_id")
                               .toString();
        const auto descendant =
            command(host, "session.task.start", process(cwd, task_commands::sleepFor(15)), child)
                .value("task")
                .toObject()
                .value("task_id")
                .toString();
        QVERIFY(!descendant.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(journal.backgroundTasks().runtimeTask(descendant).value("state"),
                                  "running", 6000);
        StoredSession current;
        for (const auto& session : journal.sessions())
            if (session.id == child)
                current = session;
        emit adapter.notificationReceived(
            "error", {{"threadId", current.threadId},
                      {"turnId", current.turnId},
                      {"willRetry", false},
                      {"error", QJsonObject{{"message", "Fixture child failure"}}}});
        QTRY_COMPARE_WITH_TIMEOUT(journal.backgroundTasks().runtimeTask(descendant).value("state"),
                                  "cancelled", 6000);
        QCOMPARE(task(host, id).value("state"), "stopping");
        QCOMPARE(turns(log), 1);
        // FakeCodex acknowledges interrupt without a completion event. Supply
        // that independent evidence before expecting terminal cleanup.
        emit adapter.notificationReceived(
            "turn/completed",
            {{"threadId", current.threadId},
             {"turn", QJsonObject{{"id", current.turnId}, {"status", "failed"}}}});
        QTRY_COMPARE_WITH_TIMEOUT(task(host, id).value("state"), "failed", 7000);
        const auto cancelled = journal.backgroundTasks().runtimeTask(descendant);
        QCOMPARE(cancelled.value("state"), "cancelled");
        QCOMPARE(cancelled.value("completion").toObject().value("status"), "suppressed");
        QTRY_COMPARE_WITH_TIMEOUT(turns(log), 2, 6000); // Initial child, then owner result.
        QTest::qWait(800);
        QCOMPARE(turns(log), 2);
    }

    void managedChildUsesDedicatedLinkedSessionAndReturnsItsOutput() {
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        const auto log = directory.filePath("provider.log");
        QVERIFY(writeFakeCodex(directory.filePath(fixtureName("fake-codex")), log));
        LocalJournal journal(directory.filePath("journal.sqlite"));
        QVERIFY(seed(journal, cwd));
        CodexAdapter adapter(directory.filePath(fixtureName("fake-codex")));
        SessionHost host(&journal, &adapter);
        const auto cleanup = qScopeGuard([&] { adapter.stop(); });
        const auto started =
            command(host, "session.task.start",
                    {{"client_request_id", "agent-request"},
                     {"kind", "agent"},
                     {"title", "Managed fixture"},
                     {"timeout_ms", 10000},
                     {"execution_spec", QJsonObject{{"prompt", "Hello fixture"}}}});
        QVERIFY2(started.value("ok").toBool(),
                 qPrintable(started.value("error_message").toString()));
        const auto id = started.value("task").toObject().value("task_id").toString();
        QTRY_COMPARE_WITH_TIMEOUT(task(host, id).value("state"), "completed", 7000);
        const auto child = task(host, id)
                               .value("execution_identity")
                               .toObject()
                               .value("child_session_id")
                               .toString();
        QVERIFY(!child.isEmpty());
        QVERIFY(child != "owner");
        QVERIFY(journal.sessionExists(child));
        QCOMPARE(journal.backgroundTasks().linkedTask(child, 1).value("task").toObject().value(
                     "task_id"),
                 id);
        QCOMPARE(command(host, "session.task.output", {{"task_id", id}}).value("output"),
                 "finished");
        QTRY_COMPARE_WITH_TIMEOUT(turns(log), 2, 6000);
    }
};
QTEST_GUILESS_MAIN(ManagedTaskHostTest)
#include "ManagedTaskHostTest.moc"
