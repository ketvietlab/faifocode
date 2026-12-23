// ADR 0140: a team task's folders in the real session runtime: a turn that may write to its
// worktree may write to them, and their removal minds the conversations and jobs in them. Real
// Git checkouts and scripted providers; no provider is ever called.
#include "AgentTestFixture.h"
#include "LocalJobSupport.h"
#include "TestPaths.h"
#include "runtime/TaskPlaceFolders.h"
#include "storage/BackgroundTaskLedger.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>
#include <optional>

namespace faifocode::daemon {
namespace {
using agent_test::Fixture;
using agent_test::logText;
using agent_test::request;
using agent_test::text;
using teams::places::Outcome;

bool git(const QString& directory, const QStringList& arguments) {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start("git",
                  QStringList{"-c", "user.email=t@example.com", "-c", "user.name=T"} + arguments);
    if (process.waitForFinished(15000) && process.exitCode() == 0)
        return true;
    qWarning("%s", process.readAllStandardError().constData());
    return false;
}

QList<QJsonObject> logged(const QString& path, const QByteArray& prefix) {
    QList<QJsonObject> found;
    for (const QByteArray& line : logText(path).split('\n'))
        if (line.startsWith(prefix))
            found.append(QJsonDocument::fromJson(line.mid(prefix.size())).object());
    return found;
}

} // namespace

class TeamTaskPlacesHostTest final : public QObject {
    Q_OBJECT

    // The coordinator's view of the host, which only the host itself may take.
    static teams::TeamHostPort& port(Fixture& fixture) {
        return (teams::TeamHostPort&)*fixture.host; // NOLINT(google-readability-casting)
    }
    // Away from the fixture's journal: a folder that holds the daemon's own data never goes.
    std::unique_ptr<QTemporaryDir> work_;

    QString shop() const { return work_->filePath("shop"); }
    teams::places::Made make(Fixture& fixture) const {
        const QString repository = shop();
        if (!QDir().mkpath(repository) || !git(repository, {"init", "-q"}))
            return {};
        return port(fixture).makeTaskPlaces(repository, "abc234-team1-t1", {});
    }
    std::shared_ptr<std::optional<QList<Outcome>>> remove(Fixture& fixture,
                                                          const teams::places::Made& made) const {
        auto outcome = std::make_shared<std::optional<QList<Outcome>>>();
        teams::places::Request asked{.repository = shop(),
                                     .name = "abc234-team1-t1",
                                     .mergedHead = {},
                                     .inUse = {},
                                     .places = {}};
        asked.places.append({.id = "W-2",
                             .kind = "temp",
                             .path = made.path,
                             .identity = made.pathIdentity,
                             .marker = made.marker,
                             .trash = ".trash-test",
                             .resume = false,
                             .keepUntilMs = 0});
        port(fixture).askRemovePlaces(
            asked, [outcome](const QList<Outcome>& outcomes) { *outcome = outcomes; });
        return outcome;
    }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }
    void init() {
        FAIFOCODE_SKIP_ON_WINDOWS("FaifoCode makes no task folders there.");
        work_ = std::make_unique<QTemporaryDir>();
        QVERIFY(work_->isValid());
    }
    void cleanup() { work_.reset(); }

    void aTurnMayWriteToItsTasksFolders_data() {
        QTest::addColumn<QString>("provider");
        QTest::addColumn<QString>("policy");
        QTest::newRow("Codex that asks") << "codex" << "";
        QTest::newRow("Codex with full access") << "codex" << "full";
        QTest::newRow("Claude that asks") << "claude" << "";
    }
    void aTurnMayWriteToItsTasksFolders() {
        QFETCH(QString, provider);
        QFETCH(QString, policy);
        Fixture fixture;
        QVERIFY(fixture.open(true));
        const QString repository = shop();
        QVERIFY(QDir().mkpath(repository));
        QVERIFY(git(repository, {"init", "-q", "-b", "integration"}));
        QVERIFY(git(repository, {"commit", "-q", "--allow-empty", "-m", "start"}));
        QJsonObject payload{
            {"repository", repository},
            {"name", "Shop"},
            {"integration_branch", "integration"},
            {"plan", QJsonObject{{"leader", QJsonObject{{"provider", "claude"}}},
                                 {"developers", QJsonObject{{"count", 1}, {"provider", provider}}},
                                 {"reviewer", QJsonObject{{"provider", "claude"}}}}}};
        if (!policy.isEmpty()) {
            payload.insert("execution_policy", policy);
            payload.insert("risk_acknowledged", true);
        }
        const QJsonObject created =
            fixture.host->handleCommand(request("team.create", payload), "desktop-test");
        const QJsonArray members = created.value("team").toObject().value("members").toArray();
        QVERIFY2(members.size() == 3, qPrintable(text(created)));
        const QString leader = members.at(0).toObject().value("session_id").toString();
        const QString developer = members.at(1).toObject().value("session_id").toString();
        const QJsonObject task =
            fixture.agents(leader, "agents.team_task_create", {{"title", "Cart"}});
        QVERIFY2(task.value("ok").toBool(), qPrintable(text(task)));
        const QJsonObject assigned =
            fixture.agents(leader, "agents.team_task_assign",
                           {{"task_id", "T-1"}, {"owner", fixture.number(developer)}});
        QVERIFY2(assigned.value("ok").toBool(), qPrintable(text(assigned)));
        // Nothing is handed out before the user starts the first plan.
        const QJsonObject team{{"team_id", created.value("team").toObject().value("id")}};
        const QJsonObject planned =
            fixture.host->handleCommand(request("team.get", team), "desktop-test");
        QJsonObject answer = team;
        for (const QJsonValue& value :
             planned.value("team").toObject().value("decisions").toArray())
            if (value.toObject().value("kind").toString() == "first_plan")
                answer.insert("decision_id", value.toObject().value("id"));
        answer.insert("choice", "Start");
        const QJsonObject started =
            fixture.host->handleCommand(request("team.decision.answer", answer), "desktop-test");
        QVERIFY2(started.value("ok").toBool(), qPrintable(text(started)));

        const QDir all(QFileInfo(work_->filePath(".faifocode-tasks")).canonicalFilePath());
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(developer, "turn.completed") >= 1, 20000);
        const QStringList names = all.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        QCOMPARE(names.size(), 2);
        QVERIFY2(names.first().endsWith("-t1"), qPrintable(names.first()));
        const QJsonArray folders{all.filePath(names.first()), all.filePath(names.last())};
        if (provider == "codex") {
            const QJsonObject sandbox = logged(fixture.codexLog, "turn-start:")
                                            .constLast()
                                            .value("sandboxPolicy")
                                            .toObject();
            QCOMPARE(sandbox.value("type").toString(), policy == "full"
                                                           ? QStringLiteral("dangerFullAccess")
                                                           : QStringLiteral("workspaceWrite"));
            // With full access there is nothing to add.
            QCOMPARE(sandbox.value("writableRoots").toArray(),
                     policy == "full" ? QJsonArray{} : folders);
            return;
        }
        int found = 0;
        for (const QJsonObject& setup : logged(fixture.claudeLog, "setup:"))
            if (setup.value("prompt").toString().contains("Temporary folder: ")) {
                QCOMPARE(setup.value("readableDirectories").toArray(), folders);
                ++found;
            }
        QVERIFY(found > 0);
    }

    void aRunningConversationKeepsTheFolder() {
        Fixture fixture;
        QVERIFY(fixture.open(true));
        const auto made = make(fixture);
        QCOMPARE(made.error, QString());
        const QString inside = made.path + "/clone";
        QVERIFY(QDir().mkpath(inside));
        QVERIFY(!fixture.start("codex", "hang", {}, inside).isEmpty());
        const auto outcome = remove(fixture, made);
        QTRY_VERIFY_WITH_TIMEOUT(outcome->has_value(), 20000);
        QCOMPARE((*outcome)->size(), 1);
        QVERIFY(!(*outcome)->first().removed);
        QVERIFY2((*outcome)->first().reason.contains("is running a turn"),
                 qPrintable((*outcome)->first().reason));
        QVERIFY(QFileInfo(inside).isDir());
    }

    void aManagedJobKeepsTheFolder() {
        Fixture fixture;
        QVERIFY(fixture.open(true));
        const auto made = make(fixture);
        QCOMPARE(made.error, QString());
        StoredSession owner;
        owner.id = "job-owner";
        owner.worktreePath = shop();
        owner.adapter = "claude";
        owner.state = "ready";
        QVERIFY(fixture.journal->upsertSession(owner));
        auto ledger = fixture.journal->backgroundTasks();
        const auto job = ledger.create({.owner = {owner.id, 1, {}},
                                        .clientRequestId = "fixture-job",
                                        .kind = "process",
                                        .title = "Fixture job",
                                        .specFingerprint = "fixture-job",
                                        .timeoutMs = 10000,
                                        .executionMetadata = {{"cwd", made.path}}});
        QVERIFY2(job.value("ok").toBool(), qPrintable(job.value("error_message").toString()));
        const auto outcome = remove(fixture, made);
        QTRY_VERIFY_WITH_TIMEOUT(outcome->has_value(), 20000);
        QVERIFY(!(*outcome)->first().removed);
        QVERIFY2((*outcome)->first().reason.contains("Fixture job"),
                 qPrintable((*outcome)->first().reason));
        QVERIFY(QFileInfo(made.path).isDir());
    }

    // An idle provider process the daemon started is closed, and the folder goes.
    void anIdleConversationDoesNotKeepTheFolder() {
        Fixture fixture;
        QVERIFY(fixture.open(true));
        const auto made = make(fixture);
        QCOMPARE(made.error, QString());
        const QString inside = made.path + "/clone";
        QVERIFY(QDir().mkpath(inside));
        const QString id = fixture.start("codex", "leave-helper", {}, inside);
        QVERIFY(!id.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(id, "turn.completed") > 0, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(fixture.codex->isIdle(), 5000);
        const auto outcome = remove(fixture, made);
        QTRY_VERIFY_WITH_TIMEOUT(outcome->has_value(), 30000);
        QVERIFY2((*outcome)->first().removed, qPrintable((*outcome)->first().reason));
        QVERIFY(!QFileInfo::exists(made.path));
    }

    // What Git says of checkouts merged long ago is read off the event loop.
    void checkoutsAreReadOffTheEventLoop() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repository = shop();
        const QString worktree = work_->filePath("topic");
        QVERIFY(QDir().mkpath(repository));
        QVERIFY(git(repository, {"init", "-q", "-b", "integration"}));
        QVERIFY(git(repository, {"commit", "-q", "--allow-empty", "-m", "start"}));
        QVERIFY(git(repository, {"remote", "add", "origin", "https://github.com/o/r.git"}));
        QVERIFY(git(repository, {"worktree", "add", "-q", "-b", "topic", worktree}));
        teams::Team team;
        team.repository = repository;
        team.integrationBranch = "integration";
        teams::Task task;
        task.id = "T-1";
        task.branch = "topic";
        task.worktree = worktree;
        teams::Task gone = task;
        gone.id = "T-2";
        gone.branch = "gone";
        gone.worktree = work_->filePath("gone");
        std::optional<QHash<QString, teams::CheckoutFacts>> facts;
        port(fixture).askCheckouts(
            team, {task, gone},
            [&](const QHash<QString, teams::CheckoutFacts>& answer) { facts = answer; });
        QVERIFY(!facts.has_value());
        QTRY_VERIFY_WITH_TIMEOUT(facts.has_value(), 20000);
        QCOMPARE(facts->size(), 2);
        const teams::CheckoutFacts read = facts->value("T-1");
        QVERIFY(!read.repositoryId.isEmpty() && !read.head.isEmpty() && !read.identity.isEmpty());
        QCOMPARE(read.repositoryId, port(fixture).completionRepository(team, task).value_or(""));
        QCOMPARE(read.head, port(fixture).taskCommit(team, task));
        QCOMPARE(read.identity, port(fixture).cleanupWorktreeIdentity(worktree));
        QCOMPARE(facts->value("T-2").head, QString());
        QCOMPARE(facts->value("T-2").identity, QString());
    }

    void freeSpaceIsAnsweredForEachDiskOnce() {
        Fixture fixture;
        QVERIFY(fixture.open());
        std::optional<QMap<QString, qint64>> space;
        port(fixture).askFreeSpace(
            {fixture.directory.path(), fixture.directory.filePath("not/there"), {}}, false,
            [&](const QMap<QString, qint64>& free) { space = free; });
        QTRY_VERIFY_WITH_TIMEOUT(space.has_value(), 10000);
        QCOMPARE(space->size(), 1);
        QVERIFY(space->first() > 0);
    }
};

} // namespace faifocode::daemon

QTEST_GUILESS_MAIN(faifocode::daemon::TeamTaskPlacesHostTest)
#include "TeamTaskPlacesHostTest.moc"
