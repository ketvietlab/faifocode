#include "AgentTestFixture.h"
#include "FakeCodex.h"
#include "LocalJobSupport.h"
#include "TaskCommands.h"
#include "providers/CodexAdapter.h"
#include "runtime/ManagedTaskWorktree.h"
#include "runtime/SessionHost.h"
#include "storage/BackgroundTaskLedger.h"
#include "storage/LocalJournal.h"
#include "teams/Team.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QProcess>
#include <QScopeGuard>
#include <QSqlDatabase>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

// ADR 0143 §2-§4 and §6: a fork of the owner, a worktree of its own, how deep agent jobs nest,
// and how the catalog names a child's owner.
using namespace faifocode::daemon;

namespace {
QString taskId(const QJsonObject& reply) {
    return reply.value("task").toObject().value("task_id").toString();
}

QJsonObject command(SessionHost& host, const QString& type, const QJsonObject& payload,
                    const QString& session = "owner", const qint64 generation = 1) {
    auto result = std::make_shared<QJsonObject>();
    host.handleCommandDeferred({{"message_id", QUuid::createUuid().toString()},
                                {"message_type", type},
                                {"session_id", session},
                                {"session_generation", generation},
                                {"payload", payload}},
                               "local-test",
                               [result](const QJsonObject& reply) { *result = reply; });
    QElapsedTimer timer;
    timer.start();
    while (result->isEmpty() && timer.elapsed() < 6000)
        QTest::qWait(10);
    return *result;
}

QJsonObject task(SessionHost& host, const QString& id, const QString& session = "owner") {
    return command(host, "session.task.get", {{"task_id", id}}, session).value("task").toObject();
}

QJsonObject agentJob(const QString& key, const QJsonObject& spec) {
    return {{"client_request_id", key}, {"kind", "agent"},           {"title", "Review the parser"},
            {"timeout_ms", 10000},      {"on_completion", "notify"}, {"execution_spec", spec}};
}

QString childOf(SessionHost& host, const QString& id) {
    return task(host, id)
        .value("execution_identity")
        .toObject()
        .value("child_session_id")
        .toString();
}

StoredSession storedSession(const LocalJournal& journal, const QString& id) {
    for (const auto& session : journal.sessions())
        if (session.id == id)
            return session;
    return {};
}

QStringList eventTypes(const LocalJournal& journal, const QString& session) {
    QStringList types;
    for (const QJsonValue& value : journal.eventsAfter(session, 1, 0))
        types.append(value.toObject().value("event_type").toString());
    return types;
}

QJsonObject listed(SessionHost& host, const QString& session) {
    const auto list = host.handleCommand(agent_test::request("session.list"), "desktop");
    for (const auto value : list.value("sessions").toArray())
        if (value.toObject().value("session_id") == session)
            return value.toObject();
    return {};
}

QString readAll(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

bool git(const QString& directory, const QStringList& arguments, QString* output = nullptr) {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start("git",
                  QStringList{"-c", "user.email=t@example.com", "-c", "user.name=T"} + arguments);
    if (!process.waitForFinished(15000) || process.exitCode() != 0)
        return false;
    if (output != nullptr)
        *output = QString::fromUtf8(process.readAllStandardOutput()).trimmed();
    return true;
}

// A repository with one commit, in its own folder so worktrees made beside it stay inside
// `directory`.
QString repository(const QTemporaryDir& directory) {
    const QString path = directory.filePath("shop");
    if (!QDir().mkpath(path) || !git(path, {"init", "-q", "-b", "main"}) ||
        !git(path, {"commit", "-q", "--allow-empty", "-m", "start"}))
        return {};
    return QFileInfo(path).canonicalFilePath();
}

struct Host final {
    QTemporaryDir directory;
    QString log = directory.filePath("provider.log");
    LocalJournal journal{directory.filePath("journal.sqlite")};
    std::unique_ptr<CodexAdapter> adapter;
    std::unique_ptr<SessionHost> host;

    bool start(const QString& cwd, const QString& thread, const QString& teamRole = {}) {
        qputenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT", "1");
        if (!writeFakeCodex(directory.filePath(fixtureName("fake-codex")), log))
            return false;
        StoredSession owner;
        owner.id = "owner";
        owner.worktreePath = cwd;
        owner.adapter = "codex";
        owner.threadId = thread;
        owner.state = "ready";
        owner.executionPolicy = "full";
        if (!journal.upsertSession(owner))
            return false;
        // The owner as a member of a team, with another member leading it.
        if (!teamRole.isEmpty()) {
            StoredSession lead = owner;
            lead.id = teamRole == teams::role::leader ? "developer" : "lead";
            if (!journal.upsertSession(lead))
                return false;
            teams::Team team;
            team.name = "Synthetic team";
            team.repository = cwd;
            team.members.append({.sessionId = "owner", .role = teamRole, .name = "Owner"});
            team.members.append({.sessionId = lead.id,
                                 .role = teamRole == teams::role::leader ? teams::role::developer
                                                                         : teams::role::leader,
                                 .name = "Other"});
            if (!journal.insertTeam(cwd, teams::toJson(team), team.memberSessions()))
                return false;
        }
        adapter = std::make_unique<CodexAdapter>(directory.filePath(fixtureName("fake-codex")));
        host = std::make_unique<SessionHost>(&journal, adapter.get());
        return true;
    }

    ~Host() {
        host.reset();
        if (adapter)
            adapter->stop();
        qunsetenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT");
    }
};
} // namespace

class ManagedTaskForkTest final : public QObject {
    Q_OBJECT
  private slots:
    void aForkStartsFromItsOwnersThreadAndStartsNoAgents() {
        Host fixture;
        const auto cwd = QFileInfo(fixture.directory.path()).canonicalFilePath();
        QVERIFY(fixture.start(cwd, "owner-thread"));
        SessionHost& host = *fixture.host;
        const auto turn = command(host, "session.start_turn", {{"prompt", "big-context"}});
        QVERIFY2(turn.value("ok").toBool(), qPrintable(turn.value("error_message").toString()));
        QTRY_VERIFY_WITH_TIMEOUT(eventTypes(fixture.journal, "owner").contains("turn.completed"),
                                 5000);
        const auto started =
            command(host, "session.task.start",
                    agentJob("fork-request", {{"prompt", "Review it"}, {"context", "fork"}}));
        QVERIFY2(started.value("ok").toBool(),
                 qPrintable(started.value("error_message").toString()));
        QCOMPARE(started.value("inherited_tokens").toInteger(), 250'000);
        QVERIFY(started.value("context_warning").toString().contains("large context"));
        // One job writing in the owner's checkout shares it with no other agent job.
        QVERIFY(!started.contains("shared_checkout"));
        const auto id = taskId(started);
        QTRY_COMPARE_WITH_TIMEOUT(task(host, id).value("state"), "completed", 8000);
        const auto child = childOf(host, id);
        QVERIFY(!child.isEmpty());

        // The child is the provider's fork of the owner's thread, named for its job.
        const auto stored = storedSession(fixture.journal, child);
        QCOMPARE(stored.threadId, "fork-of-owner-thread");
        QCOMPARE(stored.title, "Review the parser");
        QCOMPARE(stored.worktreePath, cwd);
        const auto log = readAll(fixture.log);
        QVERIFY(log.contains("fork:"));
        QVERIFY(log.contains("[FaifoCode fork]"));
        QVERIFY(log.contains("Review it"));
        const auto types = eventTypes(fixture.journal, child);
        QVERIFY(types.contains("session.forked"));
        QVERIFY(types.contains("task.child_linked"));

        // The catalog names the owner on the child's row, for the nested sidebar.
        const auto spawnedBy = listed(host, child).value("spawned_by").toObject();
        QCOMPARE(spawnedBy.value("session_id"), "owner");
        QCOMPARE(spawnedBy.value("task_id"), id);
        QCOMPARE(spawnedBy.value("context"), "fork");
        QCOMPARE(spawnedBy.value("depth").toInt(), 1);
        QVERIFY(!listed(host, "owner").contains("spawned_by"));
        QCOMPARE(listed(host, "owner").value("live_children").toInt(), 0);

        // A fork reports back; it starts and continues no agent jobs of its own.
        const auto nested = command(host, "session.task.start",
                                    agentJob("nested", {{"prompt", "Go deeper"}}), child);
        QCOMPARE(nested.value("error_code"), "agent_depth_exceeded");
        // A fork keeps its owner's provider and model.
        QCOMPARE(command(host, "session.task.start",
                         agentJob("configured",
                                  {{"prompt", "Review it"}, {"context", "fork"}, {"model", "m"}}))
                     .value("error_code"),
                 "invalid_request");
    }

    // A team developer does its task itself; the leader may still delegate.
    void aTeamDeveloperStartsNoAgentJobs() {
        Host developer;
        const auto cwd = QFileInfo(developer.directory.path()).canonicalFilePath();
        QVERIFY(developer.start(cwd, "owner-thread", teams::role::developer));
        for (const auto& spec : {QJsonObject{{"prompt", "Split and commit"}},
                                 QJsonObject{{"prompt", "Review it"}, {"context", "fork"}}}) {
            const auto refused = command(*developer.host, "session.task.start",
                                         agentJob(spec.value("context").toString("fresh"), spec));
            QCOMPARE(refused.value("error_code"), "team_role_refused");
        }
        QVERIFY(!readAll(developer.log).contains("fork:"));

        Host leader;
        const auto leaderCwd = QFileInfo(leader.directory.path()).canonicalFilePath();
        QVERIFY(leader.start(leaderCwd, "owner-thread", teams::role::leader));
        const auto started = command(*leader.host, "session.task.start",
                                     agentJob("lead", {{"prompt", "Survey the parser"}}));
        QVERIFY2(started.value("ok").toBool(),
                 qPrintable(started.value("error_message").toString()));
        QTRY_COMPARE_WITH_TIMEOUT(task(*leader.host, taskId(started)).value("state"), "completed",
                                  8000);
    }

    // It keeps process jobs for builds and tests.
    void aTeamDeveloperKeepsProcessJobs() {
        REQUIRE_LOCAL_JOBS();
        Host developer;
        const auto cwd = QFileInfo(developer.directory.path()).canonicalFilePath();
        QVERIFY(developer.start(cwd, "owner-thread", teams::role::developer));
        const auto process =
            command(*developer.host, "session.task.start",
                    {{"client_request_id", "build"},
                     {"kind", "process"},
                     {"title", "Build"},
                     {"timeout_ms", 10000},
                     {"on_completion", "notify"},
                     {"execution_spec", QJsonObject{{"argv", task_commands::print("ok")},
                                                    {"cwd", cwd},
                                                    {"env_delta", QJsonObject{}}}}});
        QVERIFY2(process.value("ok").toBool(),
                 qPrintable(process.value("error_message").toString()));
    }

    void aForkNeedsTheOwnersProviderHistory() {
        Host fixture;
        const auto cwd = QFileInfo(fixture.directory.path()).canonicalFilePath();
        QVERIFY(fixture.start(cwd, {}));
        const auto refused =
            command(*fixture.host, "session.task.start",
                    agentJob("fork-request", {{"prompt", "Review it"}, {"context", "fork"}}));
        QCOMPARE(refused.value("error_code"), "nothing_to_fork");
        QVERIFY(!readAll(fixture.log).contains("fork:"));
    }

    void freshChildrenNestTwoLevelsDeep() {
        Host fixture;
        const auto cwd = QFileInfo(fixture.directory.path()).canonicalFilePath();
        QVERIFY(fixture.start(cwd, "owner-thread"));
        SessionHost& host = *fixture.host;
        // A child starts jobs while its own job runs: FakeCodex leaves a "hang" turn running.
        const auto first =
            taskId(command(host, "session.task.start", agentJob("first", {{"prompt", "hang"}})));
        QTRY_COMPARE_WITH_TIMEOUT(task(host, first).value("state"), "running", 8000);
        const auto child = childOf(host, first);
        QTRY_VERIFY_WITH_TIMEOUT(readAll(fixture.log).contains("turn:"), 6000);
        QCOMPARE(listed(host, child).value("spawned_by").toObject().value("context"), "fresh");
        QVERIFY(eventTypes(fixture.journal, child).contains("task.child_linked"));

        const auto second = command(host, "session.task.start",
                                    agentJob("second", {{"prompt", "Split it"}}), child);
        QVERIFY2(second.value("ok").toBool(), qPrintable(second.value("error_message").toString()));
        QTRY_COMPARE_WITH_TIMEOUT(task(host, taskId(second), child).value("state"), "completed",
                                  8000);
        const auto grandchild = task(host, taskId(second), child)
                                    .value("execution_identity")
                                    .toObject()
                                    .value("child_session_id")
                                    .toString();
        const auto origin = listed(host, grandchild).value("spawned_by").toObject();
        QCOMPARE(origin.value("session_id"), child);
        QCOMPARE(origin.value("depth").toInt(), 2);
        QCOMPARE(command(host, "session.task.start", agentJob("third", {{"prompt", "Again"}}),
                         grandchild)
                     .value("error_code"),
                 "agent_depth_exceeded");
        // The heartbeat's owners (ADR 0143 §6): one entry per agent child, and an engine that
        // starts on the same journal still has them.
        const auto owners = host.agentSpawnOwners();
        QCOMPARE(owners.value(child), QStringLiteral("owner"));
        QCOMPARE(owners.value(grandchild), child);
        QVERIFY(!owners.contains("owner"));
        fixture.host.reset();
        fixture.host = std::make_unique<SessionHost>(&fixture.journal, fixture.adapter.get());
        QCOMPARE(fixture.host->agentSpawnOwners(), owners);
    }

    void aCleanWorktreeIsRemovedWhenItsJobEnds() {
        Host fixture;
        const auto shop = repository(fixture.directory);
        QVERIFY(!shop.isEmpty());
        QVERIFY(fixture.start(shop, "owner-thread"));
        SessionHost& host = *fixture.host;
        const auto started =
            command(host, "session.task.start",
                    agentJob("isolated", {{"prompt", "Fix it"}, {"isolation", "worktree"}}));
        QVERIFY2(started.value("ok").toBool(),
                 qPrintable(started.value("error_message").toString()));
        const auto id = taskId(started);
        QTRY_COMPARE_WITH_TIMEOUT(task(host, id).value("state"), "completed", 10000);
        const auto child = childOf(host, id);
        const auto path = storedSession(fixture.journal, child).worktreePath;
        QVERIFY2(QFileInfo(path).fileName().startsWith("shop-agent-review-the-parser-"),
                 qPrintable(path));
        QVERIFY(readAll(fixture.log).contains("[FaifoCode worktree]"));
        // Nothing was changed or committed there: the checkout and its branch are gone.
        QVERIFY(!QFileInfo::exists(path));
        QString branches;
        QVERIFY(git(shop, {"branch", "--list", "agent/*"}, &branches));
        QVERIFY2(branches.isEmpty(), qPrintable(branches));
        QVERIFY(!task(host, id).value("result").toObject().contains("worktree"));
        // A later job cannot continue a child whose checkout is gone.
        QCOMPARE(command(host, "session.task.continue",
                         {{"client_request_id", "again"},
                          {"task_id", id},
                          {"prompt", "More"},
                          {"timeout_ms", 10000}})
                     .value("error_code"),
                 "child_unavailable");
    }

    void aWorktreeWithWorkIsKeptAndDescribed() {
        QTemporaryDir directory;
        const auto shop = repository(directory);
        QVERIFY(!shop.isEmpty());
        QCOMPARE(agent_worktree::slug("  Review the Parser!  "), "review-the-parser");
        QCOMPARE(agent_worktree::slug("!!!"), "job");
        const auto created =
            agent_worktree::create(shop, "Fix it", "0123abcd-0000-0000-0000-000000000000");
        QVERIFY2(created.error.isEmpty(), qPrintable(created.error));
        const auto worktree = created.worktree;
        const auto path = worktree.value("path").toString();
        QCOMPARE(worktree.value("branch"), "agent/fix-it-0123abcd");
        QCOMPARE(QFileInfo(path).fileName(), "shop-agent-fix-it-0123abcd");
        // The same job's checkout is not made twice.
        QVERIFY(!agent_worktree::create(shop, "Fix it", "0123abcd").error.isEmpty());

        QFile note(path + "/note.txt");
        QVERIFY(note.open(QIODevice::WriteOnly));
        note.write("work");
        note.close();
        const auto dirty = agent_worktree::settle(worktree);
        QVERIFY(!dirty.removed);
        QCOMPARE(dirty.kept.value("path"), path);
        QCOMPARE(dirty.kept.value("branch"), "agent/fix-it-0123abcd");
        QVERIFY(QFileInfo::exists(path));

        QVERIFY(git(path, {"add", "note.txt"}));
        QVERIFY(git(path, {"commit", "-q", "-m", "note"}));
        const auto committed = agent_worktree::settle(worktree);
        QVERIFY(!committed.removed);
        QString head;
        QVERIFY(git(path, {"rev-parse", "HEAD"}, &head));
        QCOMPARE(committed.kept.value("head_commit"), head);

        QVERIFY(git(path, {"reset", "-q", "--hard", worktree.value("base_commit").toString()}));
        QVERIFY(agent_worktree::settle(worktree).removed);
        QVERIFY(!QFileInfo::exists(path));
        QString branches;
        QVERIFY(git(shop, {"branch", "--list", "agent/*"}, &branches));
        QVERIFY(branches.isEmpty());
    }

    void theLedgerKeepsEachChildsFirstOrigin() {
        const auto name = QUuid::createUuid().toString();
        {
            auto db = QSqlDatabase::addDatabase("QSQLITE", name);
            db.setDatabaseName(":memory:");
            QVERIFY(db.open());
            BackgroundTaskLedger ledger(db);
            QString error;
            QVERIFY2(ledger.initialize(&error), qPrintable(error));
            QCOMPARE(ledger.agentOrigin("child", 1), std::optional<QJsonObject>(QJsonObject{}));
            const QJsonObject origin{{"session_id", "owner"},
                                     {"owner_generation", 1},
                                     {"task_id", "task"},
                                     {"context", "fork"},
                                     {"depth", 1}};
            QVERIFY(ledger.recordAgentOrigin("child", 1, origin));
            auto later = origin;
            later.insert("session_id", "someone-else");
            QVERIFY(ledger.recordAgentOrigin("child", 1, later));
            QCOMPARE(ledger.agentOrigin("child", 1)->value("session_id"), "owner");
            QCOMPARE(ledger.agentOrigin("child", 1)->value("context"), "fork");
            QCOMPARE(ledger.agentOrigins().value("child").value("child_generation").toInteger(), 1);
            QVERIFY(ledger.agentWorktree("child").isEmpty());
            QVERIFY(ledger.recordAgentWorktree("child", {{"path", "/work/shop-agent-x"}}));
            QCOMPARE(ledger.agentWorktree("child").value("path"), "/work/shop-agent-x");
            QVERIFY(ledger.forgetAgentWorktree("child"));
            QVERIFY(ledger.agentWorktree("child").isEmpty());
            QVERIFY(ledger.initialize(&error));
            QCOMPARE(ledger.agentOrigin("child", 1)->value("task_id"), "task");
        }
        QSqlDatabase::removeDatabase(name);
    }
};
QTEST_GUILESS_MAIN(ManagedTaskForkTest)
#include "ManagedTaskForkTest.moc"
