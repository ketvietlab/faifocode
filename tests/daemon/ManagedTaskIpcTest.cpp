#include "FakeClaude.h"
#include "FakeCodex.h"
#include "FakeCursor.h"
#include "agents/AgentToolLaunch.h"
#include "ipc/LocalIpcServer.h"
#include "protocol/DaemonProtocol.h"
#include "providers/ClaudeAdapter.h"
#include "providers/CodexAdapter.h"
#include "providers/CursorAdapter.h"
#include "runtime/ManagedTaskBridge.h"
#include "runtime/SessionHost.h"
#include "storage/BackgroundTaskLedger.h"
#include "storage/LocalJournal.h"

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QProcess>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

namespace faifocode::daemon {
namespace {
QJsonObject request(const QString& type, const QJsonObject& payload, const QString& owner = {}) {
    QJsonObject result{{"protocol_version", protocol::currentVersion},
                       {"message_id", QUuid::createUuid().toString()},
                       {"message_type", type},
                       {"sent_at", protocol::timestamp()},
                       {"payload", payload}};
    if (!owner.isEmpty()) {
        result.insert("session_id", owner);
        result.insert("session_generation", 1);
    }
    return result;
}
class Client final {
  public:
    QLocalSocket socket;
    void send(const QJsonObject& request) {
        socket.write(protocol::encodeFrame(request));
        socket.flush();
    }
    QJsonObject call(const QJsonObject& request) {
        send(request);
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 6000) {
            buffer_.append(socket.readAll());
            while (buffer_.size() >= 4) {
                const auto length = (quint32(uchar(buffer_[0])) << 24) |
                                    (quint32(uchar(buffer_[1])) << 16) |
                                    (quint32(uchar(buffer_[2])) << 8) | quint32(uchar(buffer_[3]));
                if (buffer_.size() < length + 4)
                    break;
                const auto frame = QJsonDocument::fromJson(buffer_.mid(4, length)).object();
                buffer_.remove(0, length + 4);
                if (frame.value("correlation_id") == request.value("message_id"))
                    return frame.value("payload").toObject();
            }
            QTest::qWait(10);
        }
        return {};
    }

  private:
    QByteArray buffer_;
};
} // namespace

class ManagedTaskIpcTest final : public QObject {
    Q_OBJECT
  private slots:
    void verifiedCleanupUsesAnIsolatedReadOnlyChild_data() {
        QTest::addColumn<QString>("provider");
        QTest::addColumn<int>("attempt");
        QTest::addColumn<QString>("model");
        QTest::newRow("codex") << "codex" << 1 << "gpt-5.6-luna";
        QTest::newRow("codex-fallback") << "codex" << 2 << "gpt-5.6-terra";
        QTest::newRow("claude") << "claude" << 1 << "haiku";
        QTest::newRow("claude-fallback") << "claude" << 2 << "sonnet";
        QTest::newRow("cursor") << "cursor" << 1 << "auto";
        QTest::newRow("cursor-reject-mode") << "cursor" << 1 << "auto";
        QTest::newRow("capacity") << "codex" << 1 << "gpt-5.6-luna";
        QTest::newRow("owner-switched") << "codex" << 1 << "gpt-5.6-luna";
    }

    void verifiedCleanupUsesAnIsolatedReadOnlyChild() {
        QFETCH(QString, provider);
        QFETCH(int, attempt);
        QFETCH(QString, model);
        const auto scenario = QByteArray(QTest::currentDataTag());
        const bool rejectMode = scenario == "cursor-reject-mode";
        if (rejectMode)
            qputenv("FAIFOCODE_FAKE_CURSOR_REJECT_ASK", "1");
        qputenv("FAIFOCODE_FAKE_CODEX_CLEANUP_CATALOG", "1");
        qputenv("FAIFOCODE_FAKE_CLAUDE_CLEANUP_CATALOG", "1");
        const auto clearCatalog = qScopeGuard([] {
            qunsetenv("FAIFOCODE_FAKE_CODEX_CLEANUP_CATALOG");
            qunsetenv("FAIFOCODE_FAKE_CLAUDE_CLEANUP_CATALOG");
            qunsetenv("FAIFOCODE_FAKE_CURSOR_REJECT_ASK");
        });
        QTemporaryDir directory(QDir::tempPath() + "/kp-cleanup-XXXXXX");
        QVERIFY(directory.isValid());
        const QString executable = directory.filePath("fake-codex");
        const QString logPath = directory.filePath("provider.log");
        const QString claudePath = directory.filePath("fake-claude");
        const QString cursorPath = directory.filePath("fake-cursor");
        QVERIFY(writeFakeCodex(executable, logPath));
        QVERIFY(writeFakeClaude(claudePath, logPath));
        QVERIFY(writeFakeCursor(cursorPath, logPath));
        LocalJournal journal(directory.filePath("journal.sqlite"));
        StoredSession owner;
        owner.id = "owner";
        owner.generation = 1;
        owner.worktreePath = directory.path();
        owner.adapter = scenario == "owner-switched" ? QStringLiteral("claude") : provider;
        owner.state = "ready";
        owner.executionPolicy = "full";
        QVERIFY(journal.upsertSession(owner));
        if (scenario == "capacity") {
            auto filler = owner;
            filler.id = "filler";
            QVERIFY(journal.upsertSession(filler));
        }
        CodexAdapter adapter(executable);
        ClaudeAdapter claude(claudePath);
        CursorAdapter cursor(cursorPath);
        SessionHost host(&journal, &adapter, &claude, &cursor);
        const auto cleanup = qScopeGuard([&] {
            adapter.stop();
            claude.stop();
            cursor.stop();
        });
        auto ledger = journal.backgroundTasks();
        const QJsonObject context{{"owner", owner.id},    {"generation", owner.generation},
                                  {"provider", provider}, {"model", "unknown-model"},
                                  {"attempt", attempt},   {"path", "private-task-checkout"}};
        const QString key = QStringLiteral("verified-cleanup/1/T-1/test/1");
        QString result;
        const auto observe = [&](const QString& state, const QString&) { result = state; };
        if (scenario == "capacity") {
            // Fill the actual ledger queue with jobs that are independent of the cleanup owner.
            QString last;
            for (int index = 0; index < 100; ++index) {
                BackgroundTaskIntent filler{{"filler", 1, {}},
                                            QString::number(index),
                                            "process",
                                            "Queue fixture",
                                            QByteArray::number(index),
                                            60000,
                                            {}};
                const auto job = ledger.create(filler);
                QVERIFY(job.value("ok").toBool());
                last = job.value("task").toObject().value("task_id").toString();
            }
            for (int poll = 0; poll < 4; ++poll) {
                result.clear();
                host.managedTasks_->pollCleanupAgent(key, context, [] { return true; }, observe);
                QTRY_COMPARE(result, QStringLiteral("capacity"));
            }
            BackgroundTaskChange released;
            released.state = "failed";
            released.reason = "permission_denied";
            released.neverLaunched = true;
            QVERIFY(ledger.change(last, 1, released).value("ok").toBool());
        }
        host.managedTasks_->pollCleanupAgent(key, context, [] { return true; }, observe);
        QTRY_COMPARE(result, QStringLiteral("running"));
        const auto jobs = [&] { return ledger.list({owner.id, 1, {}}).value("tasks").toArray(); };
        QCOMPARE(jobs().size(), 1);
        const auto job = jobs().first().toObject();
        const auto execution = job.value("execution").toObject();
        QCOMPARE(execution.value("model").toString(), model);
        if (model == "gpt-5.6-luna")
            QCOMPARE(execution.value("effort"), QJsonValue("medium"));
        QCOMPARE(execution.value("origin_execution_policy"), QJsonValue("read-only"));
        const auto id = job.value("task_id").toString();
        QTRY_VERIFY_WITH_TIMEOUT(ledger.runtimeTask(id).value("ended_at").isDouble(), 8000);
        const auto terminal = ledger.runtimeTask(id);
        const auto child = terminal.value("execution_identity").toObject();
        const auto events = journal.eventsAfter(child.value("child_session_id").toString(),
                                                child.value("child_generation").toInteger(), 0, 30);
        QStringList errors;
        for (const auto& value : events) {
            const auto event = value.toObject();
            const auto body = event.value("payload").toObject();
            for (const auto key : {"message", "error"})
                if (body.value(key).isString())
                    errors.append(body.value(key).toString());
        }
        QVERIFY2(terminal.value("state") == (rejectMode ? "failed" : "completed"),
                 qPrintable(terminal.value("reason").toString() + ": " + errors.join(", ")));
        host.managedTasks_->pollCleanupAgent(key, context, [] { return true; }, observe);
        QCOMPARE(result, rejectMode ? QStringLiteral("retry") : QStringLiteral("completed"));
        QCOMPARE(jobs().size(), 1);
        QFile log(logPath);
        QVERIFY(log.open(QIODevice::ReadOnly));
        const auto calls = log.readAll();
        if (rejectMode) {
            QVERIFY(calls.contains("set_mode:ask"));
            QVERIFY(!calls.contains("prompt:"));
        }
        if (provider == "codex")
            QVERIFY(calls.contains("readOnly"));
        QVERIFY(!calls.contains("private-task-checkout"));
    }

    void mcpStartElectsOneDeliveryRoute_data() {
        QTest::addColumn<QString>("scenario");
        QTest::addColumn<QString>("policy");
        QTest::newRow("agent-success") << "success" << "resume";
        QTest::newRow("agent-failure") << "failure" << "resume";
        QTest::newRow("queued-resume") << "queued" << "resume";
        QTest::newRow("queued-notify") << "queued" << "notify";
        QTest::newRow("queued-resume-on-failure") << "queued" << "resume_on_failure";
        QTest::newRow("disconnect-and-retry") << "disconnect" << "resume";
        QTest::newRow("stop-fence") << "stop" << "resume";
        QTest::newRow("leader-interrupt-preserves-wake") << "leader-stop" << "resume";
#ifdef Q_OS_MACOS
        QTest::newRow("process-success") << "process" << "resume";
        QTest::newRow("process-failure") << "process-failure" << "resume";
        QTest::newRow("process-outlives-grace") << "process-running" << "resume";
        QTest::newRow("claude-sidecar-exit-preserves-wake") << "process-claude-exit" << "resume";
#endif
    }

    void mcpStartElectsOneDeliveryRoute() {
        QFETCH(QString, scenario);
        QFETCH(QString, policy);
        QTemporaryDir directory(QDir::tempPath() + "/kp-grace-XXXXXX");
        QVERIFY(directory.isValid());
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        const auto executable = directory.filePath("fake-codex");
        QVERIFY(writeFakeCodex(executable, directory.filePath("provider.log")));
        LocalJournal journal(directory.filePath("journal.sqlite"));
        StoredSession stored;
        stored.id = "owner";
        stored.worktreePath = cwd;
        const bool claudeExit = scenario == "process-claude-exit";
        stored.adapter = claudeExit ? "claude" : "codex";
        stored.state = "ready";
        const bool queued = scenario == "queued" || scenario == "disconnect" ||
                            scenario == "stop" || scenario == "leader-stop";
        stored.executionPolicy = queued ? "ask" : "full";
        QVERIFY(journal.upsertSession(stored));
        CodexAdapter adapter(executable);
        const auto sidecar = directory.filePath("fake-claude");
        QVERIFY(!claudeExit || writeFakeClaude(sidecar, directory.filePath("claude.log")));
        ClaudeAdapter claude(sidecar);
        SessionHost host(&journal, &adapter, claudeExit ? &claude : nullptr);
        const auto cleanup = qScopeGuard([&] { adapter.stop(); });
        if (claudeExit) {
            claude.call("model/list", {}, [](const QJsonObject&, const QString&) {});
            QTRY_VERIFY(claude.isReady());
        }
        QVERIFY(host.managedTasks_);
        QCOMPARE(host.managedTasks_->startReplyGraceMs_, 10000);
        const bool running = scenario == "process-running" || claudeExit;
        if (scenario == "queued")
            host.managedTasks_->startReplyGraceMs_ = 500;
        if (scenario == "process-running")
            host.managedTasks_->startReplyGraceMs_ = 3500;
        auto& owner = host.sessions_["owner"];
        owner.stored.currentTurnSequence = 1;
        owner.stored.turnId = "mcp-fixture-turn";
        owner.stored.state = "running";
        const auto bootstrap =
            owner.mutationOrigin.prepare("owner", 1, 1, stored.executionPolicy, false);
        QVERIFY(owner.mutationOrigin.activate(bootstrap.transportEpoch));
        LocalIpcServer server(&host, directory.filePath("ipc.sock"), "user-token");
        QVERIFY2(server.listen(), qPrintable(server.errorString()));
        const auto token = host.agentToken("owner");

        Client inspector;
        inspector.socket.connectToServer(server.fullServerName());
        QTRY_COMPARE(inspector.socket.state(), QLocalSocket::ConnectedState);
        const auto hello = inspector.call(request("daemon.hello", {{"agent_token", token}}));
        QCOMPARE(hello.value("managed_start_reply"), "grace_v1");

        const auto startMcp = [&](QProcess& mcp) {
            auto env = QProcessEnvironment::systemEnvironment();
            env.insert(agent_tools::socketVariable, server.fullServerName());
            env.insert(agent_tools::tokenVariable, token);
            env.insert(agent_tools::mutationVariable, bootstrap.credential);
            mcp.setProcessEnvironment(env);
            mcp.start(FAIFOENGINE_TEST_EXECUTABLE, {"--mcp-agents"});
            return mcp.waitForStarted();
        };
        const bool process = scenario.startsWith("process");
        const bool fails = scenario.endsWith("failure");
        QJsonObject spec{{"client_request_id", "stable-key"},
                         {"kind", process ? "process" : "agent"},
                         {"title", "Grace fixture"},
                         {"timeout_ms", 30000},
                         {"on_completion", policy}};
        if (process) {
            const auto command = running ? "while [ ! -f continue-fixture ]; do sleep .05; done"
                                 : fails ? "exit 7"
                                         : "printf ok";
            spec.insert("execution_spec",
                        QJsonObject{{"argv", QJsonArray{"/bin/sh", "-c", command}},
                                    {"env_delta", QJsonObject{}},
                                    {"cwd", cwd}});
        } else {
            spec.insert("execution_spec",
                        QJsonObject{{"prompt", fails ? "fail-start" : "fixture"}});
        }
        const auto callStart = [&](QProcess& mcp, int callId) {
            const QJsonObject call{
                {"jsonrpc", "2.0"},
                {"id", callId},
                {"method", "tools/call"},
                {"params", QJsonObject{{"name", "background_task_start"}, {"arguments", spec}}}};
            return mcp.write(QJsonDocument(call).toJson(QJsonDocument::Compact) + '\n') > 0;
        };
        const auto receive = [](QProcess& mcp) {
            return QJsonDocument::fromJson(mcp.readLine()).object().value("result").toObject();
        };
        const auto parse = [](const QJsonObject& result) {
            if (result.value("content").toArray().isEmpty())
                return QJsonObject{};
            return QJsonDocument::fromJson(result.value("content")
                                               .toArray()
                                               .first()
                                               .toObject()
                                               .value("text")
                                               .toString()
                                               .toUtf8())
                .object();
        };
        auto ledger = journal.backgroundTasks();
        const BackgroundTaskOwner taskOwner{"owner", 1, {}};
        const auto tasks = [&] { return ledger.list(taskOwner).value("tasks").toArray(); };
        QProcess mcp;
        const auto stopMcp = qScopeGuard([&] {
            if (mcp.state() != QProcess::NotRunning) {
                mcp.kill();
                mcp.waitForFinished();
            }
        });
        QVERIFY(startMcp(mcp));
        QVERIFY(callStart(mcp, 1));
        QTRY_COMPARE_WITH_TIMEOUT(tasks().size(), 1, 6000);
        const auto id = tasks().first().toObject().value("task_id").toString();
        QVERIFY(!id.isEmpty());
        if (queued) {
            QCOMPARE(inspector.call(request("session.task.get", {{"task_id", id}}))
                         .value("task")
                         .toObject()
                         .value("state"),
                     "queued");
            if (scenario != "queued") {
                QVERIFY(!mcp.canReadLine()); // Another IPC call answered during the grace window.
                auto retrySpec = spec;
                retrySpec.insert("_faifocode_start_reply", "grace_v1");
                retrySpec.insert(mutationOriginField, bootstrap.credential);
                QCOMPARE(
                    inspector.call(request("session.task.start", retrySpec)).value("error_code"),
                    "start_in_progress");
            }
        }
        const auto resolve = [&] {
            if (host.managedTasks_->permissions_.size() != 1)
                return false;
            return host.managedTasks_->permission(*host.managedTasks_->permissions_.keyBegin(),
                                                  {{"decision", "accept"}});
        };
        if (scenario == "disconnect") {
            mcp.kill();
            QVERIFY(mcp.waitForFinished());
            QTRY_COMPARE(host.managedTasks_->permissions_.size(), 1);
            QVERIFY(resolve());
            QTRY_COMPARE_WITH_TIMEOUT(ledger.runtimeTask(id).value("state"), "completed", 7000);
            QVERIFY(startMcp(mcp));
            QVERIFY(callStart(mcp, 2));
        }
        if (scenario == "stop")
            host.managedTasks_->hold(taskOwner, "user_stopped");
        if (scenario == "leader-stop") {
            host.sessions_["owner"].stored.threadId = "fixture-thread";
            const auto reply = host.interrupt(
                {{"session_id", "owner"}, {"session_generation", 1}, {"stopped_by", "leader"}});
            QVERIFY(reply.value("ok").toBool());
        }
        if (claudeExit) {
            QTRY_COMPARE(ledger.runtimeTask(id).value("state"), "running");
            QVERIFY(host.managedTasks_->startReplies_.contains(id));
            auto* process = claude.findChild<QProcess*>();
            QVERIFY(process);
            process->kill();
            QTRY_COMPARE(host.sessions_.value("owner").stored.state, "offline");
            // Check before opening the gate, so grace expiry cannot mask a stale reservation.
            QVERIFY(!host.managedTasks_->startReplies_.contains(id));
        }
        QTRY_VERIFY_WITH_TIMEOUT(mcp.canReadLine(), 12000);
        const auto result = receive(mcp);
        QVERIFY(!result.value("isError").toBool());
        const auto reply = parse(result);
        QVERIFY(reply.value("accepted").toBool());
        const auto record = reply.value("task").toObject();
        QCOMPARE(record.value("task_id"), id);
        const bool background =
            scenario == "queued" || scenario == "stop" || scenario == "leader-stop" || running;
        QCOMPARE(reply.value("delivery"), background ? "background" : "inline");
        QCOMPARE(record.value("state"), running      ? "running"
                                        : background ? "queued"
                                        : fails      ? "failed"
                                                     : "completed");
        if (background) {
            if (running) {
                QFile gate(directory.filePath("continue-fixture"));
                QVERIFY(gate.open(QIODevice::WriteOnly));
            } else {
                QTRY_COMPARE(host.managedTasks_->permissions_.size(), 1);
                QVERIFY(resolve());
            }
            QTRY_COMPARE_WITH_TIMEOUT(ledger.runtimeTask(id).value("state"), "completed", 7000);
            const auto completion = ledger.runtimeTask(id).value("completion").toObject();
            QVERIFY(completion.value("reason") != "inline_start_reply");
            if (scenario == "leader-stop") {
                QCOMPARE(completion.value("status"), "pending");
                QVERIFY(completion.value("reason") != "user_stopped");
            }
            if (policy != "resume")
                QCOMPARE(completion.value("reason"), "notify_only");
            if (claudeExit) {
                const auto eventId = ledger.runtimeTask(id).value("completion_event_id");
                QVERIFY(eventId.isString());
                QTRY_COMPARE_WITH_TIMEOUT(
                    ledger.runtimeTask(id).value("completion").toObject().value("status"),
                    "delivered", 12000);
                int wakes = 0;
                for (const auto& event : journal.eventsAfter("owner", 1, 0)) {
                    if (event.toObject().value("payload").toObject().value(
                            "background_task_event_id") == eventId)
                        ++wakes;
                }
                QCOMPARE(wakes, 1);
                QCOMPARE(tasks().size(), 1);
                return;
            }
        } else {
            QCOMPARE(reply.value("output_reference"), id);
            QCOMPARE(record.value("completion").toObject().value("reason"), "inline_start_reply");
            QCOMPARE(record.value("completion").toObject().value("status"), "suppressed");
        }
        // Once the leader has fenced the origin, a new authenticated turn would
        // be needed to retry. This case only exercises the interrupted waiter.
        if (scenario == "leader-stop") {
            QCOMPARE(tasks().size(), 1);
            return;
        }
        QVERIFY(callStart(mcp, 3));
        QTRY_VERIFY(mcp.canReadLine());
        const auto replay = parse(receive(mcp));
        QVERIFY(replay.value("reused").toBool());
        QCOMPARE(replay.value("delivery"), reply.value("delivery"));
        QCOMPARE(replay.value("task").toObject().value("task_id"), id);
        QCOMPARE(tasks().size(), 1);
        QCOMPARE(host.sessions_.value("owner").stored.turnId, "mcp-fixture-turn");
    }

    void engineRestartPreservesChosenDelivery_data() {
        QTest::addColumn<QString>("routeBeforeRestart");
        QTest::newRow("before-election") << "waiting";
        QTest::newRow("after-background-reply") << "background";
        QTest::newRow("after-inline-commit") << "inline";
    }

    void engineRestartPreservesChosenDelivery() {
        QFETCH(QString, routeBeforeRestart);
        const bool inlined = routeBeforeRestart == "inline";
        QTemporaryDir directory(QDir::tempPath() + "/kp-grst-XXXXXX");
        QVERIFY(directory.isValid());
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        const auto db = directory.filePath("journal.sqlite");
        const auto codex = directory.filePath("fake-codex");
        QVERIFY(writeFakeCodex(codex, directory.filePath("provider.log")));
        const QJsonObject spec{{"client_request_id", "restart-stable-key"},
                               {"kind", "agent"},
                               {"title", "Restart fixture"},
                               {"timeout_ms", 30000},
                               {"on_completion", "resume"},
                               {"_faifocode_start_reply", "grace_v1"},
                               {"execution_spec", QJsonObject{{"prompt", "fixture"}}}};
        const auto connectClient = [](Client& client, const LocalIpcServer& server) {
            client.socket.connectToServer(server.fullServerName());
            QTRY_COMPARE(client.socket.state(), QLocalSocket::ConnectedState);
            QVERIFY(client.call(request("daemon.hello", {{"token", "user-token"}}))
                        .value("ok")
                        .toBool());
        };
        QString id;
        {
            LocalJournal journal(db);
            StoredSession owner;
            owner.id = "owner";
            owner.worktreePath = cwd;
            owner.adapter = "codex";
            owner.state = "ready";
            owner.executionPolicy = inlined ? "full" : "ask";
            QVERIFY(journal.upsertSession(owner));
            CodexAdapter adapter(codex);
            SessionHost engine(&journal, &adapter);
            const auto stop = qScopeGuard([&] { adapter.stop(); });
            QVERIFY(engine.managedTasks_);
            if (routeBeforeRestart == "background")
                engine.managedTasks_->startReplyGraceMs_ = 600;
            LocalIpcServer server(&engine, directory.filePath("first.sock"), "user-token");
            QVERIFY2(server.listen(), qPrintable(server.errorString()));
            Client client;
            connectClient(client, server);
            if (routeBeforeRestart == "waiting") {
                client.send(request("session.task.start", spec, "owner"));
                Client inspector;
                connectClient(inspector, server);
                const auto list = [&] {
                    return inspector.call(request("session.task.list", {}, "owner"))
                        .value("tasks")
                        .toArray();
                };
                QTRY_COMPARE(list().size(), 1);
                id = list().first().toObject().value("task_id").toString();
                QCOMPARE(inspector.call(request("session.task.start", spec, "owner"))
                             .value("error_code"),
                         "start_in_progress");
            } else {
                const auto accepted = client.call(request("session.task.start", spec, "owner"));
                QCOMPARE(accepted.value("delivery"), routeBeforeRestart);
                id = accepted.value("task").toObject().value("task_id").toString();
            }
            QVERIFY(!id.isEmpty());
        }
        // New DB connection, SessionHost, provider adapter and authenticated IPC
        // endpoint. Reopen twice to verify no second wake for the same receipt.
        for (const auto* endpoint : {"second.sock", "third.sock"}) {
            LocalJournal journal(db);
            CodexAdapter adapter(codex);
            SessionHost engine(&journal, &adapter);
            const auto stop = qScopeGuard([&] { adapter.stop(); });
            LocalIpcServer server(&engine, directory.filePath(endpoint), "user-token");
            QVERIFY2(server.listen(), qPrintable(server.errorString()));
            Client client;
            connectClient(client, server);
            const auto retained = [&] {
                return client.call(request("session.task.get", {{"task_id", id}}, "owner"))
                    .value("task")
                    .toObject();
            };
            QTRY_COMPARE(retained().value("state"), inlined ? "completed" : "interrupted");
            const auto retry = client.call(request("session.task.start", spec, "owner"));
            QVERIFY(retry.value("reused").toBool());
            QCOMPARE(retry.value("delivery"), inlined ? "inline" : "background");
            QCOMPARE(retry.value("task").toObject().value("task_id"), id);
            const auto list = client.call(request("session.task.list", {}, "owner"));
            QCOMPARE(list.value("tasks").toArray().size(), 1);
            const auto event = retained().value("completion_event_id");
            QVERIFY(event.isString());
            const auto wakeCount = [&] {
                int matching = 0;
                for (const auto& value : journal.eventsAfter("owner", 1, 0))
                    matching += value.toObject().value("payload").toObject().value(
                                    "background_task_event_id") == event;
                return matching;
            };
            if (inlined) {
                QCOMPARE(retained().value("completion").toObject().value("reason"),
                         "inline_start_reply");
            } else {
                QTRY_COMPARE_WITH_TIMEOUT(retained().value("completion").toObject().value("status"),
                                          "delivered", 12000);
            }
            QCOMPARE(wakeCount(), inlined ? 0 : 1);
        }
    }

    void authenticatedAgentUsesBoundOwnerAndCompleteRegistry() {
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        QVERIFY(writeFakeCodex(directory.filePath(fixtureName("fake-codex")),
                               directory.filePath("provider.log")));
        LocalJournal journal(directory.filePath("journal.sqlite"));
        for (const auto& id : {"owner", "other"}) {
            StoredSession session;
            session.id = id;
            session.worktreePath = cwd;
            session.adapter = "codex";
            session.state = "ready";
            session.executionPolicy = "full";
            QVERIFY(journal.upsertSession(session));
        }
        CodexAdapter adapter(directory.filePath(fixtureName("fake-codex")));
        SessionHost host(&journal, &adapter);
        const auto cleanup = qScopeGuard([&] { adapter.stop(); });
        LocalIpcServer server(&host, directory.filePath("ipc.sock"), "user-token");
        QVERIFY2(server.listen(), qPrintable(server.errorString()));
        Client unauthenticated;
        unauthenticated.socket.connectToServer(server.fullServerName());
        QTRY_COMPARE(unauthenticated.socket.state(), QLocalSocket::ConnectedState);
        const auto denied = unauthenticated.call(request("session.task.list", {}, "owner"));
        QCOMPARE(denied.value("error_code"), "authentication_required");
        // The server closes a connection after an unauthenticated request.
        Client unauthenticatedStart;
        unauthenticatedStart.socket.connectToServer(server.fullServerName());
        QTRY_COMPARE(unauthenticatedStart.socket.state(), QLocalSocket::ConnectedState);
        QCOMPARE(unauthenticatedStart.call(request("session.task.start", {}, "owner"))
                     .value("error_code"),
                 "authentication_required");

        Client agent;
        agent.socket.connectToServer(server.fullServerName());
        QTRY_COMPARE(agent.socket.state(), QLocalSocket::ConnectedState);
        QVERIFY(agent.call(request("daemon.hello", {{"agent_token", host.agentToken("owner")}}))
                    .value("ok")
                    .toBool());
        auto ledger = journal.backgroundTasks();
        QCOMPARE(agent.call(request("session.task.start", {}, "other")).value("error_code"),
                 "stale_origin");
        QVERIFY(ledger.list({"owner", 1, {}}).value("tasks").toArray().isEmpty());
        QString last;
        for (int index = 0; index < 20; ++index) {
            BackgroundTaskIntent intent{{"owner", 1, "turn"},
                                        QString::number(index),
                                        "process",
                                        "Fixture",
                                        QByteArray::number(index),
                                        60000,
                                        {}};
            const auto created = ledger.create(intent);
            QVERIFY(created.value("ok").toBool());
            last = created.value("task").toObject().value("task_id").toString();
            BackgroundTaskChange failed;
            failed.state = "failed";
            failed.reason = "permission_denied";
            failed.neverLaunched = true;
            QVERIFY(ledger.change(last, 1, failed).value("ok").toBool());
        }
        // A forged envelope cannot select the other conversation; the server
        // derives the owner from the conversation credential instead.
        const auto page = agent.call(request("session.task.list", {{"limit", 17}}, "other"));
        QVERIFY(page.value("ok").toBool());
        QCOMPARE(page.value("tasks").toArray().size(), 17);
        QVERIFY(!page.value("next_cursor").toString().isEmpty());
        const auto tail = agent.call(request(
            "session.task.list", {{"cursor", page.value("next_cursor")}, {"limit", 17}}, "other"));
        QCOMPARE(tail.value("tasks").toArray().size(), 3);
        QCOMPARE(agent.call(request("session.task.get", {{"task_id", last}}, "other"))
                     .value("task")
                     .toObject()
                     .value("owner_session_id"),
                 "owner");
        QCOMPARE(agent.call(request("session.task.stop", {{"task_id", last}}, "other"))
                     .value("error_code"),
                 "stale_origin");
        QVERIFY(agent.call(request("session.task.output", {{"task_id", last}}, "other"))
                    .value("ok")
                    .toBool());
        QCOMPARE(agent
                     .call(request("session.task.resolve_cleanup",
                                   {{"task_id", last}, {"revision", 2}}, "owner"))
                     .value("error_code"),
                 "forbidden");
        QCOMPARE(agent.call(request("storage.settings", {}, "owner")).value("error_code"),
                 "forbidden");
        Client user;
        user.socket.connectToServer(server.fullServerName());
        QTRY_COMPARE(user.socket.state(), QLocalSocket::ConnectedState);
        QVERIFY(user.call(request("daemon.hello", {{"token", "user-token"}, {"client_id", "test"}}))
                    .value("ok")
                    .toBool());
        QVERIFY(user.call(request("session.task.get", {{"task_id", last}}, "other"))
                    .value("ok")
                    .toBool() == false);
        StoredSession replacement;
        for (const auto& stored : journal.sessions())
            if (stored.id == "owner")
                replacement = stored;
        replacement.generation = 2;
        QVERIFY(journal.upsertSession(replacement));
        // Local administration retains access to the old generation; agent
        // credentials have no such grant.
        QVERIFY(user.call(request("session.task.get", {{"task_id", last}}, "owner"))
                    .value("ok")
                    .toBool());
        QVERIFY(!agent.call(request("session.task.get", {{"task_id", last}}, "owner"))
                     .value("ok")
                     .toBool());
    }
};
} // namespace faifocode::daemon
QTEST_GUILESS_MAIN(faifocode::daemon::ManagedTaskIpcTest)
#include "ManagedTaskIpcTest.moc"
