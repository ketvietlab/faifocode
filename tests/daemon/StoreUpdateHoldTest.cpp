// ADR 2026-12-08: while Windows replaces the package FaifoEngine takes no new work, and it never
// lets itself be held while work runs.
#include "ipc/LocalIpcServer.h"

#include "AgentTestFixture.h"
#include "DaemonWireClient.h"
#include "terminal/TerminalHost.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace faifocode::daemon;
using agent_test::Fixture;

namespace {

const QByteArray token("local-test-token-with-at-least-32-bytes");

struct Engine final {
    explicit Engine(Fixture& fixture) : server(fixture.host.get(), sockets.filePath("s"), token) {}
    // A directory of its own with a short name: a socket path under the fixture's is too long
    // for macOS.
    QTemporaryDir sockets{QDir::tempPath() + "/su-XXXXXX"};
    LocalIpcServer server;
    daemon_wire::WireClient client;
    int sent{0};

    bool connect() {
        if (!server.listen())
            return false;
        daemon_wire::authenticate(client, server.serverName(), token);
        client.takeResponse(QStringLiteral("hello"));
        return true;
    }
};

QJsonObject ask(daemon_wire::WireClient& client, int& sent, const QString& type,
                const QJsonObject& payload = {}) {
    const QString id = QStringLiteral("ask-%1").arg(++sent);
    client.send(daemon_wire::request(type, id, payload));
    if (!QTest::qWaitFor([&] { return client.hasResponse(id); }, 5000))
        return {};
    return client.takeResponse(id).value(QStringLiteral("payload")).toObject();
}

QString code(const QJsonObject& result) {
    return result.value(QStringLiteral("error_code")).toString();
}

QJsonObject turnPayload(const Fixture& fixture, const QString& prompt) {
    return {{"worktree_path", fixture.directory.path()}, {"prompt", prompt}};
}

bool git(const QString& path, const QStringList& arguments) {
    return QProcess::execute(QStringLiteral("git"),
                             QStringList{"-C", path, "-c", "user.name=Fixture", "-c",
                                         "user.email=fixture@example.invalid", "-c",
                                         "commit.gpgsign=false"} +
                                 arguments) == 0;
}

QJsonObject deferred(SessionHost& host, const QString& type, const QJsonObject& payload) {
    const auto result = std::make_shared<QJsonObject>();
    host.handleCommandDeferred(agent_test::request(type, payload), "desktop-test",
                               [result](const QJsonObject& reply) { *result = reply; });
    if (result->isEmpty())
        QTest::qWaitFor([&] { return !result->isEmpty(); }, 30000);
    return *result;
}

} // namespace

class StoreUpdateHoldTest final : public QObject {
    Q_OBJECT

  private slots:
    void anIdleEngineStandsStillUntilReleased() {
        Fixture fixture;
        QVERIFY(fixture.open());
        Engine engine(fixture);
        QVERIFY(engine.connect());
        QSignalSpy shutdown(&engine.server, &LocalIpcServer::shutdownRequested);
        // A conversation from before the hold, which could start a background job.
        const QString session = fixture.start("claude", "before the hold");
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(session, "turn.completed"), 1, 5000);

        QVERIFY(ask(engine.client, engine.sent, "daemon.stop_for_update", {{"probe", true}})
                    .value("ok")
                    .toBool());
        QVERIFY(!fixture.host->heldForUpdate());
        QVERIFY(ask(engine.client, engine.sent, "daemon.stop_for_update").value("ok").toBool());
        QVERIFY(fixture.host->heldForUpdate());

        // Nothing starts, whoever asks, and reading goes on.
        QCOMPARE(code(ask(engine.client, engine.sent, "session.start_turn",
                          turnPayload(fixture, "codex"))),
                 QStringLiteral("daemon_restarting"));
        QJsonObject job;
        fixture.host->handleCommandDeferred(
            agent_test::request("session.task.start", {{"kind", "process"}}, session, 1),
            "desktop-test", [&job](const QJsonObject& result) { job = result; });
        QTRY_COMPARE(code(job), QStringLiteral("daemon_restarting"));
        QCOMPARE(code(fixture.host->handleCommand(agent_test::request("session.list"),
                                                  "cloud-control-v2")),
                 QStringLiteral("daemon_restarting"));
        QVERIFY(ask(engine.client, engine.sent, "session.list").value("ok").toBool());
        QVERIFY(!fixture.host->hasActiveSessions());
        QCOMPARE(shutdown.size(), 0);

        QVERIFY(ask(engine.client, engine.sent, "daemon.release_update_hold").value("ok").toBool());
        QVERIFY(!fixture.host->heldForUpdate());
        QVERIFY(!fixture.start("claude", "after release").isEmpty());
    }

    void aRunningTurnRefusesTheHold() {
        Fixture fixture;
        QVERIFY(fixture.open());
        Engine engine(fixture);
        QVERIFY(engine.connect());
        const QString session = fixture.start("codex", "hang");
        QVERIFY(!session.isEmpty());

        const QJsonObject refused = ask(engine.client, engine.sent, "daemon.stop_for_update");
        QCOMPARE(code(refused), QStringLiteral("daemon_busy"));
        QCOMPARE(refused.value("error_message").toString(),
                 QStringLiteral("1 agent turn is running."));
        QVERIFY(!fixture.host->heldForUpdate());
        QVERIFY(!fixture.host->holdForUpdate());
        QVERIFY(!engine.server.holdForUpdate());
    }

    // No window is open when the engine installs by itself; one opened meanwhile gets no say.
    void aWindowCannotTakeOrReleaseTheEnginesOwnHold() {
        Fixture fixture;
        QVERIFY(fixture.open());
        Engine engine(fixture);
        QVERIFY(engine.server.listen());
        QVERIFY(engine.server.holdForUpdate());
        daemon_wire::authenticate(engine.client, engine.server.serverName(), token);
        engine.client.takeResponse(QStringLiteral("hello"));

        for (const bool probe : {true, false}) {
            const QJsonObject refused =
                ask(engine.client, engine.sent, "daemon.stop_for_update", {{"probe", probe}});
            QCOMPARE(code(refused), QStringLiteral("update_in_progress"));
            QCOMPARE(refused.value("error_message").toString(),
                     QStringLiteral("FaifoEngine is installing the update."));
        }
        for (const QString& type : {"daemon.release_update_hold", "daemon.finish_update"})
            QCOMPARE(code(ask(engine.client, engine.sent, type)), QStringLiteral("not_held"));
        engine.client.socket_.abort();
        QTRY_COMPARE(engine.server.ownerConnectionCount(), 0);
        QVERIFY(fixture.host->heldForUpdate());

        // The other way round: what a window holds, the engine cannot take.
        engine.server.releaseUpdateHold();
        daemon_wire::WireClient window;
        daemon_wire::authenticate(window, engine.server.serverName(), token);
        window.takeResponse(QStringLiteral("hello"));
        QVERIFY(ask(window, engine.sent, "daemon.stop_for_update").value("ok").toBool());
        QVERIFY(!engine.server.holdForUpdate());
        QVERIFY(ask(window, engine.sent, "daemon.stop_for_update").value("ok").toBool());
    }

    void aJobWhoseCatalogAnswersAfterTheHoldIsRefused() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString session = fixture.start("claude", "owner");
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(session, "turn.completed"), 1, 5000);
        QJsonObject job;
        fixture.host->handleCommandDeferred(
            agent_test::request(
                "session.task.start",
                {{"client_request_id", "late-catalog"},
                 {"kind", "agent"},
                 {"title", "Review"},
                 {"timeout_ms", 60000},
                 {"execution_spec", QJsonObject{{"prompt", "look"}, {"provider", "codex"}}}},
                session, 1),
            "desktop-test", [&job](const QJsonObject& result) { job = result; });
        // The provider's models are still being read: nothing is admitted yet.
        QVERIFY(job.isEmpty());
        QVERIFY(fixture.host->holdForUpdate());
        QTRY_VERIFY_WITH_TIMEOUT(!job.isEmpty(), 5000);
        QCOMPARE(code(job), QStringLiteral("daemon_restarting"));
        QVERIFY(fixture.host->updateBlockers().isEmpty());
    }

    void losingTheHoldingConnectionReleases() {
        Fixture fixture;
        QVERIFY(fixture.open());
        Engine engine(fixture);
        QVERIFY(engine.connect());
        QVERIFY(ask(engine.client, engine.sent, "daemon.stop_for_update").value("ok").toBool());
        engine.client.socket_.abort();
        QTRY_VERIFY(!fixture.host->heldForUpdate());
    }

    void onlyTheHolderReleasesOrFinishes() {
        Fixture fixture;
        QVERIFY(fixture.open());
        Engine engine(fixture);
        QVERIFY(engine.connect());
        QSignalSpy shutdown(&engine.server, &LocalIpcServer::shutdownRequested);
        daemon_wire::WireClient other;
        daemon_wire::authenticate(other, engine.server.serverName(), token);
        other.takeResponse(QStringLiteral("hello"));
        int sent = 100;
        QCOMPARE(engine.server.ownerConnectionCount(), 2);

        QVERIFY(ask(engine.client, engine.sent, "daemon.stop_for_update").value("ok").toBool());
        QCOMPARE(code(ask(other, sent, "daemon.stop_for_update")),
                 QStringLiteral("update_in_progress"));
        QCOMPARE(code(ask(other, sent, "daemon.release_update_hold")), QStringLiteral("not_held"));
        QCOMPARE(code(ask(other, sent, "daemon.finish_update")), QStringLiteral("not_held"));
        QVERIFY(fixture.host->heldForUpdate());
        QCOMPARE(shutdown.size(), 0);

        QVERIFY(ask(engine.client, engine.sent, "daemon.finish_update").value("ok").toBool());
        QCOMPARE(shutdown.size(), 1);
    }

    void aHeldEngineOpensNoTerminalForAnotherWindow() {
        Fixture fixture;
        QVERIFY(fixture.open());
        faifocode::daemon::terminal::TerminalHost terminals(
            [&fixture] { return QStringList{fixture.directory.path()}; });
        Engine engine(fixture);
        engine.server.setTerminals(&terminals);
        QVERIFY(engine.connect());
        daemon_wire::WireClient other;
        daemon_wire::authenticate(other, engine.server.serverName(), token);
        other.takeResponse(QStringLiteral("hello"));
        int sent = 100;

        QVERIFY(ask(engine.client, engine.sent, "daemon.stop_for_update").value("ok").toBool());
        QCOMPARE(code(ask(other, sent, "pty.open", {{"cwd", fixture.directory.path()}})),
                 QStringLiteral("daemon_restarting"));
        // Reading the terminals goes on, as reading does everywhere.
        QVERIFY(ask(other, sent, "pty.list").value("ok").toBool());

        QVERIFY(ask(engine.client, engine.sent, "daemon.release_update_hold").value("ok").toBool());
        // Released, the request reaches the terminals again (an empty one opens no shell).
        QVERIFY(code(ask(other, sent, "pty.open")) != QStringLiteral("daemon_restarting"));
    }

    // A phone's command that arrives at the moment of the hold is refused, not lost: the
    // engine stops asking the hosted service while held, so it is sent again later.
    void aHeldEngineForksNothingAndAForkInProgressRefusesTheHold() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString source = fixture.start("codex", "source");
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(source, "turn.completed"), 1, 5000);
        const QJsonObject request =
            agent_test::request("session.fork", {{"fork_session_id", "target"}}, source, 1);
        const auto fork = [&fixture, &request](QJsonObject& answer) {
            fixture.host->forkSession(request,
                                      [&answer](const QJsonObject& result) { answer = result; });
        };

        QVERIFY(fixture.host->holdForUpdate());
        QJsonObject refused;
        fork(refused);
        QCOMPARE(code(refused), QStringLiteral("daemon_restarting"));
        fixture.host->releaseUpdateHold();

        // The refusal was not kept: the same request runs now, and holds off an update.
        QJsonObject forked;
        fork(forked);
        QVERIFY(!fixture.host->holdForUpdate());
        QCOMPARE(fixture.host->updateBlockers(),
                 QStringList{QStringLiteral("A conversation is being forked.")});
        QTRY_VERIFY_WITH_TIMEOUT(!forked.isEmpty(), 5000);
        QVERIFY(code(forked) != QStringLiteral("daemon_restarting"));
        QTRY_VERIFY_WITH_TIMEOUT(fixture.host->holdForUpdate(), 5000);
    }

    void aLocalRequestRefusedByTheHoldWorksWhenSentAgain() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QJsonObject request =
            agent_test::request("session.start_turn", turnPayload(fixture, "codex"));
        QVERIFY(fixture.host->holdForUpdate());
        QCOMPARE(code(fixture.host->handleCommand(request, "desktop-test")),
                 QStringLiteral("daemon_restarting"));
        fixture.host->releaseUpdateHold();
        const QJsonObject accepted = fixture.host->handleCommand(request, "desktop-test");
        QVERIFY2(accepted.value("ok").toBool(), qPrintable(agent_test::text(accepted)));
    }

    void aRemoteCommandIsRefusedWhileHeld() {
        Fixture fixture;
        QVERIFY(fixture.open());
        QCOMPARE(fixture.host->sinceRemoteRequestMs(), qint64{-1});
        QVERIFY(fixture.host->holdForUpdate());
        const QJsonObject refused =
            fixture.host->handleCommand(daemon_wire::request("session.task.start", "remote-1",
                                                             turnPayload(fixture, "from a phone")),
                                        "cloud-control-v2");
        QVERIFY2(QJsonDocument(refused).toJson().contains("daemon_restarting"),
                 QJsonDocument(refused).toJson().constData());
        QVERIFY(fixture.host->sinceRemoteRequestMs() >= 0);
        QVERIFY(!fixture.host->hasActiveSessions());
    }

    void queuedMessagesWaitAndArriveAfterRelease() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString sender = fixture.start("claude", "sender");
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(sender, "turn.completed"), 1, 5000);
        const QString receiver = fixture.start("claude", "receiver");
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(receiver, "turn.completed"), 1, 5000);
        QVERIFY(fixture.host->holdForUpdate());

        const QJsonObject sent = fixture.agents(
            sender, "agents.send", {{"to", fixture.number(receiver)}, {"text", "while held"}});
        QVERIFY2(sent.value("ok").toBool(), qPrintable(agent_test::text(sent)));
        const QString message = sent.value("message_id").toString();
        QTest::qWait(300);
        QCOMPARE(fixture.journal->agentMessage(message)->state, QStringLiteral("queued"));
        QVERIFY(fixture.host->hasQueuedAgentMessages());
        QCOMPARE(fixture.count(receiver, "turn.completed"), 1);

        fixture.host->releaseUpdateHold();
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(receiver, "turn.completed"), 2, 5000);
        QCOMPARE(fixture.journal->agentMessage(message)->state, QStringLiteral("delivered"));
    }

    void aHeldEngineDeletesNoTeamFolders() {
        Fixture fixture;
        QVERIFY(fixture.open(true));
        const QJsonObject team{{"team_id", "1"},
                               {"task_id", "T-1"},
                               {"task_ids", QJsonArray{"T-1"}},
                               {"remove_worktrees", true}};
        QVERIFY(fixture.host->holdForUpdate());
        for (const QString& type : {"team.worktree.remove", "team.worktree.cleanup", "team.delete"})
            QCOMPARE(code(deferred(*fixture.host, type, team)),
                     QStringLiteral("daemon_restarting"));
        // Reading what the folders take goes on.
        QCOMPARE(code(deferred(*fixture.host, "team.storage.get", team)),
                 QStringLiteral("team_not_found"));
        fixture.host->releaseUpdateHold();
        QCOMPARE(code(deferred(*fixture.host, "team.worktree.cleanup", team)),
                 QStringLiteral("team_not_found"));
    }

    void aRepositoryRemovalWaitsForTheUpdateAndTheUpdateWaitsForIt() {
        Fixture fixture;
        QVERIFY(fixture.open());
        // Git names checkouts by their real paths; a temporary folder's may go through a link.
        const QDir root(QFileInfo(fixture.directory.path()).canonicalFilePath());
        const QString repository = root.filePath("repo");
        const QString worktree = root.filePath("side");
        QVERIFY(QDir().mkpath(repository));
        QVERIFY(git(repository, {"init", "-q"}));
        QVERIFY(git(repository, {"commit", "-qm", "first", "--allow-empty"}));
        // A worktree with commits on no remote branch is kept.
        const QString origin = root.filePath("origin.git");
        QVERIFY(git(repository, {"init", "-q", "--bare", origin}));
        QVERIFY(git(repository, {"remote", "add", "origin", origin}));
        QVERIFY(git(repository, {"push", "-q", "origin", "HEAD:refs/heads/main"}));
        QVERIFY(git(repository, {"worktree", "add", "-q", "-b", "side", worktree}));
        const auto plan =
            deferred(*fixture.host, "workspace.repository.preview", {{"path", repository}});
        QVERIFY2(plan.value("ok").toBool(), qPrintable(plan.value("error_message").toString()));
        QCOMPARE(plan.value("remove_worktrees").toArray().size(), 1);
        const QJsonObject apply{{"path", repository}, {"plan", plan.value("plan")}};

        QVERIFY(fixture.host->holdForUpdate());
        QCOMPARE(code(deferred(*fixture.host, "workspace.repository.remove", apply)),
                 QStringLiteral("daemon_restarting"));
        QVERIFY(QFileInfo::exists(worktree));
        fixture.host->releaseUpdateHold();

        // Announced with the worktrees still to be deleted.
        bool heldMeanwhile = true;
        QStringList blockers;
        connect(fixture.host.get(), &SessionHost::noticeReady, this,
                [&](const QString& type, const QJsonObject&) {
                    if (type != QStringLiteral("workspace.repository.changed"))
                        return;
                    blockers = fixture.host->updateBlockers();
                    heldMeanwhile = fixture.host->holdForUpdate();
                });
        const auto removed = deferred(*fixture.host, "workspace.repository.remove", apply);
        QVERIFY2(removed.value("ok").toBool(),
                 qPrintable(removed.value("error_message").toString()));
        QVERIFY(!heldMeanwhile);
        QCOMPARE(blockers, QStringList{"Worktrees are being removed."});
        QVERIFY(!QFileInfo::exists(worktree));
        QVERIFY(fixture.host->holdForUpdate());
    }
};

QTEST_GUILESS_MAIN(StoreUpdateHoldTest)
#include "StoreUpdateHoldTest.moc"
