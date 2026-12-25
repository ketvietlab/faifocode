#include "AgentTestFixture.h"
#include "LocalJobSupport.h"
#include "TestPaths.h"
#include "WorktreeSetupFixture.h"
#include "storage/BackgroundTaskLedger.h"

#include <QSqlQuery>
#include <QtTest>

using namespace faifocode::daemon;
using worktree_setup_test::configuration;
using worktree_setup_test::git;
using worktree_setup_test::read;
using worktree_setup_test::write;

// A team's worktrees are set up by themselves after one approval: a real repository, real
// worktrees and executor processes, and members on the fake provider.
namespace {
// The setup waits for a file outside the repository, so a test decides when a setup ends.
QByteArray held(const QString& gate) {
    return QByteArray(configuration)
        .replace("mkdir -p made",
                 "mkdir -p made; while [ ! -e '" + gate.toUtf8() + "' ]; do sleep 0.2; done");
}

struct Rig {
    explicit Rig(const QByteArray& config = {}, const QString& policy = "ask",
                 const int developers = 1) {
        // A task's worktree is removed only while every commit of it is on a remote.
        const auto origin = f.root + "/origin.git";
        if (!git(f.root, {"init", "-q", "--bare", origin}) ||
            !git(f.repository, {"remote", "add", "origin", origin}) ||
            !configure(config.isEmpty() ? held(gate()) : config) || !daemon.open())
            qFatal("rig");
        // A conversation of the user's own, in a worktree no team made.
        owner = daemon.start("codex", "Hello", {}, f.worktree);
        const QJsonObject codex{{"provider", "codex"}};
        const auto created = run(
            "team.create",
            {{"repository", f.repository},
             {"name", "Shop"},
             {"integration_branch", "main"},
             {"execution_policy", policy},
             {"risk_acknowledged", policy == "full"},
             {"plan",
              QJsonObject{{"leader", codex},
                          {"developers", QJsonObject{{"provider", "codex"}, {"count", developers}}},
                          {"reviewer", QJsonObject{{"provider", "claude"}}}}}});
        const auto team = created.value("team").toObject();
        teamId = team.value("id").toString();
        if (owner.isEmpty() || teamId.isEmpty())
            qFatal("team: %s", qPrintable(agent_test::text(created)));
        for (int i = 1; i <= developers; ++i)
            developer.append(
                team.value("members").toArray().at(i).toObject().value("session_id").toString());
    }
    // Lets go of every held setup, so none outlives the test.
    ~Rig() { open(); }

    [[nodiscard]] bool push() const { return git(f.repository, {"push", "-q", "origin", "main"}); }
    [[nodiscard]] bool configure(const QByteArray& config) const {
        return f.configure(config) && push();
    }
    [[nodiscard]] QString gate() const { return f.root + "/gate"; }
    void open() const { (void)write(gate(), {}); }

    QJsonObject run(const QString& type, const QJsonObject& payload,
                    const QString& session = QString()) {
        const auto result = std::make_shared<QJsonObject>();
        daemon.host->handleCommandDeferred(
            agent_test::request(type, payload, session, session.isEmpty() ? -1 : 1), "desktop-test",
            [result](const QJsonObject& reply) { *result = reply; });
        (void)QTest::qWaitFor([result] { return !result->isEmpty(); }, 90000);
        return *result;
    }
    // The user's own setup in their worktree, which is also what stores the approval. Without
    // `wait` it is left running, when the gate holds it.
    bool approve(const bool wait = true) {
        const auto digest = run("session.setup.preview", {}, owner).value("digest");
        const auto started =
            run("session.setup.start",
                {{"digest", digest}, {"approve", true}, {"client_request_id", "approve"}}, owner);
        if (!started.value("ok").toBool()) {
            qWarning() << started;
            return false;
        }
        if (!wait)
            return QTest::qWaitFor(
                [&] {
                    const auto now = state(owner);
                    return now == "running" || now == "completed";
                },
                60000);
        open();
        const bool done = QTest::qWaitFor([&] { return state(owner) == "completed"; }, 60000);
        return QFile::remove(gate()) && done;
    }
    // Creates the next task and gives it to `member`; the task as the reply has it.
    QJsonObject assign(const QString& member) {
        const auto id = QStringLiteral("T-%1").arg(++tasks);
        (void)run("team.task.create", {{"team_id", teamId}, {"title", "Part " + id}});
        const auto reply =
            run("team.task.assign", {{"team_id", teamId}, {"task_id", id}, {"owner", member}});
        if (!reply.value("ok").toBool())
            qWarning() << reply;
        return reply.value("task").toObject();
    }
    // The assignment as the member was given it.
    QString assignment(const QString& member, const QString& task) {
        QString found;
        (void)QTest::qWaitFor(
            [&] {
                for (const auto& message : daemon.payloads(member, "user.message")) {
                    const auto text = agent_test::text(message);
                    if (text.contains("Part " + task))
                        found = text;
                }
                return !found.isEmpty();
            },
            60000);
        return found;
    }
    QJsonObject job(const QString& session) {
        return run("session.setup.status", {}, session).value("job").toObject();
    }
    QString state(const QString& session) { return job(session).value("state").toString(); }
    // The newest setup of a worktree, whoever owns it.
    QJsonObject record(const QString& worktree) {
        auto ledger = daemon.journal->backgroundTasks();
        QJsonObject found;
        for (const auto& id : jobs(worktree))
            found = ledger.runtimeTask(id);
        return found;
    }
    QStringList jobs(const QString& worktree) {
        QStringList found;
        QSqlQuery query(daemon.journal->backgroundTasks().database());
        query.prepare("SELECT task_id FROM managed_jobs WHERE "
                      "json_extract(record,'$.execution.worktree_setup.worktree')=? "
                      "ORDER BY sequence");
        query.addBindValue(worktree);
        if (!query.exec())
            qFatal("jobs");
        while (query.next())
            found.append(query.value(0).toString());
        return found;
    }
    // The setups of a worktree, once there are `count`: a machine that checks job containment
    // first admits a job a moment after the assignment is sent.
    bool queues(const QString& worktree, const int count = 1) {
        return QTest::qWaitFor([&] { return jobs(worktree).size() >= count; }, 60000) &&
               jobs(worktree).size() == count;
    }
    bool reaches(const QString& worktree, const QString& wanted) {
        const bool there =
            QTest::qWaitFor([&] { return record(worktree).value("state") == wanted; }, 60000);
        if (!there)
            qWarning() << wanted << record(worktree)
                       << questions(record(worktree).value("owner_session_id").toString());
        return there;
    }
    // Turns that a finished job started for the member, with the text they were given.
    QList<QJsonObject> wakes(const QString& member) const {
        QList<QJsonObject> found;
        for (const auto& message : daemon.payloads(member, "user.message"))
            if (!message.value("background_task_id").toString().isEmpty())
                found.append(message);
        return found;
    }
    QStringList notices(const QString& member) const {
        QStringList found;
        for (const auto& notice : daemon.payloads(member, "agent_message.state"))
            if (notice.value("kind") == "worktree_setup")
                found.append(notice.value("state").toString());
        return found;
    }
    QJsonArray questions(const QString& member) {
        return run("session.pending_approvals", {}, member).value("pending_approvals").toArray();
    }
    bool answer(const QString& member, const QString& decision) {
        return run("approval.resolve",
                   {{"approval_id",
                     questions(member).first().toObject().value("approval_id").toString()},
                    {"decision", decision}},
                   member)
            .value("ok")
            .toBool();
    }
    bool done(const QString& task) {
        const auto reply =
            run("team.task.close", {{"team_id", teamId}, {"task_id", task}, {"note", "Dropped"}});
        if (!reply.value("ok").toBool())
            qWarning() << reply;
        return reply.value("ok").toBool();
    }

    worktree_setup_test::Fixture f;
    agent_test::Fixture daemon;
    QString owner;
    QString teamId;
    QStringList developer;
    int tasks{0};
};

const QString brief = QStringLiteral("Setup: the commands of .faifocode/worktree.yaml");
} // namespace

class WorktreeSetupTeamTest final : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
        qputenv("GIT_CONFIG_GLOBAL", "/dev/null");
        qputenv("GIT_CONFIG_NOSYSTEM", "1");
        qputenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT", "1");
    }

    // One approval, given in another worktree, sets up every new task's worktree: one at a time,
    // while the members already have their assignments.
    void oneApprovalSetsUpTheWorktreeOfEveryTask() {
        FAIFOCODE_SKIP_ON_WINDOWS("a worktree is not set up on Windows");
        REQUIRE_LOCAL_JOBS();
        Rig r({}, "ask", 3);
        QVERIFY(r.approve());
        QStringList trees;
        for (int i = 0; i < 3; ++i) {
            const auto task = r.assign(r.developer.at(i));
            trees.append(task.value("worktree").toString());
            QVERIFY(r.assignment(r.developer.at(i), task.value("id").toString()).contains(brief));
            QVERIFY(r.queues(trees.last()));
            const auto record = r.record(trees.last());
            const auto setup =
                record.value("execution").toObject().value("worktree_setup").toObject();
            QCOMPARE(record.value("owner_session_id").toString(), r.developer.at(i));
            QCOMPARE(record.value("on_completion").toString(), QStringLiteral("resume_on_failure"));
            QCOMPARE(setup.value("base_commit"), task.value("base_commit"));
            QVERIFY(setup.value("automatic").toBool());
        }
        QVERIFY(r.reaches(trees.at(0), "running"));
        QTest::qWait(300);
        QCOMPARE(r.record(trees.at(1)).value("state").toString(), QStringLiteral("queued"));
        QCOMPARE(r.record(trees.at(2)).value("state").toString(), QStringLiteral("queued"));
        r.open();
        for (int i = 0; i < 3; ++i) {
            QVERIFY(r.reaches(trees.at(i), "completed"));
            QCOMPARE(read(trees.at(i) + "/runs.txt"), QByteArray("prepare\ninstall\n"));
            QCOMPARE(r.jobs(trees.at(i)).size(), 1);
        }
        // Success starts no turn and asks nothing.
        QTest::qWait(300);
        for (const auto& member : r.developer) {
            QVERIFY(r.wakes(member).isEmpty());
            QVERIFY(r.questions(member).isEmpty());
            QVERIFY(r.notices(member).isEmpty());
        }
    }

    // Planning the setup reads Git off the event loop while the assignment waits for it.
    void anUpdateWaitsForASetupThatIsStarting() {
        FAIFOCODE_SKIP_ON_WINDOWS("a worktree is not set up on Windows");
        REQUIRE_LOCAL_JOBS();
        Rig r;
        QVERIFY(r.approve(false));
        const auto starting = QStringLiteral("A worktree is being set up.");
        const auto task = r.assign(r.developer.first());
        QDeadlineTimer patience(30000);
        while (!r.daemon.host->updateBlockers().contains(starting) && !patience.hasExpired())
            QCoreApplication::processEvents();
        QVERIFY(r.daemon.host->updateBlockers().contains(starting));
        QVERIFY(!r.daemon.host->holdForUpdate());
        QVERIFY(r.assignment(r.developer.first(), task.value("id").toString()).contains(brief));
        QVERIFY(!r.daemon.host->updateBlockers().contains(starting));
    }

    // Without an approval the task goes on and the user is told once for each content.
    void anUnapprovedSetupIsLeftOutAndSaidOnce() {
        FAIFOCODE_SKIP_ON_WINDOWS("a worktree is not set up on Windows");
        REQUIRE_LOCAL_JOBS();
        Rig r({}, "ask", 4);
        const auto notices = [&] {
            QStringList all;
            for (const auto& member : r.developer)
                all += r.notices(member);
            return all;
        };
        for (int i = 0; i < 2; ++i) {
            const auto task = r.assign(r.developer.at(i));
            const auto text = r.assignment(r.developer.at(i), task.value("id").toString());
            QVERIFY(!text.isEmpty() && !text.contains(brief));
            QVERIFY(r.jobs(task.value("worktree").toString()).isEmpty());
        }
        QCOMPARE(notices(), QStringList{"not_approved"});
        // Another content is said again; what was withdrawn is no approval.
        QVERIFY(r.configure("version: 1\nsetup:\n  steps:\n    - run: echo x >> runs.txt\n"));
        QVERIFY(r.approve(false));
        QVERIFY(r.run("session.setup.revoke", {}, r.owner).value("ok").toBool());
        const auto third = r.assign(r.developer.at(2));
        QVERIFY(!r.assignment(r.developer.at(2), third.value("id").toString()).contains(brief));
        QCOMPARE(notices(), (QStringList{"not_approved", "not_approved"}));
        // So is one that cannot be read; the task still has its worktree.
        QVERIFY(r.configure("version: 1\nsetup: {}\n"));
        const auto fourth = r.assign(r.developer.at(3));
        QVERIFY(QFileInfo(fourth.value("worktree").toString()).isDir());
        QVERIFY(!r.assignment(r.developer.at(3), fourth.value("id").toString()).isEmpty());
        QCOMPARE(notices(), (QStringList{"not_approved", "not_approved", "invalid"}));
    }
    // Windows cannot run it, which is said once; the tasks go on.
    void windowsLeavesTheSetupOutAndSaysItOnce() {
#ifndef Q_OS_WIN
        QSKIP("this machine has /bin/sh");
#endif
        Rig r({}, "ask", 2);
        QStringList notices;
        for (const auto& member : r.developer) {
            const auto task = r.assign(member);
            const auto text = r.assignment(member, task.value("id").toString());
            QVERIFY(!text.isEmpty() && !text.contains(brief));
            QVERIFY(QFileInfo(task.value("worktree").toString()).isDir());
            QVERIFY(r.jobs(task.value("worktree").toString()).isEmpty());
            notices += r.notices(member);
        }
        QCOMPARE(notices, QStringList{"unsupported"});
    }

    void aRepositoryWithoutSetupStepsSaysNothing_data() {
        QTest::addColumn<QByteArray>("config");
        QTest::newRow("only a build")
            << QByteArray("version: 1\nbuild:\n  steps:\n    - run: echo x\n");
        QTest::newRow("no configuration") << QByteArray();
    }
    void aRepositoryWithoutSetupStepsSaysNothing() {
        QFETCH(QByteArray, config);
        Rig r(config);
        if (config.isEmpty())
            QVERIFY(git(r.f.repository, {"rm", "-q", ".faifocode/worktree.yaml"}) &&
                    git(r.f.repository, {"commit", "-qm", "none"}) && r.push());
        const auto task = r.assign(r.developer.first());
        const auto text = r.assignment(r.developer.first(), task.value("id").toString());
        QVERIFY(!text.isEmpty() && !text.contains(brief));
        QVERIFY(r.jobs(task.value("worktree").toString()).isEmpty());
        QVERIFY(r.notices(r.developer.first()).isEmpty());
    }

    // The configuration is the one of the commit the task started at.
    void theBaseBranchMayMoveOn() {
        FAIFOCODE_SKIP_ON_WINDOWS("a worktree is not set up on Windows");
        REQUIRE_LOCAL_JOBS();
        Rig r;
        QVERIFY(r.approve(false)); // holds the machine's turn
        const auto task = r.assign(r.developer.first());
        QVERIFY(r.configure("version: 1\nsetup:\n  steps:\n    - run: echo later > runs.txt\n"));
        const auto tree = task.value("worktree").toString();
        QVERIFY(r.queues(tree));
        r.open();
        QVERIFY(r.reaches(tree, "completed"));
        QCOMPARE(read(tree + "/runs.txt"), QByteArray("prepare\ninstall\n"));
    }

    // When its turn comes in a worktree that has changed, the member's own permission decides.
    void aChangedWorktreeNeedsTheMembersPermission_data() {
        QTest::addColumn<QString>("policy");
        QTest::addColumn<QString>("change");
        QTest::addColumn<QString>("decision");
        QTest::addColumn<QString>("state");
        QTest::newRow("read-only, clean") << "read-only" << "" << "" << "completed";
        QTest::newRow("ask, clean") << "ask" << "" << "" << "completed";
        QTest::newRow("full, new file") << "full" << "file" << "" << "completed";
        QTest::newRow("ask, new file, allowed") << "ask" << "file" << "accept" << "completed";
        QTest::newRow("ask, new file, declined") << "ask" << "file" << "decline" << "failed";
        QTest::newRow("ask, new commit, allowed") << "ask" << "commit" << "accept" << "completed";
        QTest::newRow("read-only, new file") << "read-only" << "file" << "" << "failed";
    }
    void aChangedWorktreeNeedsTheMembersPermission() {
        FAIFOCODE_SKIP_ON_WINDOWS("a worktree is not set up on Windows");
        REQUIRE_LOCAL_JOBS();
        QFETCH(QString, policy);
        QFETCH(QString, change);
        QFETCH(QString, decision);
        QFETCH(QString, state);
        Rig r({}, policy);
        const auto member = r.developer.first();
        QVERIFY(r.approve(false)); // holds the machine's turn
        const auto task = r.assign(member);
        const auto tree = task.value("worktree").toString();
        QVERIFY(r.assignment(member, task.value("id").toString()).contains(brief));
        QVERIFY(r.queues(tree));
        QCOMPARE(r.record(tree).value("state").toString(), QStringLiteral("queued"));
        if (!change.isEmpty())
            QVERIFY(write(tree + "/src/new.txt", "work\n"));
        if (change == "commit")
            QVERIFY(git(tree, {"add", "-A"}) && git(tree, {"commit", "-qm", "work"}));
        r.open();
        if (!decision.isEmpty()) {
            QVERIFY(QTest::qWaitFor([&] { return !r.questions(member).isEmpty(); }, 60000));
            const auto asked = agent_test::text(r.questions(member).first().toObject());
            QVERIFY2(asked.contains("sh scripts/prepare.sh") && asked.contains("changed"),
                     qPrintable(asked));
            // The question holds nobody else's setup up.
            QCOMPARE(r.record(tree).value("slot_held"), QJsonValue(false));
            QVERIFY(!QFile::exists(tree + "/runs.txt"));
            QVERIFY(r.answer(member, decision));
        }
        QVERIFY(r.reaches(tree, state));
        const bool ran = state == "completed";
        QCOMPARE(read(tree + "/runs.txt"), QByteArray(ran ? "prepare\ninstall\n" : ""));
        if (!ran)
            QCOMPARE(r.record(tree).value("reason").toString(),
                     QStringLiteral("permission_denied"));
        // It ran, or a person or their settings kept it from running: neither wakes the member.
        QTest::qWait(300);
        QVERIFY(r.wakes(member).isEmpty());
        QVERIFY(r.questions(member).isEmpty());
    }

    void aFailedSetupWakesTheMemberWithItsLog() {
        FAIFOCODE_SKIP_ON_WINDOWS("a worktree is not set up on Windows");
        REQUIRE_LOCAL_JOBS();
        Rig r(
            "version: 1\nsetup:\n  steps:\n    - name: Install\n"
            "      run: if [ -e .git ] && [ ! -e fine ]; then echo no-such-package; exit 7; fi\n");
        QVERIFY(write(r.f.worktree + "/fine", ""));
        const auto member = r.developer.first();
        QVERIFY(r.approve(false));
        const auto task = r.assign(member);
        const auto tree = task.value("worktree").toString();
        QVERIFY(r.reaches(tree, "failed"));
        QTRY_COMPARE_WITH_TIMEOUT(r.wakes(member).size(), 1, 60000);
        // What the member's provider was given.
        const auto id = r.record(tree).value("task_id").toString();
        QCOMPARE(r.wakes(member).first().value("background_task_id").toString(), id);
        QTRY_VERIFY_WITH_TIMEOUT(agent_test::logText(r.daemon.codexLog).contains("no-such-package"),
                                 60000);
        QVERIFY(agent_test::logText(r.daemon.codexLog).contains(".faifocode/worktree.yaml"));
        QTest::qWait(300);
        QCOMPARE(r.wakes(member).size(), 1);
    }

    void aStoppedSetupWakesNobody() {
        FAIFOCODE_SKIP_ON_WINDOWS("a worktree is not set up on Windows");
        REQUIRE_LOCAL_JOBS();
        Rig r;
        const auto member = r.developer.first();
        QVERIFY(r.approve());
        const auto task = r.assign(member);
        const auto tree = task.value("worktree").toString();
        QVERIFY(r.reaches(tree, "running"));
        const auto id = r.record(tree).value("task_id");
        QTRY_VERIFY_WITH_TIMEOUT(
            r.run("session.setup.stop", {{"task_id", id}}, member).value("ok").toBool(), 60000);
        QVERIFY(r.reaches(tree, "cancelled"));
        QTest::qWait(300);
        QVERIFY(r.wakes(member).isEmpty());
    }

    // Removing a worktree ends its setup first, whatever that is at, and leaves nothing behind.
    void aRemovedWorktreeEndsItsSetup_data() {
        QTest::addColumn<QString>("at");
        for (const auto* at : {"running", "queued", "asking"})
            QTest::newRow(at) << QString(at);
    }
    void aRemovedWorktreeEndsItsSetup() {
        FAIFOCODE_SKIP_ON_WINDOWS("a worktree is not set up on Windows");
        REQUIRE_LOCAL_JOBS();
        QFETCH(QString, at);
        Rig r;
        const auto member = r.developer.first();
        QVERIFY(r.approve(at == "running"));
        const auto task = r.assign(member);
        const auto tree = task.value("worktree").toString();
        const auto id = task.value("id").toString();
        QVERIFY(!r.assignment(member, id).isEmpty());
        QVERIFY(r.queues(tree));
        if (at == "running") {
            QVERIFY(r.reaches(tree, "running"));
        } else if (at == "asking") {
            QVERIFY(write(tree + "/lock.txt", "two\n"));
            r.open();
            QVERIFY(QTest::qWaitFor([&] { return !r.questions(member).isEmpty(); }, 60000));
            QVERIFY(git(tree, {"checkout", "-q", "--", "lock.txt"}));
        }
        QVERIFY(r.done(id));
        QJsonObject removed;
        // Not QTRY_VERIFY, which asks once more after it succeeded.
        const bool gone = QTest::qWaitFor(
            [&] {
                removed = r.run("team.worktree.remove", {{"team_id", r.teamId}, {"task_id", id}});
                return removed.value("ok").toBool();
            },
            60000);
        QVERIFY2(gone, qPrintable(agent_test::text(removed)));
        QVERIFY(!QFileInfo::exists(tree));
        QCOMPARE(r.record(tree).value("state").toString(), QStringLiteral("cancelled"));
        QVERIFY(r.questions(member).isEmpty());
        r.open();
        QTest::qWait(300);
        QVERIFY(!QFileInfo::exists(tree));
        QVERIFY(r.wakes(member).isEmpty());
    }

    // A setup that waited when the daemon stopped does not run by itself afterwards: the member
    // is told, and the user's approval is still there.
    void aRestartEndsAWaitingSetup() {
        FAIFOCODE_SKIP_ON_WINDOWS("a worktree is not set up on Windows");
        REQUIRE_LOCAL_JOBS();
        Rig r;
        const auto member = r.developer.first();
        QVERIFY(r.approve(false)); // holds the machine's turn
        const auto task = r.assign(member);
        const auto tree = task.value("worktree").toString();
        QVERIFY(!r.assignment(member, task.value("id").toString()).isEmpty());
        QVERIFY(r.queues(tree));
        QCOMPARE(r.record(tree).value("state").toString(), QStringLiteral("queued"));
        r.daemon.restart();
        QVERIFY(r.reaches(tree, "interrupted"));
        QTRY_COMPARE_WITH_TIMEOUT(r.wakes(member).size(), 1, 60000);
        QCOMPARE(r.jobs(tree).size(), 1);
        QVERIFY(!QFile::exists(tree + "/runs.txt"));
        QCOMPARE(r.run("session.setup.preview", {}, member).value("approved"), QJsonValue(true));
    }

    // The plan of a worktree is not kept over a restart. It is read again before the task's next
    // owner is told, so what the assignment says is what happens.
    void anAssignmentAfterARestartSaysWhetherTheSetupRuns_data() {
        QTest::addColumn<QByteArray>("config"); // instead of the usual one
        QTest::addColumn<bool>("approved");
        QTest::newRow("approved") << QByteArray() << true;
        QTest::newRow("not approved") << QByteArray() << false;
        QTest::newRow("missing") << QByteArray("-") << false;
        QTest::newRow("invalid") << QByteArray("version: 9\n") << false;
    }
    void anAssignmentAfterARestartSaysWhetherTheSetupRuns() {
        FAIFOCODE_SKIP_ON_WINDOWS("a worktree is not set up on Windows");
        QFETCH(QByteArray, config);
        QFETCH(bool, approved);
        // The other rows start no job.
        if (approved) {
            REQUIRE_LOCAL_JOBS();
        }
        Rig r(config == "-" ? QByteArray() : config, "ask", 2);
        if (config == "-")
            QVERIFY(git(r.f.repository, {"rm", "-q", ".faifocode/worktree.yaml"}) &&
                    git(r.f.repository, {"commit", "-qm", "remove"}) && r.push());
        // The first owner's assignment comes before the user approved anything.
        const auto task = r.assign(r.developer.at(0));
        const auto tree = task.value("worktree").toString();
        const auto id = task.value("id").toString();
        const auto first = r.assignment(r.developer.at(0), id);
        QVERIFY(!first.isEmpty() && !first.contains(brief));
        if (approved)
            QVERIFY(r.approve());
        r.daemon.restart();
        QVERIFY(r.jobs(tree).isEmpty());
        const auto handed = r.run("team.task.handover", {{"team_id", r.teamId},
                                                         {"task_id", id},
                                                         {"owner", r.developer.at(1)},
                                                         {"reason", "Lane"}});
        QVERIFY2(handed.value("ok").toBool(), qPrintable(agent_test::text(handed)));
        const auto second = r.assignment(r.developer.at(1), id);
        QVERIFY(!second.isEmpty());
        QCOMPARE(second.contains(brief), approved);
        if (!approved) {
            QTest::qWait(500);
            QVERIFY(r.jobs(tree).isEmpty());
            return;
        }
        // It was queued before the member was told so.
        QCOMPARE(r.jobs(tree).size(), 1);
        QCOMPARE(r.record(tree).value("owner_session_id").toString(), r.developer.at(1));
        r.open();
        QVERIFY(r.reaches(tree, "completed"));
    }

    // A restart ended the setup before it was done, so the task's next owner gets one.
    void aRestartedSetupGoesToTheNextOwner() {
        FAIFOCODE_SKIP_ON_WINDOWS("a worktree is not set up on Windows");
        REQUIRE_LOCAL_JOBS();
        Rig r({}, "ask", 2);
        QVERIFY(r.approve(false)); // holds the machine's turn
        const auto task = r.assign(r.developer.at(0));
        const auto tree = task.value("worktree").toString();
        const auto id = task.value("id").toString();
        QVERIFY(!r.assignment(r.developer.at(0), id).isEmpty());
        QVERIFY(r.queues(tree));
        r.daemon.restart();
        QVERIFY(r.reaches(tree, "interrupted"));
        const auto handed = r.run("team.task.handover", {{"team_id", r.teamId},
                                                         {"task_id", id},
                                                         {"owner", r.developer.at(1)},
                                                         {"reason", "Lane"}});
        QVERIFY2(handed.value("ok").toBool(), qPrintable(agent_test::text(handed)));
        QVERIFY(r.assignment(r.developer.at(1), id).contains(brief));
        QCOMPARE(r.jobs(tree).size(), 2);
        r.open();
        QVERIFY(r.reaches(tree, "completed"));
        QCOMPARE(r.record(tree).value("owner_session_id").toString(), r.developer.at(1));
    }

    // The user approved a version, the branch moved to another one, and the user withdrew what
    // they had approved. The branch going back to it sets nothing up.
    void aWithdrawnEarlierVersionSetsUpNoTask() {
        FAIFOCODE_SKIP_ON_WINDOWS("a worktree is not set up on Windows");
        REQUIRE_LOCAL_JOBS();
        Rig r;
        const auto member = r.developer.first();
        QVERIFY(r.approve());
        QVERIFY(git(r.f.repository, {"rm", "-q", ".faifocode/worktree.yaml"}) &&
                git(r.f.repository, {"commit", "-qm", "remove"}) && r.push());
        QCOMPARE(r.run("session.setup.preview", {}, r.owner).value("approved_other"),
                 QJsonValue(true));
        QVERIFY(r.run("session.setup.revoke", {}, r.owner).value("ok").toBool());
        QVERIFY(write(r.f.repository + "/.faifocode/worktree.yaml", held(r.gate())) &&
                git(r.f.repository, {"add", "-A"}) &&
                git(r.f.repository, {"commit", "-qm", "restore"}) && r.push());
        const auto task = r.assign(member);
        const auto text = r.assignment(member, task.value("id").toString());
        QVERIFY(!text.isEmpty() && !text.contains(brief));
        QTest::qWait(300);
        QVERIFY(r.jobs(task.value("worktree").toString()).isEmpty());
        QCOMPARE(r.notices(member), QStringList{"not_approved"});
    }

    // The new owner's job takes the place of the previous one's, which wakes nobody.
    void aHandoverGivesTheSetupToTheNewOwner() {
        FAIFOCODE_SKIP_ON_WINDOWS("a worktree is not set up on Windows");
        REQUIRE_LOCAL_JOBS();
        Rig r({}, "ask", 2);
        QVERIFY(r.approve(false)); // holds the machine's turn
        const auto task = r.assign(r.developer.at(0));
        const auto tree = task.value("worktree").toString();
        const auto id = task.value("id").toString();
        QVERIFY(!r.assignment(r.developer.at(0), id).isEmpty());
        QVERIFY(r.queues(tree));
        const auto handed = r.run("team.task.handover", {{"team_id", r.teamId},
                                                         {"task_id", id},
                                                         {"owner", r.developer.at(1)},
                                                         {"reason", "Lane"}});
        QVERIFY2(handed.value("ok").toBool(), qPrintable(agent_test::text(handed)));
        QVERIFY(r.assignment(r.developer.at(1), id).contains(brief));
        QVERIFY(r.queues(tree, 2));
        QCOMPARE(r.record(tree).value("owner_session_id").toString(), r.developer.at(1));
        auto ledger = r.daemon.journal->backgroundTasks();
        QCOMPARE(ledger.runtimeTask(r.jobs(tree).first()).value("state").toString(),
                 QStringLiteral("cancelled"));
        r.open();
        QVERIFY(r.reaches(tree, "completed"));
        QTest::qWait(300);
        QVERIFY(r.wakes(r.developer.at(0)).isEmpty() && r.wakes(r.developer.at(1)).isEmpty());
        // Set up already: another handover starts nothing.
        const auto back = r.run("team.task.handover", {{"team_id", r.teamId},
                                                       {"task_id", id},
                                                       {"owner", r.developer.at(0)},
                                                       {"reason", "Back"}});
        QVERIFY2(back.value("ok").toBool(), qPrintable(agent_test::text(back)));
        QTest::qWait(500);
        QCOMPARE(r.jobs(tree).size(), 2);
    }

    // An agent has no way to the approval: neither its tools nor a job of its own.
    void aMemberCannotApprove() {
        Rig r;
        const auto member = r.developer.first();
        const auto task = r.assign(member);
        QVERIFY(!r.assignment(member, task.value("id").toString()).isEmpty());
        const auto digest = r.run("session.setup.preview", {}, member).value("digest");
        const QJsonObject payload{
            {"digest", digest}, {"approve", true}, {"client_request_id", "mine"}};
        for (const auto* operation : {"session.setup.start", "agents.session.setup.start",
                                      "agents.setup_start", "session.setup.revoke"}) {
            QVERIFY(!r.daemon.agents(member, operation, payload).value("ok").toBool());
            QVERIFY(!AgentBroker::isOperation(operation));
        }
        QCOMPARE(r.run("session.setup.preview", {}, member).value("approved"), QJsonValue(false));
        QVERIFY(r.jobs(task.value("worktree").toString()).isEmpty());
    }
};

QTEST_GUILESS_MAIN(WorktreeSetupTeamTest)
#include "WorktreeSetupTeamTest.moc"
