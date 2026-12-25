#include "FakeCodex.h"
#include "LocalJobSupport.h"
#include "ManagedTaskRemoteJoined.h"
#include "TestPaths.h"
#include "WorktreeSetupFixture.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"

#include <QJsonArray>
#include <QtTest>

using namespace faifocode::daemon;
using namespace worktree_setup_test;

// On-demand worktree setup through the session host: a real repository and worktree, real
// executor processes on this machine, and a Relay and a Runner the test plays.
namespace {
struct Local {
    explicit Local(const QByteArray& config = configuration, const QString& policy = "ask")
        : f(config) {
        if (!writeFakeCodex(codex(), f.root + "/provider.log"))
            qFatal("fake codex");
        journal = std::make_unique<LocalJournal>(f.root + "/journal.sqlite");
        seed("owner", f.worktree, policy);
        start();
    }
    ~Local() { stop(); }
    [[nodiscard]] QString codex() const { return f.root + '/' + fixtureName("fake-codex"); }
    void seed(const QString& id, const QString& path, const QString& policy = "ask",
              const qint64 context = 1) {
        StoredSession session;
        session.id = id;
        session.worktreePath = path;
        session.adapter = "codex";
        session.state = "ready";
        session.executionPolicy = policy;
        session.contextRevision = context;
        if (!journal->upsertSession(session))
            qFatal("seed");
    }
    void start() {
        adapter = std::make_unique<CodexAdapter>(codex());
        host = std::make_unique<SessionHost>(journal.get(), adapter.get());
    }
    void stop() {
        adapter->stop();
        host.reset();
    }
    QJsonObject run(const QString& type, const QJsonObject& payload = {},
                    const QString& session = "owner", const QString& client = "local-test") {
        auto result = std::make_shared<QJsonObject>();
        host->handleCommandDeferred({{"message_id", QUuid::createUuid().toString()},
                                     {"message_type", type},
                                     {"session_id", session},
                                     {"session_generation", 1},
                                     {"payload", payload}},
                                    client,
                                    [result](const QJsonObject& reply) { *result = reply; });
        return managed_remote_test::wait(result);
    }
    QJsonObject preview(QJsonObject payload = {}, const QString& session = "owner") {
        return run("session.setup.preview", payload, session);
    }
    // Approves what the preview shows and starts it.
    QJsonObject approve(QJsonObject payload = {}, const QString& session = "owner") {
        payload.insert("digest", preview(payload, session).value("digest"));
        payload.insert("approve", true);
        return begin(payload, session);
    }
    QJsonObject begin(QJsonObject payload, const QString& session = "owner") {
        if (!payload.contains("client_request_id"))
            payload.insert("client_request_id", QUuid::createUuid().toString());
        return run("session.setup.start", payload, session);
    }
    QJsonObject job(const QString& session = "owner") {
        return run("session.setup.status", {}, session).value("job").toObject();
    }
    QString state(const QString& session = "owner") {
        return job(session).value("state").toString();
    }

    Fixture f;
    std::unique_ptr<LocalJournal> journal;
    std::unique_ptr<CodexAdapter> adapter;
    std::unique_ptr<SessionHost> host;
};

QString progressOf(const QJsonObject& job, const QString& key) {
    return job.value("progress").toObject().value(key).toVariant().toString();
}
} // namespace

class WorktreeSetupHostTest final : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
        qputenv("GIT_CONFIG_GLOBAL", "/dev/null");
        qputenv("GIT_CONFIG_NOSYSTEM", "1");
    }

    void aConfiguredWorktreeRunsNothingByItself() {
        Local l;
        const auto preview = l.preview();
        QVERIFY(preview.value("ok").toBool());
        // The approval is for the whole file, so all of it is shown; only setup would run now.
        const auto steps = preview.value("steps").toArray();
        QCOMPARE(steps.size(), 4);
        for (int i = 0; i < 4; ++i)
            QCOMPARE(steps.at(i).toObject().value("runs").toBool(), i < 2);
        QCOMPARE(steps.first().toObject().value("command").toString(),
                 QStringLiteral("sh scripts/prepare.sh"));
        QCOMPARE(preview.value("worktree_path").toString(), l.f.worktree);
        QVERIFY(!preview.contains("job"));
        QTest::qWait(300);
        QVERIFY(l.f.runs().isEmpty());
        QVERIFY(l.job().isEmpty());
    }

    void aWorktreeWithoutAConfigurationStillAnswers() {
        Local l{QByteArray()};
        const auto preview = l.preview();
        QVERIFY(preview.value("ok").toBool());
        QCOMPARE(preview.value("problem").toObject().value("code").toString(),
                 QStringLiteral("config_missing"));
        QCOMPARE(l.begin({{"digest", "x"}}).value("error_code").toString(),
                 QStringLiteral("config_missing"));
    }

    // Nothing is approved that cannot run; a Runner still can (aRunnerTakesTheWholeSetupAsOneJob).
    void windowsRefusesALocalSetupBeforeItsApproval() {
#ifndef Q_OS_WIN
        QSKIP("this machine has /bin/sh");
#endif
        Local l;
        const auto preview = l.preview();
        QCOMPARE(preview.value("problem").toObject().value("code").toString(),
                 QStringLiteral("unsupported_platform"));
        QCOMPARE(preview.value("steps").toArray().size(), 4);
        QCOMPARE(l.approve().value("error_code").toString(),
                 QStringLiteral("unsupported_platform"));
        QCOMPARE(l.preview().value("approved"), QJsonValue(false));
        QVERIFY(l.job().isEmpty());
        QVERIFY(l.f.runs().isEmpty());
        QVERIFY(
            l.preview({{"runs_on", QJsonArray{"os:linux"}}}).value("problem").toObject().isEmpty());
    }

    void anApprovedSetupRunsOnceAndIsFoundAgain() {
        FAIFOCODE_SKIP_ON_WINDOWS("a worktree is not set up on Windows");
        REQUIRE_LOCAL_JOBS();
        Local l;
        const auto started = l.approve({{"build", true}, {"client_request_id", "one"}});
        QVERIFY2(started.value("ok").toBool(),
                 qPrintable(started.value("error_message").toString()));
        QTRY_COMPARE_WITH_TIMEOUT(l.state(), QStringLiteral("completed"), 60000);
        QCOMPARE(l.f.runs(), (QStringList{"prepare", "install", "build"}));
        const auto job = l.job();
        QCOMPARE(progressOf(job, "outcome"), QStringLiteral("done"));
        QCOMPARE(job.value("owner_session_id").toString(), QStringLiteral("owner"));
        // No approval was left open: the digest was it.
        QVERIFY(l.run("session.pending_approvals").value("pending_approvals").toArray().isEmpty());
        // Another conversation in the same worktree sees it, one elsewhere does not.
        l.seed("mate", l.f.worktree);
        l.seed("elsewhere", l.f.repository);
        l.stop();
        l.start();
        QCOMPARE(l.job("mate").value("task_id"), job.value("task_id"));
        QVERIFY(l.job("elsewhere").isEmpty());
        QCOMPARE(progressOf(l.job(), "outcome"), QStringLiteral("done"));
        QCOMPARE(l.preview().value("finished").toObject().value("completed").toInt(), 2);
    }

    // The first start needs the user's word for exactly what was shown; later ones find it stored,
    // in every worktree of the repository and after a restart, until it is withdrawn.
    void anApprovalIsGivenOnceAndCanBeWithdrawn() {
        FAIFOCODE_SKIP_ON_WINDOWS("a worktree is not set up on Windows");
        REQUIRE_LOCAL_JOBS();
        Local l;
        const auto seen = l.preview();
        QCOMPARE(seen.value("approved"), QJsonValue(false));
        const auto digest = seen.value("digest").toString();
        const auto codeOf = [&](const QJsonObject& payload, const QString& session = "owner") {
            return l.begin(payload, session).value("error_code").toString();
        };
        QCOMPARE(codeOf({}), QStringLiteral("invalid_request"));
        QCOMPARE(codeOf({{"digest", digest}}), QStringLiteral("approval_required"));
        QCOMPARE(codeOf({{"digest", "other"}, {"approve", true}}),
                 QStringLiteral("approval_changed"));
        QCOMPARE(l.preview().value("approved"), QJsonValue(false));
        QVERIFY(l.f.runs().isEmpty());
        QVERIFY(l.begin({{"digest", digest}, {"approve", true}}).value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(l.state(), QStringLiteral("completed"), 60000);

        // Another worktree with other files, and a build after the setup.
        const auto other = l.f.root + "/other";
        QVERIFY(git(l.f.repository, {"worktree", "add", "-q", "-b", "other", other, "main"}));
        QVERIFY(write(other + "/scripts/prepare.sh", "echo mine >> runs.txt\n"));
        l.stop();
        l.seed("other", other);
        l.start();
        const auto there = l.preview({}, "other");
        QCOMPARE(there.value("approved"), QJsonValue(true));
        QCOMPARE(there.value("digest").toString(), digest);
        QVERIFY(l.begin({{"digest", digest}, {"build", true}}, "other").value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(l.state("other"), QStringLiteral("completed"), 60000);
        QCOMPARE(read(other + "/runs.txt"), QByteArray("mine\ninstall\nbuild\n"));

        // A Runner is another place, and another content is another approval.
        const auto runner = l.preview({{"runs_on", QJsonArray{"os:linux"}}});
        QCOMPARE(runner.value("approved"), QJsonValue(false));
        QVERIFY(runner.value("digest").toString() != digest);
        QVERIFY(l.f.configure(QByteArray(configuration).replace("echo test", "echo tested")));
        const auto changed = l.begin({{"digest", digest}, {"approve", true}});
        QCOMPARE(changed.value("error_code").toString(), QStringLiteral("approval_changed"));
        const auto now = changed.value("preview").toObject();
        QCOMPARE(now.value("approved"), QJsonValue(false));
        QCOMPARE(now.value("approved_other"), QJsonValue(true));
        QCOMPARE(runner.value("approved_other"), QJsonValue(false));
        QVERIFY(now.value("digest").toString() != digest);

        // Withdrawing takes back every content of the repository in this place.
        QCOMPARE(l.run("session.setup.revoke").value("approved"), QJsonValue(false));
        QVERIFY(l.f.configure(configuration));
        QCOMPARE(l.preview().value("digest").toString(), digest);
        QCOMPARE(l.preview().value("approved"), QJsonValue(false));
        QCOMPARE(codeOf({{"digest", digest}}, "other"), QStringLiteral("approval_required"));
    }

    // An approved version stays approved while the branch holds another one, or none that can be
    // used. It can be withdrawn then too, for the place asked for and no other.
    void anEarlierApprovalCanBeWithdrawnWhateverTheFileIsNow_data() {
        QTest::addColumn<QByteArray>("now");
        QTest::addColumn<QString>("problem");
        QTest::newRow("changed") << QByteArray(configuration).replace("echo test", "echo tested")
                                 << QString();
        QTest::newRow("missing") << QByteArray() << "config_missing";
        QTest::newRow("invalid") << QByteArray("version: 9\n") << "config_invalid";
        QTest::newRow("only a build")
            << QByteArray("version: 1\nbuild:\n  steps:\n    - run: true\n") << "no_setup";
        QTest::newRow("a folder that is not there")
            << QByteArray("version: 1\nsetup:\n  steps:\n    - run: true\n      directory: gone\n")
            << "directory_missing";
    }
    void anEarlierApprovalCanBeWithdrawnWhateverTheFileIsNow() {
        FAIFOCODE_SKIP_ON_WINDOWS("a worktree is not set up on Windows");
        REQUIRE_LOCAL_JOBS();
        QFETCH(QByteArray, now);
        QFETCH(QString, problem);
        Local l;
        const QJsonArray labels{"os:linux"};
        const QJsonObject runner{{"runs_on", labels}};
        QVERIFY(l.approve().value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(l.state(), QStringLiteral("completed"), 60000);
        // No Runner is paired: nothing starts, but the user approved it.
        QCOMPARE(l.approve(runner).value("error_code").toString(),
                 QStringLiteral("runner_unavailable"));
        const auto digest = l.preview().value("digest").toString();
        QCOMPARE(l.preview(runner).value("approved"), QJsonValue(true));

        QVERIFY(now.isEmpty() ? git(l.f.repository, {"rm", "-q", ".faifocode/worktree.yaml"}) &&
                                    git(l.f.repository, {"commit", "-qm", "remove"})
                              : l.f.configure(now));
        for (const auto& place : {QJsonObject(), runner}) {
            const auto seen = l.preview(place);
            QCOMPARE(seen.value("problem").toObject().value("code").toString(), problem);
            QCOMPARE(seen.value("approved"), QJsonValue(false));
            QCOMPARE(seen.value("approved_other"), QJsonValue(true));
            QCOMPARE(seen.value("approved_places").toArray(),
                     (QJsonArray{QJsonValue(), QJsonValue(labels)}));
        }
        const auto left = l.run("session.setup.revoke");
        QVERIFY2(left.value("ok").toBool(), qPrintable(left.value("error_message").toString()));
        QCOMPARE(left.value("approved_other"), QJsonValue(false));
        QCOMPARE(left.value("approved_places").toArray(), QJsonArray{QJsonValue(labels)});
        QCOMPARE(l.preview(runner).value("approved_other"), QJsonValue(true));
        const auto none = l.run("session.setup.revoke", runner);
        QVERIFY(none.value("ok").toBool());
        QCOMPARE(none.value("approved_places").toArray(), QJsonArray());

        // The version that was approved is back, and is asked about again.
        QVERIFY(write(l.f.repository + "/.faifocode/worktree.yaml", configuration) &&
                git(l.f.repository, {"add", "-A"}) &&
                git(l.f.repository, {"commit", "-qm", "restore"}));
        for (const auto& place : {QJsonObject(), runner})
            QCOMPARE(l.preview(place).value("approved"), QJsonValue(false));
        QCOMPARE(l.preview().value("digest").toString(), digest);
        QCOMPARE(l.begin({{"digest", digest}}).value("error_code").toString(),
                 QStringLiteral("approval_required"));
    }

    void onlyTheLocalClientInAWritableConversationMayStart() {
        Local l;
        for (const auto* type :
             {"session.setup.preview", "session.setup.start", "session.setup.status",
              "session.setup.stop", "session.setup.revoke"})
            QCOMPARE(l.run(type, {{"approve", true}}, "owner", "cloud-control-v2")
                         .value("error_code")
                         .toString(),
                     QStringLiteral("forbidden"));
        l.seed("reader", l.f.worktree, "read-only");
        l.stop();
        l.start();
        QVERIFY(!l.preview({}, "reader").value("refusal").toString().isEmpty());
        QCOMPARE(l.approve({}, "reader").value("error_code").toString(),
                 QStringLiteral("permission_denied"));
        QVERIFY(l.f.runs().isEmpty());
    }

    // An agent cannot dress its own task up as an approved setup.
    void aTaskCannotClaimToBeASetup() {
        Local l;
        const auto reply = l.run(
            "session.task.start",
            {{"client_request_id", "forged"},
             {"kind", "process"},
             {"title", "Forged"},
             {"timeout_ms", 10000},
             {"execution_spec", QJsonObject{{"argv", QJsonArray{"/usr/bin/touch", "forged"}},
                                            {"cwd", l.f.worktree},
                                            {"env_delta", QJsonObject{}},
                                            {"worktree_setup", QJsonObject{{"digest", "x"}}}}}});
        QVERIFY(!reply.value("ok").toBool());
        QTest::qWait(200);
        QVERIFY(!QFile::exists(l.f.worktree + "/forged"));
    }

    void oneSetupRunsAtATimeInItsOwnWorktree() {
        FAIFOCODE_SKIP_ON_WINDOWS("a worktree is not set up on Windows");
        REQUIRE_LOCAL_JOBS();
        Local l(
            QByteArray(configuration)
                .replace("mkdir -p made", "mkdir -p made; while [ ! -e go ]; do sleep 0.05; done"));
        const auto tree = [&](const QString& name) {
            const auto path = l.f.root + '/' + name;
            if (!git(l.f.repository, {"worktree", "add", "-q", "-b", name, path, "main"}))
                qFatal("worktree");
            l.seed(name, path);
            return path;
        };
        const auto second = tree("second");
        const auto third = tree("third");
        const auto fourth = tree("fourth");
        l.stop();
        l.start();
        QVERIFY(l.approve().value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(l.state(), QStringLiteral("running"), 10000);
        QVERIFY(l.approve({}, "second").value("ok").toBool());
        QVERIFY(l.approve({}, "third").value("ok").toBool());
        QVERIFY(l.approve({}, "fourth").value("ok").toBool());
        QTest::qWait(300);
        QCOMPARE(l.state("second"), QStringLiteral("queued"));
        QCOMPARE(l.state("third"), QStringLiteral("queued"));
        // The same worktree has one setup at a time.
        QCOMPARE(l.approve().value("error_code").toString(), QStringLiteral("setup_running"));
        // The user started them for these worktrees as they are: work that goes on there does not
        // matter. A worktree made again at the path is another one.
        QVERIFY(write(second + "/src/module.txt", "new\n"));
        QVERIFY(git(l.f.repository, {"worktree", "remove", "--force", fourth}));
        QVERIFY(git(l.f.repository, {"worktree", "add", "-q", fourth, "fourth"}));
        for (const auto& path : {l.f.worktree, second, third, fourth})
            QVERIFY(QDir(path).mkdir("go"));
        for (const auto* session : {"owner", "second", "third"})
            QTRY_COMPARE_WITH_TIMEOUT(l.state(session), QStringLiteral("completed"), 60000);
        QTRY_COMPARE_WITH_TIMEOUT(l.state("fourth"), QStringLiteral("failed"), 60000);
        QCOMPARE(l.job("fourth").value("reason").toString(), QStringLiteral("worktree_replaced"));
        QVERIFY(!QFile::exists(fourth + "/runs.txt"));
    }
    void aWithdrawnApprovalStopsWhatStillWaits() {
        FAIFOCODE_SKIP_ON_WINDOWS("a worktree is not set up on Windows");
        REQUIRE_LOCAL_JOBS();
        Local l(
            QByteArray(configuration)
                .replace("mkdir -p made", "mkdir -p made; while [ ! -e go ]; do sleep 0.05; done"));
        const auto second = l.f.root + "/second";
        QVERIFY(git(l.f.repository, {"worktree", "add", "-q", "-b", "second", second, "main"}));
        l.stop();
        l.seed("second", second);
        l.start();
        QVERIFY(l.approve().value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(l.state(), QStringLiteral("running"), 10000);
        QVERIFY(l.approve({}, "second").value("ok").toBool());
        QCOMPARE(l.run("session.setup.revoke").value("approved"), QJsonValue(false));
        // What runs goes on: the user can stop it.
        QCOMPARE(l.state(), QStringLiteral("running"));
        QVERIFY(QDir(l.f.worktree).mkdir("go"));
        QTRY_COMPARE_WITH_TIMEOUT(l.state(), QStringLiteral("completed"), 60000);
        QTRY_COMPARE_WITH_TIMEOUT(l.state("second"), QStringLiteral("failed"), 60000);
        QCOMPARE(l.job("second").value("reason").toString(), QStringLiteral("approval_withdrawn"));
        QVERIFY(!QFile::exists(second + "/runs.txt"));
    }

    void aFailedSetupIsRetriedFromItsStep() {
        FAIFOCODE_SKIP_ON_WINDOWS("a worktree is not set up on Windows");
        REQUIRE_LOCAL_JOBS();
        Local l(QByteArray(configuration).replace("mkdir -p made", "[ -e made/go ]"));
        QVERIFY(l.approve({{"build", true}}).value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(l.state(), QStringLiteral("failed"), 60000);
        QCOMPARE(progressOf(l.job(), "name"), QStringLiteral("Install"));
        QCOMPARE(l.f.runs(), (QStringList{"prepare", "install"}));
        QCOMPARE(l.preview().value("finished").toObject().value("completed").toInt(), 1);
        QVERIFY(write(l.f.worktree + "/made/go", ""));
        QVERIFY(l.approve({{"build", true}}).value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(l.state(), QStringLiteral("completed"), 60000);
        QCOMPARE(l.f.runs().mid(2), (QStringList{"install", "build"}));
    }

    void aStoppedSetupIsCancelled() {
        FAIFOCODE_SKIP_ON_WINDOWS("a worktree is not set up on Windows");
        REQUIRE_LOCAL_JOBS();
        Local l("version: 1\nsetup:\n  steps:\n    - run: sleep 30\n");
        QVERIFY(l.approve().value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(l.state(), QStringLiteral("running"), 10000);
        // Another conversation of the same worktree may stop it.
        l.seed("mate", l.f.worktree);
        QVERIFY(l.run("session.setup.stop", {{"task_id", "other"}}).value("error_code") ==
                "task_not_found");
        QVERIFY(l.run("session.setup.stop", {{"task_id", l.job().value("task_id")}})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(l.state(), QStringLiteral("cancelled"), 60000);
        QVERIFY(l.approve().value("ok").toBool()); // and can be started again
    }

    void aRemovedWorktreeLeavesNoSetupBehind() {
        FAIFOCODE_SKIP_ON_WINDOWS("a worktree is not set up on Windows");
        REQUIRE_LOCAL_JOBS();
        Local l;
        QVERIFY(l.approve().value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(l.state(), QStringLiteral("completed"), 60000);
        QVERIFY(git(l.f.repository, {"worktree", "remove", "--force", l.f.worktree}));
        QCOMPARE(l.preview().value("error_code").toString(), QStringLiteral("invalid_worktree"));
        QVERIFY(git(l.f.repository, {"worktree", "add", "-q", l.f.worktree, "feature"}));
        // Made again at the same path: nothing of the old one counts.
        const auto preview = l.preview();
        QVERIFY(preview.value("ok").toBool());
        QVERIFY(!preview.contains("job"));
        QCOMPARE(preview.value("finished").toObject().value("completed").toInt(), 0);
    }

    // Trying a job again stays with that job's worktree after the conversation moved on.
    void anEarlierJobIsTriedAgainInItsOwnWorktree() {
        FAIFOCODE_SKIP_ON_WINDOWS("a worktree is not set up on Windows");
        REQUIRE_LOCAL_JOBS();
        Local l("version: 1\nsetup:\n  steps:\n    - run: sh ./go\n");
        const auto other = l.f.root + "/other";
        QVERIFY(git(l.f.repository, {"worktree", "add", "-q", "-b", "other", other, "main"}));
        QVERIFY(l.approve().value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(l.state(), QStringLiteral("failed"), 60000);
        const auto id = l.job().value("task_id").toString();
        l.stop();
        l.seed("owner", other, "ask", 2); // the conversation moved
        l.seed("mate", l.f.worktree);
        l.start();
        QCOMPARE(l.preview().value("worktree_path").toString(), other);
        const QJsonObject again{{"setup_task_id", id}};
        const auto shown = l.preview(again);
        QCOMPARE(shown.value("worktree_path").toString(), l.f.worktree);
        QCOMPARE(shown.value("job").toObject().value("task_id").toString(), id);
        // Only the conversation that started it, and only a setup.
        QCOMPARE(l.preview(again, "mate").value("error_code").toString(),
                 QStringLiteral("task_not_found"));
        for (const QJsonValue& unknown : {QJsonValue("none"), QJsonValue(""), QJsonValue(7)})
            QCOMPARE(l.preview({{"setup_task_id", unknown}}).value("error_code").toString(),
                     QStringLiteral("task_not_found"));
        QVERIFY(write(l.f.worktree + "/go", "echo again >> runs.txt\n"));
        QVERIFY(l.approve(again).value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(
            l.run("session.setup.status", again).value("job").toObject().value("state").toString(),
            QStringLiteral("completed"), 60000);
        QCOMPARE(l.f.runs(), QStringList{"again"});
        QVERIFY(!QFile::exists(other + "/runs.txt"));
        QVERIFY(l.job().isEmpty());
        // A worktree made again at the path is not the job's.
        QVERIFY(git(l.f.repository, {"worktree", "remove", "--force", l.f.worktree}));
        QCOMPARE(l.preview(again).value("error_code").toString(),
                 QStringLiteral("invalid_worktree"));
        QVERIFY(git(l.f.repository, {"worktree", "add", "-q", l.f.worktree, "feature"}));
        QCOMPARE(l.preview(again).value("error_code").toString(),
                 QStringLiteral("invalid_worktree"));
    }

    void aMovedConversationIsNotSetUpByAnOldPreview() {
        Local l;
        const auto reply =
            l.run("session.setup.start",
                  {{"digest", "x"}, {"client_request_id", "a"}, {"expected_context_revision", 7}});
        QCOMPARE(reply.value("error_code").toString(), QStringLiteral("stale_context"));
    }

    // Through a Runner, the one way Windows can start a setup; a local one passes the same gate.
    void aSetupIsNotStartedWhileAnUpdateHoldsTheEngine() {
        managed_remote_test::Joined j;
        prepare(j);
        QVERIFY(j.host->holdForUpdate());
        QJsonObject payload{{"runs_on", QJsonArray{"os:linux"}}};
        payload.insert("digest", j.run("session.setup.preview", payload).value("digest"));
        payload.insert("approve", true);
        payload.insert("client_request_id", "setup");
        const auto reply = j.run("session.setup.start", payload);
        QCOMPARE(reply.value("error_code").toString(), QStringLiteral("daemon_restarting"));
        QVERIFY(status(j).isEmpty());
        j.host->releaseUpdateHold();
        QVERIFY(!queuedSetup(j, {}).isEmpty());
    }

    void aRunnerTakesTheWholeSetupAsOneJob() {
        managed_remote_test::Joined j;
        prepare(j);
        const auto id = queuedSetup(j, {{"build", true}});
        QVERIFY(!id.isEmpty());
        // Waiting for a Runner is not a reason to run here.
        QTest::qWait(200);
        QVERIFY(!QFile::exists(j.e->repo + "/runs.txt"));
        QCOMPARE(status(j).value("runs_on").toArray(), (QJsonArray{"os:linux"}));
        j.e->assign();
        auto end = j.e->connect(1);
        QVERIFY(j.e->play(end, [&] { return j.e->ready; }, false));
        end.send(managed_remote_test::protocol::JobStarted{
            managed_remote_test::linkedJob, managed_remote_test::utc(j.e->parts.clock.time)});
        QVERIFY(j.until([&] { return j.state(id) == "running"; }));
        QVERIFY(!status(j).value("runner").toObject().value("name").toString().isEmpty());
        auto result = managed_remote_test::resultOf("failed", 1);
        end.send(result);
        QVERIFY(j.until([&] { return j.state(id) == "failed"; }));
        QCOMPARE(status(j).value("owner_session_id").toString(), QStringLiteral("owner"));
        QVERIFY(!QFile::exists(j.e->repo + "/runs.txt"));
        QCOMPARE(j.deliveries(id), 0); // the agent is not started for it
    }

    void aWithdrawnApprovalIsNotSentToTheRunner() {
        managed_remote_test::Joined j;
        prepare(j);
        const auto id = queuedSetup(j, {});
        QVERIFY(!id.isEmpty());
        QCOMPARE(
            j.run("session.setup.revoke", {{"runs_on", QJsonArray{"os:linux"}}}).value("approved"),
            QJsonValue(false));
        j.e->assign();
        auto end = j.e->connect(1);
        QVERIFY(j.until([&] { return j.state(id) == "failed"; }));
        QCOMPARE(status(j).value("reason").toString(), QStringLiteral("approval_withdrawn"));
        for (const auto& frame : end.take())
            QVERIFY(!std::holds_alternative<managed_remote_test::protocol::JobSpec>(frame));
        QVERIFY(j.until([&] { return j.e->h.relay.pending(QStringLiteral("cancel")) == 1; }));
    }

  private:
    static void prepare(managed_remote_test::Joined& j) {
        QVERIFY(write(j.e->repo + "/.faifocode/worktree.yaml", configuration));
        QVERIFY(write(j.e->repo + "/scripts/prepare.sh", "echo prepare >> runs.txt\n"));
        QVERIFY(write(j.e->repo + "/lock.txt", "one\n"));
        QVERIFY(git(j.e->repo, {"add", "-A"}));
        QVERIFY(git(j.e->repo, {"commit", "-qm", "setup"}));
    }
    static QJsonObject status(managed_remote_test::Joined& j) {
        return j.run("session.setup.status").value("job").toObject();
    }
    // A setup approved for a Runner and queued at the Relay; empty on failure.
    static QString queuedSetup(managed_remote_test::Joined& j, QJsonObject payload) {
        payload.insert("runs_on", QJsonArray{"os:linux"});
        payload.insert("digest", j.run("session.setup.preview", payload).value("digest"));
        payload.insert("approve", true);
        payload.insert("client_request_id", "setup");
        const auto started = j.run("session.setup.start", payload);
        const auto id = started.value("job").toObject().value("task_id").toString();
        if (id.isEmpty() ||
            !j.until([&] { return j.e->h.relay.pending(QStringLiteral("submit")) == 1; })) {
            qWarning() << started;
            return {};
        }
        auto job = remote_job_test::relayJob(QStringLiteral("queued"));
        job.jobId = managed_remote_test::linkedJob;
        return j.e->h.relay.answer(QStringLiteral("submit"), job) ? id : QString();
    }
};

QTEST_GUILESS_MAIN(WorktreeSetupHostTest)
#include "WorktreeSetupHostTest.moc"
