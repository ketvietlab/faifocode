// ADR 0140: what the daemon does with the processes and conversations in a team worktree when it
// removes the worktree. Real Git checkouts and scripted providers; no provider is ever called.
#include "AgentTestFixture.h"
#include "LocalJobSupport.h"
#include "TaskCommands.h"
#include "TestPaths.h"
#include "storage/BackgroundTaskLedger.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QScopeGuard>
#include <QtTest>

#include <memory>
#include <optional>

namespace faifocode::daemon {
namespace {
using agent_test::Fixture;
using agent_test::logText;

bool git(const QString& directory, const QStringList& arguments) {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start("git", QStringList{"-c", "user.email=t@example.com", "-c", "user.name=T", "-c",
                                     "init.defaultBranch=main"} +
                             arguments);
    if (process.waitForFinished(15000) && process.exitCode() == 0)
        return true;
    qWarning("%s", process.readAllStandardError().constData());
    return false;
}

// A main checkout with a clean, pushed linked worktree.
struct Checkouts final {
    QTemporaryDir root;
    QString main;
    QString worktree;

    bool create() {
        const QString base = QFileInfo(root.path()).canonicalFilePath();
        main = base + "/main";
        worktree = base + "/main-task";
        return git(base, {"init", "--bare", base + "/remote.git"}) &&
               git(base, {"clone", "-q", base + "/remote.git", main}) &&
               git(main, {"commit", "-q", "--allow-empty", "-m", "a"}) &&
               git(main, {"push", "-q", "origin", "HEAD:main"}) &&
               git(main, {"worktree", "add", "-q", "-b", "task", worktree});
    }
};
} // namespace

class WorktreeRemovalHostTest final : public QObject {
    Q_OBJECT

    static void remove(Fixture& fixture, const Checkouts& checkouts,
                       std::optional<QString>& outcome) {
        outcome.reset();
        fixture.host->removeTeamWorktree(checkouts.main, checkouts.worktree, {},
                                         [&outcome](const QString& error) { outcome = error; });
    }
    static QString codexTurn(Fixture& fixture, const Checkouts& checkouts, const QString& prompt,
                             const QString& session = {}) {
        const int before = session.isEmpty() ? 0 : fixture.count(session, "turn.completed");
        const QString id = fixture.start("codex", prompt, session, checkouts.worktree);
        if (id.isEmpty() ||
            !QTest::qWaitFor([&] { return fixture.count(id, "turn.completed") > before; }, 10000) ||
            !QTest::qWaitFor([&] { return fixture.host->agentConversation(id)->idle; }, 5000))
            return {};
        return id;
    }

  private slots:
    // A helper of an idle conversation stands in the folder. The daemon ends the process it
    // started, removes the worktree, and the next turn continues the same thread.
    void anIdleCodexConversationIsClosedAndContinuesItsThread() {
        FAIFOCODE_SKIP_ON_WINDOWS("Windows has no working directory check.");
        Checkouts checkouts;
        QVERIFY(checkouts.create());
        Fixture fixture;
        QVERIFY(fixture.open(true));
        const QString id = codexTurn(fixture, checkouts, "leave-helper");
        QVERIFY(!id.isEmpty());
        const auto worker = fixture.codex->sessionsStandingIn(
            [&](const QString& folder) { return folder == checkouts.worktree; });
        QCOMPARE(worker, QStringList{id});
        const QString thread = fixture.journal->sessions().first().threadId;
        QVERIFY(!thread.isEmpty());

        std::optional<QString> outcome;
        remove(fixture, checkouts, outcome);
        QTRY_VERIFY_WITH_TIMEOUT(outcome.has_value(), 20000);
        QCOMPARE(*outcome, QString());
        QVERIFY(!QFileInfo::exists(checkouts.worktree));
        QVERIFY(logText(fixture.codexLog).contains("background-list:0"));
        QVERIFY(fixture.codex->sessionsStandingIn([](const QString&) { return true; }).isEmpty());

        QCOMPARE(codexTurn(fixture, checkouts, "after", id), id);
        QCOMPARE(fixture.journal->sessions().first().threadId, thread);
        QCOMPARE(fixture.count(id, "turn.completed"), 2);
        QCOMPARE(fixture.count(id, "turn.failed"), 0);
    }

    void aProcessTheDaemonDidNotStartIsNamedAndLeftRunning() {
        FAIFOCODE_SKIP_ON_WINDOWS("Windows has no working directory check.");
        Checkouts checkouts;
        QVERIFY(checkouts.create());
        Fixture fixture;
        QVERIFY(fixture.open(true));
        QProcess outside;
        outside.setWorkingDirectory(checkouts.worktree);
        outside.start("sleep", {"9876543"});
        QVERIFY(outside.waitForStarted());
        const auto end = qScopeGuard([&] {
            outside.kill();
            outside.waitForFinished();
        });
        std::optional<QString> outcome;
        remove(fixture, checkouts, outcome);
        QTRY_VERIFY_WITH_TIMEOUT(outcome.has_value(), 20000);
        QVERIFY2(outcome->contains(QStringLiteral("sleep (PID %1)").arg(outside.processId())),
                 qPrintable(*outcome));
        QVERIFY2(!outcome->contains("9876543"), qPrintable(*outcome)); // No arguments.
        QCOMPARE(outside.state(), QProcess::Running);
        QVERIFY(QFileInfo(checkouts.worktree).isDir());
    }

    void aRunningConversationKeepsItsProcessAndTheWorktree() {
        Checkouts checkouts;
        QVERIFY(checkouts.create());
        Fixture fixture;
        QVERIFY(fixture.open(true));
        const QString id = fixture.start("codex", "hang", {}, checkouts.worktree);
        QVERIFY(!id.isEmpty());
        std::optional<QString> outcome;
        // The turn is being prepared here, and runs below.
        remove(fixture, checkouts, outcome);
        QVERIFY(outcome.has_value());
        QVERIFY2(outcome->contains("is running a turn"), qPrintable(*outcome));
        QTRY_VERIFY_WITH_TIMEOUT(logText(fixture.codexLog).contains("turn:"), 10000);
        remove(fixture, checkouts, outcome);
        QVERIFY(outcome.has_value());
        QVERIFY2(outcome->contains("is running a turn"), qPrintable(*outcome));
        QVERIFY(QFileInfo(checkouts.worktree).isDir());
        QCOMPARE(fixture.codex->sessionsStandingIn([](const QString&) { return true; }),
                 QStringList{id});
    }

    // A command the agent left in the background is its work: the turn is over, the process is not.
    void aCodexBackgroundCommandKeepsTheWorktree() {
        FAIFOCODE_SKIP_ON_WINDOWS("Windows has no working directory check.");
        Checkouts checkouts;
        QVERIFY(checkouts.create());
        Fixture fixture;
        QVERIFY(fixture.open(true));
        const QString id = codexTurn(fixture, checkouts, "leave-background-command");
        QVERIFY(!id.isEmpty());
        std::optional<QString> outcome;
        remove(fixture, checkouts, outcome);
        QTRY_VERIFY_WITH_TIMEOUT(outcome.has_value(), 20000);
        QVERIFY2(outcome->contains("still runs 1 background command"), qPrintable(*outcome));
        QVERIFY2(outcome->contains("cat (PID "), qPrintable(*outcome));
        QVERIFY(QFileInfo(checkouts.worktree).isDir());
        QCOMPARE(fixture.codex->sessionsStandingIn([](const QString&) { return true; }),
                 QStringList{id});
    }

    // An older Codex cannot say what runs in the background: nothing is ended on a guess.
    void aCodexThatCannotListItsCommandsKeepsTheWorktree() {
        Checkouts checkouts;
        QVERIFY(checkouts.create());
        Fixture fixture;
        qputenv("FAIFOCODE_FAKE_CODEX_UNSUPPORTED", "thread/backgroundTerminals/list");
        const auto restore = qScopeGuard([] { qunsetenv("FAIFOCODE_FAKE_CODEX_UNSUPPORTED"); });
        QVERIFY(fixture.open(true));
        const QString id = codexTurn(fixture, checkouts, "first");
        QVERIFY(!id.isEmpty());
        std::optional<QString> outcome;
        remove(fixture, checkouts, outcome);
        QTRY_VERIFY_WITH_TIMEOUT(outcome.has_value(), 20000);
        QVERIFY2(outcome->contains("may still run background commands"), qPrintable(*outcome));
        QVERIFY(QFileInfo(checkouts.worktree).isDir());
    }

    void aManagedJobInTheWorktreeKeepsIt() {
        Checkouts checkouts;
        QVERIFY(checkouts.create());
        QVERIFY(QDir().mkpath(checkouts.worktree + "/build"));
        Fixture fixture;
        QVERIFY(fixture.open(true));
        // The owner works elsewhere; only its job runs in the worktree.
        StoredSession owner;
        owner.id = "job-owner";
        owner.worktreePath = checkouts.main;
        owner.adapter = "claude";
        owner.state = "ready";
        QVERIFY(fixture.journal->upsertSession(owner));
        auto ledger = fixture.journal->backgroundTasks();
        const auto job =
            ledger.create({.owner = {owner.id, 1, {}},
                           .clientRequestId = "fixture-job",
                           .kind = "process",
                           .title = "Fixture job",
                           .specFingerprint = "fixture-job",
                           .timeoutMs = 10000,
                           .executionMetadata = {{"cwd", checkouts.worktree + "/build"}}});
        QVERIFY2(job.value("ok").toBool(), qPrintable(job.value("error_message").toString()));
        std::optional<QString> outcome;
        remove(fixture, checkouts, outcome);
        QVERIFY(outcome.has_value());
        QVERIFY2(outcome->contains("Fixture job"), qPrintable(*outcome));
        QVERIFY(QFileInfo(checkouts.worktree).isDir());
    }

    // A message that comes while the worktree is being removed waits for the outcome.
    void aMessageDuringTheRemovalIsDeliveredAfterIt() {
        Checkouts checkouts;
        QVERIFY(checkouts.create());
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString sender = fixture.start("claude", "sender");
        const QString receiver = fixture.start("claude", "receiver", {}, checkouts.worktree);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(sender, "turn.completed"), 1, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(receiver, "turn.completed"), 1, 5000);

        fixture.host->workspaceWorktreesBeingRemoved_.insert(checkouts.worktree);
        const QJsonObject sent = fixture.agents(
            sender, "agents.send", {{"to", fixture.number(receiver)}, {"text", "while removing"}});
        QVERIFY2(sent.value("ok").toBool(), qPrintable(agent_test::text(sent)));
        const QString message = sent.value("message_id").toString();
        QVERIFY(!message.isEmpty());
        QTest::qWait(300);
        QCOMPARE(fixture.journal->agentMessage(message)->state, "queued");
        QCOMPARE(fixture.count(receiver, "turn.completed"), 1);

        fixture.host->workspaceWorktreesBeingRemoved_.clear();
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(receiver, "turn.completed"), 2, 10000);
        QCOMPARE(fixture.journal->agentMessage(message)->state, "delivered");
    }

    // So does the turn that brings a finished job's result.
    void aJobResultDuringTheRemovalIsDeliveredAfterIt() {
        REQUIRE_LOCAL_JOBS();
        Checkouts checkouts;
        QVERIFY(checkouts.create());
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString owner =
            fixture.start("claude", "owner", {}, checkouts.worktree, "danger-full-access");
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(owner, "turn.completed"), 1, 5000);
        QJsonObject started;
        fixture.host->handleCommandDeferred(
            agent_test::request(
                "session.task.start",
                {{"client_request_id", "job"},
                 {"kind", "process"},
                 {"title", "Fixture job"},
                 {"timeout_ms", 20000},
                 {"execution_spec", QJsonObject{{"argv", task_commands::sleepFor(2)},
                                                {"cwd", checkouts.worktree},
                                                {"env_delta", QJsonObject{}}}}},
                owner, 1),
            "desktop-test", [&started](const QJsonObject& reply) { started = reply; });
        QTRY_VERIFY_WITH_TIMEOUT(!started.isEmpty(), 10000);
        QVERIFY2(started.value("ok").toBool(), qPrintable(agent_test::text(started)));
        const QString job = started.value("task").toObject().value("task_id").toString();

        fixture.host->workspaceWorktreesBeingRemoved_.insert(checkouts.worktree);
        const auto stored = [&] { return fixture.journal->backgroundTasks().runtimeTask(job); };
        QTRY_COMPARE_WITH_TIMEOUT(stored().value("state").toString(), "completed", 15000);
        QTest::qWait(1500);
        QCOMPARE(fixture.count(owner, "turn.completed"), 1);
        for (const auto& event : fixture.events(owner))
            QVERIFY(event.toObject().value("payload").toObject().value("kind") !=
                    "background_wake_failed");

        fixture.host->workspaceWorktreesBeingRemoved_.clear();
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(owner, "turn.completed"), 2, 20000);
    }

    // Between two folders a team's cleanup asks Git, off the event loop, and reserves
    // nothing. A Store update must wait for the whole run all the same.
    void anUpdateWaitsForATeamsWholeCleanup() {
        Fixture fixture;
        QVERIFY(fixture.open(true));
        auto* teams = fixture.host->teams_;
        QVERIFY(teams);
        QVERIFY(fixture.host->updateBlockers().isEmpty());
        const QStringList removing{"Worktrees are being removed."};

        teams->worktreeRemovals_.insert("folder");
        QCOMPARE(fixture.host->updateBlockers(), removing);
        teams->worktreeRemovals_.clear();

        teams->cleanups_[1].waiting.append("T-1");
        QCOMPARE(fixture.host->updateBlockers(), removing);
        QVERIFY(!fixture.host->holdForUpdate());
        teams->cleanups_[1].waiting.clear();
        teams->cleanups_[1].removing = "T-1";
        QCOMPARE(fixture.host->updateBlockers(), removing);
        // The entry stays for the summary of a finished run, which holds nothing back.
        teams->cleanups_[1].removing.clear();
        QVERIFY(fixture.host->updateBlockers().isEmpty());

        teams->placeCleanups_.append({.teamId = 1, .taskId = "T-1", .actor = {}, .outcome = {}});
        QCOMPARE(fixture.host->updateBlockers(), removing);
        teams->placeCleanups_.clear();
        QVERIFY(fixture.host->holdForUpdate());
    }
};
} // namespace faifocode::daemon

QTEST_GUILESS_MAIN(faifocode::daemon::WorktreeRemovalHostTest)
#include "WorktreeRemovalHostTest.moc"
