#include "runtime/executor/NativeJobClient.h"
#include "runtime/executor/NativeJobControlAddress.h"
#include "runtime/executor/NativeJobLease.h"
#include "runtime/executor/NativeProcessIdentity.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QProcess>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>
#include <csignal>
#include <unistd.h>
#ifdef Q_OS_MACOS
#include <libproc.h>
#endif

using namespace faifocode::daemon::executor;

namespace {
class Executor final {
  public:
    QTemporaryDir directory{QStringLiteral("/tmp/faifocode-job-XXXXXX")};
    QString taskId{QUuid::createUuid().toString(QUuid::WithoutBraces)};
    QString lease{QUuid::createUuid().toString(QUuid::WithoutBraces)};
    QProcess helper;
    QLocalSocket socket;
    QByteArray buffer;
    QList<QJsonObject> messages;
    bool doneReceived{false};
    bool helperStarted{false};
    QJsonObject startupDiagnostics;

    ~Executor() {
        if (helper.state() == QProcess::NotRunning)
            return;
        if (socket.state() != QLocalSocket::ConnectedState)
            reconnect();
        if (doneReceived) {
            send({{"op", "ack"}});
            if (helper.waitForFinished(1500))
                return;
        }
        send({{"op", "stop"}, {"reason", "cancelled"}});
        const auto done = receive("done", 4500);
        if (!done.isEmpty())
            send({{"op", "ack"}});
        if (!helper.waitForFinished(1500)) {
            // Test-owned receipt identities only, with the production birth check.
            const auto metadata = receipt();
            for (const auto value : metadata.value("known_processes").toArray()) {
                const auto identity = value.toObject();
                QString error;
                signalIdentity(
                    {identity.value("pid").toInteger(), 0, 0, identity.value("birth").toString()},
                    SIGKILL, &error);
            }
            helper.terminate();
            if (!helper.waitForFinished(4000)) {
                helper.kill();
                helper.waitForFinished();
            }
        }
    }

    QString path() const { return QFileInfo(directory.path()).canonicalFilePath(); }
    QJsonObject receipt() const {
        QFile file(path() + "/executor.json");
        if (!file.open(QIODevice::ReadOnly))
            return {};
        return QJsonDocument::fromJson(file.readAll()).object();
    }
    QJsonObject diagnosticState() const {
        const bool exited = helperStarted && helper.state() == QProcess::NotRunning;
        return {{"process_state", int(helper.state())},
                {"process_error", int(helper.error())},
                {"exit_information_valid", exited},
                {"exit_status", exited ? QJsonValue(int(helper.exitStatus())) : QJsonValue()},
                {"exit_code", exited ? QJsonValue(helper.exitCode()) : QJsonValue()},
                {"socket_state", int(socket.state())},
                {"socket_error", int(socket.error())}};
    }
    bool start() {
        QElapsedTimer elapsed;
        elapsed.start();
        QString phase = "directory";
        bool readyReceived = false;
        const auto capture = qScopeGuard([&] {
            startupDiagnostics = diagnosticState();
            startupDiagnostics.insert("phase", phase);
            startupDiagnostics.insert("elapsed_ms", elapsed.elapsed());
            startupDiagnostics.insert("directory_valid", directory.isValid());
            startupDiagnostics.insert("process_started", helperStarted);
            startupDiagnostics.insert("ready_received", readyReceived);
        });
        if (!directory.isValid())
            return false;
        phase = "process_start";
        helper.start(QStringLiteral(FAIFOCODE_JOB_EXECUTOR_PATH), {path(), taskId, lease});
        if (!helper.waitForStarted())
            return false;
        helperStarted = true;
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 3000) {
            phase = "connect";
            if (reconnect()) {
                phase = "ready";
                readyReceived = !receive("ready").isEmpty();
                return readyReceived;
            }
            QTest::qWait(20);
        }
        return false;
    }
    bool reconnect() {
        socket.abort();
        buffer.clear();
        messages.clear();
        socket.connectToServer(controlAddress(path(), lease));
        if (!socket.waitForConnected(100))
            return false;
        send({{"op", "auth"}, {"lease_id", lease}});
        return true;
    }
    void send(const QJsonObject& value) {
        if (socket.state() == QLocalSocket::ConnectedState) {
            socket.write(QJsonDocument(value).toJson(QJsonDocument::Compact) + '\n');
            socket.flush();
        }
    }
    QJsonObject receive(const QString& event, int timeout = 5000) {
        QElapsedTimer timer;
        timer.start();
        qint64 pulse = 0;
        while (timer.elapsed() < timeout) {
            for (qsizetype i = 0; i < messages.size(); ++i)
                if (messages[i].value("event") == event) {
                    if (event == "done")
                        doneReceived = true;
                    return messages.takeAt(i);
                }
            if (timer.elapsed() - pulse > 750) {
                send({{"op", "ping"}});
                pulse = timer.elapsed();
            }
            socket.waitForReadyRead(20);
            buffer.append(socket.readAll());
            for (auto end = buffer.indexOf('\n'); end >= 0; end = buffer.indexOf('\n')) {
                messages.append(QJsonDocument::fromJson(buffer.left(end)).object());
                buffer.remove(0, end + 1);
            }
            QCoreApplication::processEvents();
        }
        return {};
    }
    void execute(const QJsonArray& argv, int timeout = 30000) {
        send({{"op", "start"},
              {"execution",
               QJsonObject{{"argv", argv}, {"cwd", path()}, {"env_delta", QJsonObject{}}}},
              {"remaining_timeout_ms", timeout}});
    }
};
} // namespace

class NativeJobExecutorTest final : public QObject {
    Q_OBJECT

  private slots:
    void stoppingBeforeTheIdentityCommitNeverExecutesWorkload() {
        Executor executor;
        QVERIFY(executor.start());
        const auto marker = executor.path() + "/must-not-run";
        const QJsonObject start{
            {"op", "start"},
            {"execution", QJsonObject{{"argv", QJsonArray{"/bin/sh", "-c", "touch must-not-run"}},
                                      {"cwd", executor.path()},
                                      {"env_delta", QJsonObject{}}}},
            {"remaining_timeout_ms", 10000}};
        const QJsonObject stop{{"op", "stop"}, {"reason", "cancelled"}, {"lease", executor.lease}};
        auto authorized = start;
        authorized.insert("lease", executor.lease);
        // One frame batch is consumed before the pre-exec notifier can run.
        executor.socket.write(QJsonDocument(authorized).toJson(QJsonDocument::Compact) + '\n' +
                              QJsonDocument(stop).toJson(QJsonDocument::Compact) + '\n');
        executor.socket.flush();
        const auto done = executor.receive("done");
        QCOMPARE(done.value("state"), "cancelled");
        QVERIFY(!done.value("root_started").toBool());
        QVERIFY(!QFileInfo::exists(marker));
    }

    void shortLivedCommandsHaveDurableBirthIdentityBeforeExec() {
        for (int index = 0; index < 12; ++index) {
            Executor executor;
            const auto diagnostics = qScopeGuard([&] {
                if (!QTest::currentTestFailed() &&
                    !qEnvironmentVariableIsSet("FAIFOCODE_MANAGED_TASK_DIAGNOSTICS"))
                    return;
                // This guard runs before Executor's destructor can reconnect or stop it.
                auto summary = executor.startupDiagnostics;
                summary.insert("iteration", index + 1);
                summary.insert("before_cleanup", executor.diagnosticState());
                QFile metadata(executor.path() + "/executor.json");
                bool readable = false;
                if (metadata.open(QIODevice::ReadOnly)) {
                    const auto bytes = metadata.read(128 * 1024);
                    QJsonParseError error;
                    const auto document = QJsonDocument::fromJson(bytes, &error);
                    readable = metadata.atEnd() && error.error == QJsonParseError::NoError &&
                               document.isObject();
                }
                summary.insert("receipt_readable", readable);
                qWarning().noquote() << "Native helper bootstrap:"
                                     << QJsonDocument(summary).toJson(QJsonDocument::Compact);
            });
            QVERIFY(executor.start());
            executor.execute({"/usr/bin/true"});
            const auto done = executor.receive("done");
            QCOMPARE(done.value("state"), "completed");
            QCOMPARE(done.value("cleanup_status"), "best_effort_complete");
            QVERIFY(done.value("launch_gate_committed").toBool());
            QVERIFY(!done.value("root_identity").toObject().value("birth").toString().isEmpty());
            QVERIFY(executor.receipt().value("launch_gate_committed").toBool());
        }
    }

    void timeoutReclaimsObservedDetachedDescendantByBirthIdentity() {
        Executor executor;
        QVERIFY(executor.start());
        executor.execute({QStringLiteral(FAIFOCODE_JOB_WORKLOAD_PATH)}, 1500);
        const auto running = executor.receive("running");
        QVERIFY(!running.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(executor.receipt().value("known_processes").toArray().size() >= 2,
                                 1000);
        const auto before = executor.receipt().value("known_processes").toArray();
        const auto root = running.value("root_identity").toObject();
        bool detached = false;
        for (const auto value : before)
            if (value.toObject().value("process_group") != root.value("process_group"))
                detached = true;
        QVERIFY(detached);
        const auto done = executor.receive("done");
        QVERIFY2(done.value("state") == "timed_out", qPrintable(QJsonDocument(done).toJson()));
        QCOMPARE(done.value("cleanup_status"), "best_effort_complete");
        for (const auto value : before) {
            const auto old = value.toObject();
            const auto current = inspect(old.value("pid").toInteger());
            QVERIFY(!current || current->birth != old.value("birth").toString() || current->zombie);
        }
    }

    void supervisorCrashVerifiesAnEmptyProcessGroupWithoutAttention() {
        Executor fixture;
        QVERIFY(fixture.start());
        fixture.execute({"/bin/sleep", "60"});
        const auto running = fixture.receive("running");
        const auto root = running.value("root_identity").toObject();
        QVERIFY(!root.isEmpty());
        fixture.socket.abort();
        fixture.helper.kill();
        QVERIFY(fixture.helper.waitForFinished());
        NativeJobClient recovered(QStringLiteral(FAIFOCODE_JOB_EXECUTOR_PATH), fixture.path(),
                                  fixture.taskId, fixture.lease);
        QJsonObject done;
        QString error;
        QVERIFY(recovered.reconnect(
            [&](const QJsonObject& value) {
                if (value.value("event") == "done")
                    done = value;
            },
            &error));
        QTRY_VERIFY_WITH_TIMEOUT(!done.isEmpty() && done.value("executor_stopped").toBool(),
                                 NativeJobLeaseMs + 5000);
        // The OS reports the job's process group empty: verified, never needs_attention.
        QCOMPARE(done.value("state"), "interrupted");
        QCOMPARE(done.value("cleanup_status"), "verified");
        QCOMPARE(done.value("cleanup_verification"), "process_group_empty");
        QVERIFY(done.value("reason").toString().isEmpty());
        const auto current = inspect(root.value("pid").toInteger());
        QVERIFY(!current || current->birth != root.value("birth").toString() || current->zombie);
        recovered.acknowledge();
    }

    void daemonClientCommitsHandshakeBeforeLaunchAndReconnectNeverReplays() {
        Executor fixture;
        const auto execution = QJsonObject{{"argv", QJsonArray{"/bin/sleep", "2"}},
                                           {"cwd", fixture.path()},
                                           {"env_delta", QJsonObject{}}};
        QJsonObject done;
        QJsonObject ready;
        QString error;
        int handshakes = 0;
        {
            NativeJobClient client(QStringLiteral(FAIFOCODE_JOB_EXECUTOR_PATH), fixture.path(),
                                   fixture.taskId, fixture.lease);
            QVERIFY2(client.start(
                         execution, 10000,
                         [&](const QJsonObject& receipt) {
                             ++handshakes;
                             ready = receipt;
                             // The workload cannot precede the durable host handshake.
                             return !receipt.value("launch_attempted").toBool() &&
                                    receipt.value("root_identity").toObject().isEmpty();
                         },
                         [&](const QJsonObject& value) {
                             if (value.value("event") == "done")
                                 done = value;
                         },
                         &error),
                     qPrintable(error));
            QTRY_VERIFY_WITH_TIMEOUT(fixture.receipt().value("root_started").toBool(), 3000);
            QCOMPARE(handshakes, 1);
        } // Simulated daemon connection loss; the independent supervisor stays alive.
        NativeJobClient recovered(QStringLiteral(FAIFOCODE_JOB_EXECUTOR_PATH), fixture.path(),
                                  fixture.taskId, fixture.lease);
        QVERIFY2(recovered.reconnect(
                     [&](const QJsonObject& value) {
                         if (value.value("event") == "done")
                             done = value;
                     },
                     &error),
                 qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(!done.isEmpty(), 5000);
        QCOMPARE(done.value("state"), "completed");
        QCOMPARE(done.value("cleanup_status"), "best_effort_complete");
        QCOMPARE(handshakes, 1);
        recovered.acknowledge();
        const auto supervisor = ready.value("supervisor_identity").toObject();
        QTRY_VERIFY_WITH_TIMEOUT(!inspect(supervisor.value("pid").toInteger()) ||
                                     inspect(supervisor.value("pid").toInteger())->zombie,
                                 3000);
    }

    void daemonClientReauthenticatesAfterMissingHeartbeatsWithoutReplaying() {
        Executor fixture;
        NativeJobClient client(QStringLiteral(FAIFOCODE_JOB_EXECUTOR_PATH), fixture.path(),
                               fixture.taskId, fixture.lease);
        const QJsonObject execution{
            {"argv",
             QJsonArray{"/bin/sh", "-c",
                        "printf X >> launched; while [ ! -f release ]; do sleep 0.1; done"}},
            {"cwd", fixture.path()}};
        int readyEvents = 0;
        int handshakes = 0;
        QJsonObject done;
        QString error;
        QVERIFY2(client.start(
                     execution, 30000,
                     [&](const QJsonObject&) {
                         ++handshakes;
                         return true;
                     },
                     [&](const QJsonObject& event) {
                         if (event.value("event") == "ready")
                             ++readyEvents;
                         if (event.value("event") == "done")
                             done = event;
                     },
                     &error),
                 qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(fixture.path() + "/launched"), 5000);
        const auto supervisor = fixture.receipt().value("supervisor_identity").toObject();
        const NativeProcessIdentity identity{supervisor.value("pid").toInteger(), 0, 0,
                                             supervisor.value("birth").toString()};
        const auto stopOnFailure = qScopeGuard([&] {
            if (done.value("state") == "completed")
                return;
            QString ignored;
            signalIdentity(identity, SIGCONT, &ignored);
            signalIdentity(identity, SIGTERM, &ignored);
        });
        QCOMPARE(readyEvents, 1);
        QVERIFY2(signalIdentity(identity, SIGSTOP, &error), qPrintable(error));
        // Let the existing client cross its 1.5 s silence threshold while leaving time to
        // authenticate on a new connection before the supervisor's macOS lease expires.
        QTest::qWait(3000);
        QVERIFY2(signalIdentity(identity, SIGCONT, &error), qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(readyEvents >= 2, 6000);
        QVERIFY(done.isEmpty());
        QFile release(fixture.path() + "/release");
        QVERIFY(release.open(QIODevice::WriteOnly));
        release.close();
        QTRY_VERIFY_WITH_TIMEOUT(!done.isEmpty(), 5000);
        QCOMPARE(done.value("state"), "completed");
        client.acknowledge();
        QCOMPARE(handshakes, 1);
        QFile marker(fixture.path() + "/launched");
        QVERIFY(marker.open(QIODevice::ReadOnly));
        QCOMPARE(marker.readAll(), QByteArray("X"));
    }

    void daemonClientRefusesWorkloadWhenHostHandshakeCannotCommit() {
        Executor fixture;
        NativeJobClient client(QStringLiteral(FAIFOCODE_JOB_EXECUTOR_PATH), fixture.path(),
                               fixture.taskId, fixture.lease);
        QJsonObject result;
        QString error;
        QVERIFY(client.start(
            {{"argv", QJsonArray{"/bin/sleep", "60"}}, {"cwd", fixture.path()}}, 10000,
            [](const QJsonObject&) { return false; },
            [&](const QJsonObject& value) {
                if (value.value("event") == "done")
                    result = value;
            },
            &error));
        QTRY_VERIFY_WITH_TIMEOUT(!result.isEmpty(), 3000);
        QCOMPARE(result.value("state"), "interrupted");
        QVERIFY(!result.value("launch_attempted").toBool());
        QVERIFY(result.value("root_identity").toObject().isEmpty());
        QCOMPARE(result.value("cleanup_status"), "not_required");
        client.acknowledge();
    }

    void runtimeCheckReportsTheSqliteDriver() {
        QProcess check;
        check.start(QStringLiteral(FAIFOCODE_JOB_EXECUTOR_PATH), {"--check-runtime"});
        QVERIFY(check.waitForFinished(10000));
        QCOMPARE(check.exitCode(), 0);
        QCOMPARE(check.readAllStandardOutput().trimmed(), "faifocode-job-executor runtime ok");
    }

    // The output spool opens before the control socket. A failure there launched nothing, so
    // the receipt says failed/handshake_failed and the client ends the job.
    void outputSpoolFailureLeavesAFailedHandshakeReceipt() {
        Executor fixture;
        QVERIFY(QDir(fixture.path()).mkdir("output.sqlite"));
        NativeJobClient client(QStringLiteral(FAIFOCODE_JOB_EXECUTOR_PATH), fixture.path(),
                               fixture.taskId, fixture.lease);
        QJsonObject result;
        QString error;
        QVERIFY2(client.start(
                     {{"argv", QJsonArray{"/bin/sleep", "60"}}, {"cwd", fixture.path()}}, 30000,
                     [](const QJsonObject&) { return true; },
                     [&](const QJsonObject& value) {
                         if (value.value("event") == "done")
                             result = value;
                     },
                     &error),
                 qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(!result.isEmpty(), NativeJobLeaseMs + 5000);
        QCOMPARE(result.value("state"), "failed");
        QCOMPARE(result.value("error"), "handshake_failed");
        QVERIFY(!result.value("root_started").toBool());
        QCOMPARE(fixture.receipt().value("state"), "failed");
        client.acknowledge();
    }

    // No receipt and no control socket: the supervisor never reached the point where a
    // workload could start.
    void supervisorWithoutReceiptIsReportedNeverStarted() {
        Executor fixture;
        NativeJobClient client(QStringLiteral("/usr/bin/false"), fixture.path(), fixture.taskId,
                               fixture.lease);
        QJsonObject result;
        QString error;
        QVERIFY2(client.start(
                     {{"argv", QJsonArray{"/bin/sleep", "60"}}, {"cwd", fixture.path()}}, 30000,
                     [](const QJsonObject&) { return true; },
                     [&](const QJsonObject& value) {
                         if (value.value("event") == "done")
                             result = value;
                     },
                     &error),
                 qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(!result.isEmpty(), NativeJobLeaseMs + 5000);
        QCOMPARE(result.value("state"), "failed");
        QCOMPARE(result.value("cleanup_issue"), "executor_never_started");
        QVERIFY(result.value("executor_stopped").toBool());
        client.acknowledge();
    }

    void capturedMacSignalCannotTargetAChangedProcessIncarnation() {
#ifdef Q_OS_MACOS
        QProcess process;
        process.start("/bin/sh", {"-c", "printf ready; read line; exec /bin/sleep 60"});
        const auto cleanup = qScopeGuard([&] {
            process.kill();
            process.waitForFinished(2000);
        });
        QVERIFY(process.waitForStarted());
        QVERIFY(process.waitForReadyRead());
        QCOMPARE(process.readAllStandardOutput(), "ready");
        const auto identity = inspect(process.processId());
        QVERIFY(identity);
        QString error;
        const auto captured = NativeProcessSignal::capture(*identity, &error);
        QVERIFY2(captured, qPrintable(error));
        process.write("exec\n");
        process.waitForBytesWritten();
        const auto execed = [&] {
            char path[PROC_PIDPATHINFO_MAXSIZE]{};
            return proc_pidpath(int(process.processId()), path, sizeof(path)) > 0 &&
                   QByteArray(path).endsWith("/sleep");
        };
        QTRY_VERIFY(execed());
        // exec changes the kernel PID version while preserving PID and birth.
        // This deterministically exercises lookup-to-signal incarnation change.
        QCOMPARE(inspect(process.processId())->birth, identity->birth);
        QVERIFY2(captured->send(SIGTERM, &error), qPrintable(error));
        QTest::qWait(150);
        QCOMPARE(process.state(), QProcess::Running);
        QVERIFY2(signalIdentity(*inspect(process.processId()), SIGTERM, &error), qPrintable(error));
        QVERIFY(process.waitForFinished(2000));
#endif
    }

    void handshakeDoesNotLaunchAndNormalExitIsBestEffort() {
        Executor executor;
        QVERIFY(executor.start());
        QVERIFY(!executor.receipt().value("launch_attempted").toBool());
        executor.execute({"/usr/bin/printf", "hello"});
        const auto running = executor.receive("running");
        QVERIFY2(!running.isEmpty(), executor.helper.readAllStandardError().constData());
        const auto done = executor.receive("done");
        QCOMPARE(done.value("state"), "completed");
        QCOMPARE(done.value("exit_code"), 0);
        QCOMPARE(done.value("containment_mode"), "native_best_effort");
        QCOMPARE(done.value("cleanup_status"), "best_effort_complete");
        QVERIFY(done.value("executor_stopped").toBool());
        executor.send({{"op", "ack"}});
        QVERIFY(executor.helper.waitForFinished(2000));
    }

    void missingExecutableIsAFailedSpawn() {
        Executor executor;
        QVERIFY(executor.start());
        executor.execute({executor.path() + "/no-such-program"});
        const auto done = executor.receive("done");
        QCOMPARE(done.value("state"), "failed");
        QCOMPARE(done.value("error"), "spawn_failed");
        QVERIFY(!done.value("root_started").toBool());
    }

    void reconnectAndRepeatedStartDoNotLaunchAgain() {
        Executor executor;
        QVERIFY(executor.start());
        const QJsonArray command{"/bin/sleep", "2"};
        executor.execute(command);
        const auto first = executor.receive("running").value("root_identity").toObject();
        QVERIFY(!first.isEmpty());
        executor.socket.disconnectFromServer();
        QTest::qWait(100);
        QVERIFY(executor.reconnect());
        QVERIFY(!executor.receive("ready").isEmpty());
        executor.execute(command);
        const auto again = executor.receive("running").value("root_identity").toObject();
        QCOMPARE(again, first);
        const auto done = executor.receive("done");
        if (done.value("state") != "completed")
            qWarning().noquote()
                << "Reconnect completion receipt:"
                << QJsonDocument(done).toJson(QJsonDocument::Compact) << "Persisted receipt:"
                << QJsonDocument(executor.receipt()).toJson(QJsonDocument::Compact);
        QCOMPARE(done.value("state"), "completed");
    }

    void timeoutReclaimsKnownChildrenBeforeReporting() {
        Executor executor;
        QVERIFY(executor.start());
        executor.execute({"/bin/sh", "-c", "sleep 60 & wait"}, 600);
        QVERIFY(!executor.receive("running").isEmpty());
        QTest::qWait(250);
        const auto before = executor.receipt().value("known_processes").toArray();
        QVERIFY(before.size() >= 2);
        const auto done = executor.receive("done");
        QVERIFY2(done.value("state") == "timed_out", qPrintable(QJsonDocument(done).toJson()));
        QCOMPARE(done.value("cleanup_status"), "best_effort_complete");
        QVERIFY(done.value("known_processes").toArray().isEmpty());
        for (const auto value : before) {
            const auto old = value.toObject();
            const auto current = inspect(old.value("pid").toInteger());
            QVERIFY(!current || current->birth != old.value("birth").toString() || current->zombie);
        }
    }

    void authenticatedHeartbeatCanResumeAfterFiveSeconds() {
        if (NativeJobLeaseMs <= 5500)
            QSKIP("The lease on this platform is not longer than the 5.5 second heartbeat gap");
        Executor executor;
        QVERIFY(executor.start());
        executor.execute({"/bin/sleep", "60"});
        const auto root = executor.receive("running").value("root_identity").toObject();
        QVERIFY(!root.isEmpty());

        QTest::qWait(5500);
        const auto live = inspect(root.value("pid").toInteger());
        QVERIFY(live && live->birth == root.value("birth").toString() && !live->zombie);
        executor.send({{"op", "ping"}});
        QVERIFY(!executor.receive("pong").isEmpty());

        executor.send({{"op", "stop"}, {"reason", "cancelled"}});
        QVERIFY(!executor.receive("done").isEmpty());
        QCOMPARE(executor.receipt().value("state"), "cancelled");
        QVERIFY(executor.receipt().value("max_ping_gap_ms").toInteger() >= 5500);
    }

    void closedChannelDoesNotStopTheJobAndADaemonReconnectingLateKeepsIt() {
        if (NativeJobLeaseMs <= 3500)
            QSKIP("The lease on this platform is too short for a late reconnect");
        Executor executor;
        QVERIFY(executor.start());
        executor.execute({"/bin/sleep", "60"});
        const auto root = executor.receive("running").value("root_identity").toObject();
        QVERIFY(!root.isEmpty());
        executor.socket.abort(); // Abrupt EOF: the daemon restarts.
        // Well past the old one-second window, still inside the lease.
        QTest::qWait(2500);
        const auto live = inspect(root.value("pid").toInteger());
        QVERIFY(live && live->birth == root.value("birth").toString() && !live->zombie);
        QVERIFY(executor.reconnect());
        QVERIFY(!executor.receive("ready").isEmpty());
        executor.send({{"op", "ping"}});
        QVERIFY(!executor.receive("pong").isEmpty());
        executor.send({{"op", "stop"}, {"reason", "cancelled"}});
        QVERIFY(!executor.receive("done").isEmpty());
        QCOMPARE(executor.receipt().value("state"), "cancelled");
        QVERIFY(executor.receipt().value("stop_cause").toString().isEmpty());
    }

    void closedChannelWithoutAReturnEndsAtTheLeaseAndVerifiesTheGroup() {
        Executor executor;
        QVERIFY(executor.start());
        executor.execute({"/bin/sleep", "60"});
        const auto root = executor.receive("running").value("root_identity").toObject();
        QVERIFY(!root.isEmpty());
        QElapsedTimer elapsed;
        elapsed.start();
        executor.socket.abort();
        QTRY_COMPARE_WITH_TIMEOUT(executor.receipt().value("state").toString(), "interrupted",
                                  NativeJobLeaseMs + 4000);
        QVERIFY2(elapsed.elapsed() >= NativeJobLeaseMs - 1000,
                 qPrintable(QString::number(elapsed.elapsed())));
        const auto receipt = executor.receipt();
        QCOMPARE(receipt.value("cleanup_status"), "verified");
        QCOMPARE(receipt.value("cleanup_verification"), "process_group_empty");
        QCOMPARE(receipt.value("stop_cause"), "lease_expired_after_channel_closed");
        QVERIFY(receipt.value("reason").toString().isEmpty());
        const auto current = inspect(root.value("pid").toInteger());
        QVERIFY(!current || current->birth != root.value("birth").toString() || current->zombie);
    }

    void supervisorRecordsWhichProcessSentTheStopSignal_data() {
        QTest::addColumn<int>("number");
        QTest::addColumn<QString>("name");
        QTest::newRow("SIGTERM") << int(SIGTERM) << QString("SIGTERM");
        QTest::newRow("SIGINT") << int(SIGINT) << QString("SIGINT");
    }

    void supervisorRecordsWhichProcessSentTheStopSignal() {
        QFETCH(int, number);
        QFETCH(QString, name);
        Executor executor;
        QVERIFY(executor.start());
        executor.execute({"/bin/sleep", "60"});
        QVERIFY(!executor.receive("running").value("root_identity").toObject().isEmpty());
        // This test process is a different process from the supervisor: it is the sender.
        QCOMPARE(kill(pid_t(executor.helper.processId()), number), 0);
        QTRY_VERIFY_WITH_TIMEOUT(!executor.receipt().value("state").toString().isEmpty(),
                                 NativeJobLeaseMs + 5000);
        const auto receipt = executor.receipt();
        QCOMPARE(receipt.value("stop_cause"), "supervisor_termination_requested");
        QCOMPARE(receipt.value("stop_signal"), name);
        QCOMPARE(receipt.value("stop_sender_pid").toInteger(), qint64(getpid()));
        QCOMPARE(receipt.value("stop_sender_uid").toInteger(), qint64(geteuid()));
        QCOMPARE(receipt.value("stop_sender_birth").toString(), inspect(getpid())->birth);
    }

    void vanishedAndReusedPidsAreNotLostButUnchangedForeignBirthIs() {
        const NativeProcessIdentity known{4242, 1, 4242, "100:1", false};
        // The OS reports no such process: it exited.
        QVERIFY(!originalMayBeAlive(known, {ProcessPresence::Gone, {}}, false));
        // Another user's process holds the PID with a different birth: a reused PID.
        NativeProcessIdentity reused = known;
        reused.birth = "200:2";
        QVERIFY(!originalMayBeAlive(known, {ProcessPresence::Foreign, reused}, true));
        // Same birth under another user: alive beyond our control, still blocks.
        QVERIFY(originalMayBeAlive(known, {ProcessPresence::Foreign, known}, true));
        // Same birth but already a zombie: it exited.
        NativeProcessIdentity zombie = known;
        zombie.zombie = true;
        QVERIFY(!originalMayBeAlive(known, {ProcessPresence::Foreign, zombie}, true));
        // Unreadable but still signalable: cannot be shown stopped.
        QVERIFY(originalMayBeAlive(known, {ProcessPresence::Unknown, {}}, true));
        QVERIFY(!originalMayBeAlive(known, {ProcessPresence::Unknown, {}}, false));
    }

    void probeTellsOwnedGoneAndForeignProcessesApart() {
        QCOMPARE(probe(getpid()).presence, ProcessPresence::Owned);
        QProcess child;
        child.start("/usr/bin/true");
        QVERIFY(child.waitForStarted());
        const auto gone = child.processId();
        QVERIFY(child.waitForFinished());
        QCOMPARE(probe(gone).presence, ProcessPresence::Gone);
        if (geteuid() != 0) {
            // The OS may refuse to describe another user's process (Unknown) or describe it
            // (Foreign); it is never Owned or Gone, and Unknown stays an alarm.
            const auto init = probe(1);
            QVERIFY(init.presence == ProcessPresence::Foreign ||
                    init.presence == ProcessPresence::Unknown);
            if (init.presence == ProcessPresence::Foreign)
                QVERIFY(init.identity && !init.identity->birth.isEmpty());
        }
    }

    void hungChannelFallsBackToTheLease() {
        Executor executor;
        QVERIFY(executor.start());
        executor.execute({"/bin/sleep", "60"});
        const auto running = executor.receive("running");
        QVERIFY(!running.isEmpty());
        QElapsedTimer elapsed;
        elapsed.start();
        // Stay connected but silent: no EOF, no ping. Only the lease can end this.
        QVERIFY(executor.helper.waitForFinished(NativeJobLeaseMs + 4000));
        QVERIFY2(elapsed.elapsed() >= NativeJobLeaseMs - 1000,
                 qPrintable(QString::number(elapsed.elapsed())));
        QCOMPARE(executor.socket.state(), QLocalSocket::ConnectedState);
        const auto receipt = executor.receipt();
        QCOMPARE(receipt.value("state"), "interrupted");
        QCOMPARE(receipt.value("stop_cause"), "lease_expired");
        QCOMPARE(receipt.value("cleanup_status"), "verified");
    }

    void selfDetachedDescendantIsReclaimedBeforeVerifying() {
        Executor executor;
        QVERIFY(executor.start());
        // The child leaves the job's process group with setsid; it must still be found
        // through its parent and stopped, or the empty group alone would not be enough.
        executor.execute(
            {"/bin/sh", "-c", "perl -e 'use POSIX; POSIX::setsid(); exec q(sleep), q(60)' & wait"});
        QVERIFY(!executor.receive("running").isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(executor.receipt().value("known_processes").toArray().size() >= 2,
                                 5000);
        const auto known = executor.receipt().value("known_processes").toArray();
        executor.socket.abort();
        QTRY_COMPARE_WITH_TIMEOUT(executor.receipt().value("state").toString(), "interrupted",
                                  NativeJobLeaseMs + 6000);
        const auto receipt = executor.receipt();
        QCOMPARE(receipt.value("state"), "interrupted");
        QCOMPARE(receipt.value("cleanup_status"), "verified");
        for (const auto value : known) {
            const auto old = value.toObject();
            const auto current = inspect(old.value("pid").toInteger());
            QVERIFY(!current || current->birth != old.value("birth").toString() || current->zombie);
        }
    }

    void groupInspectionSeesLiveMembersAndIgnoresSetsidEscapees() {
#ifdef Q_OS_MACOS
        QProcess leader;
        leader.setProgram("/bin/sh");
        leader.setArguments(
            {"-c", "perl -e 'use POSIX; POSIX::setsid(); exec q(sleep), q(30)' & wait"});
        leader.setChildProcessModifier([] { setsid(); });
        leader.start();
        QVERIFY(leader.waitForStarted());
        const qint64 group = leader.processId();
        QTRY_COMPARE_WITH_TIMEOUT(inspectGroup(group), GroupState::Occupied, 3000);
        QCOMPARE(inspectGroup(0), GroupState::Unknown);
        bool complete = false;
        QList<qint64> escapees;
        QTRY_VERIFY_WITH_TIMEOUT(
            [&] {
                escapees = faifocode::daemon::executor::children(group, &complete);
                return complete && !escapees.isEmpty();
            }(),
            3000);
        // Let the child leave the group, then remove the leader.
        QTest::qWait(500);
        leader.kill();
        QVERIFY(leader.waitForFinished());
        // The detached child is not a member of the group, so the group is empty. That
        // is why the supervisor also tracks descendants by parentage before verifying.
        QTRY_COMPARE_WITH_TIMEOUT(inspectGroup(group), GroupState::Empty, 3000);
        for (const auto pid : escapees)
            kill(pid_t(pid), SIGKILL);
#else
        QSKIP("Process group inspection is macOS only.");
#endif
    }

    void supervisorLossWithAReusedBirthNeverSignalsAndStaysUnverified() {
        Executor fixture;
        QVERIFY(fixture.start());
        fixture.execute({"/bin/sleep", "60"});
        const auto running = fixture.receive("running");
        const auto root = running.value("root_identity").toObject();
        QVERIFY(!root.isEmpty());
        fixture.socket.abort();
        fixture.helper.kill();
        QVERIFY(fixture.helper.waitForFinished());
        // Pretend the recorded PID now belongs to a different incarnation.
        auto receipt = fixture.receipt();
        auto forged = root;
        forged.insert("birth", root.value("birth").toString() + "-other");
        receipt.insert("root_identity", forged);
        receipt.insert("known_processes", QJsonArray{forged});
        QFile file(fixture.path() + "/executor.json");
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(QJsonDocument(receipt).toJson(QJsonDocument::Compact));
        file.close();
        NativeJobClient recovered(QStringLiteral(FAIFOCODE_JOB_EXECUTOR_PATH), fixture.path(),
                                  fixture.taskId, fixture.lease);
        QJsonObject result;
        QString error;
        QVERIFY(recovered.reconnect([&](const QJsonObject& value) { result = value; }, &error));
        // The group still holds the real, live process: unverified, as before.
        QTRY_VERIFY_WITH_TIMEOUT(result.value("state") == "needs_attention", 10000);
        QCOMPARE(result.value("cleanup_status"), "unverified");
        QCOMPARE(result.value("reason"), "cleanup_unverified");
        const auto live = inspect(root.value("pid").toInteger());
        QVERIFY(live && !live->zombie && live->birth == root.value("birth").toString());
        signalIdentity(*live, SIGKILL, &error);
        recovered.acknowledge();
    }

    void closedChannelLetsTheDaemonRecoverWithoutWaitingForSilence() {
        Executor fixture;
        const auto execution = QJsonObject{{"argv", QJsonArray{"/bin/sleep", "60"}},
                                           {"cwd", fixture.path()},
                                           {"env_delta", QJsonObject{}}};
        QJsonObject done;
        QString error;
        NativeJobClient client(QStringLiteral(FAIFOCODE_JOB_EXECUTOR_PATH), fixture.path(),
                               fixture.taskId, fixture.lease);
        QVERIFY2(client.start(
                     execution, 30000, [](const QJsonObject&) { return true; },
                     [&](const QJsonObject& value) {
                         if (value.value("event") == "done")
                             done = value;
                     },
                     &error),
                 qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(fixture.receipt().value("root_started").toBool(), 5000);
        const auto receipt = fixture.receipt();
        const auto supervisor = receipt.value("supervisor_identity").toObject();
        const auto root = receipt.value("root_identity").toObject();
        QElapsedTimer elapsed;
        elapsed.start();
        QString signalError;
        QVERIFY(signalIdentity(
            {supervisor.value("pid").toInteger(), 0, 0, supervisor.value("birth").toString()},
            SIGKILL, &signalError));
        QTRY_VERIFY_WITH_TIMEOUT(!done.isEmpty(), 10000);
        // EOF started recovery at once; the lease-length silence window was not needed,
        // and only the named settle window delays the report.
        QVERIFY2(elapsed.elapsed() < NativeJobRecoverySettleMs + 1000,
                 qPrintable(QString::number(elapsed.elapsed())));
        QCOMPARE(done.value("state"), "interrupted");
        QCOMPARE(done.value("cleanup_status"), "verified");
        const auto current = inspect(root.value("pid").toInteger());
        QVERIFY(!current || current->birth != root.value("birth").toString() || current->zombie);
        client.acknowledge();
    }

    void changedBirthNeverSignalsTheNewProcess() {
        QProcess process;
        process.start("/bin/sleep", {"60"});
        QVERIFY(process.waitForStarted());
        const auto captured = inspect(process.processId());
        QVERIFY(captured.has_value());
        auto reused = *captured;
        reused.birth += "-different";
        QString error;
        QVERIFY(!signalIdentity(reused, SIGKILL, &error));
        QCOMPARE(process.state(), QProcess::Running);
        process.kill();
        QVERIFY(process.waitForFinished());
    }

    // A member that belongs to another user cannot be signalled: the refusal is reported, not
    // forced, and nothing is sent to it (signal 0 only probes). A real foreign-uid group
    // member needs a second account, so this holds at unit level with a process the user does
    // not own (pid 1).
    void aProcessOfAnotherUserIsNeverSignalled() {
        if (geteuid() == 0)
            QSKIP("Root may signal any process");
        const auto init = inspect(1);
        if (!init)
            QSKIP("Process 1 cannot be inspected here");
        QString error;
        QVERIFY(!signalIdentity(*init, 0, &error));
        QVERIFY(!error.isEmpty());
    }
};

QTEST_GUILESS_MAIN(NativeJobExecutorTest)
#include "NativeJobExecutorTest.moc"
