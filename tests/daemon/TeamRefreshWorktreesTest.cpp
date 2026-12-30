// teams.refresh_worktrees/1: a refresh that first removes the worktrees the user ticked,
// against a SessionHost with the scripted fake providers and real Git in a temporary
// repository. No real provider is started.
#include "AgentTestFixture.h"
#include "teams/Team.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QStandardPaths>
#include <QTest>

using namespace agent_test;

namespace {

bool git(const QString& directory, const QStringList& arguments) {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start("git",
                  QStringList{"-c", "user.email=t@example.com", "-c", "user.name=T"} + arguments);
    return process.waitForFinished(15000) && process.exitCode() == 0;
}

} // namespace

class TeamRefreshWorktreesTest final : public QObject {
    Q_OBJECT

  private:
    std::unique_ptr<Fixture> fixture_;
    QString repository_;
    QString teamId_;
    QString leader_;
    QStringList developers_;

    QJsonObject command(const QString& type, const QJsonObject& payload) {
        return fixture_->host->handleCommand(request(type, payload), "desktop-test");
    }
    QJsonObject team() {
        return command("team.get", {{"team_id", teamId_}}).value("team").toObject();
    }
    bool refreshAvailable() {
        // An idle session can still have an automatic team message queued for delivery.
        return command("team.get", {{"team_id", teamId_}}).value("refresh")["available"].toBool();
    }
    qint64 revision() { return team().value("revision").toInteger(); }
    QStringList taskIds() {
        QStringList ids;
        for (const QJsonValue& row : team().value("tasks").toArray())
            ids.append(row.toObject().value("id").toString());
        return ids;
    }
    int rounds() {
        return command("team.rounds.list", {{"team_id", teamId_}}).value("rounds").toArray().size();
    }
    // Assigns a new task to a developer, starts it and, unless it stays open, ends it by hand.
    // The task's worktree, or empty.
    QString taskWorktree(const int developer, const QString& task, const bool finished) {
        const QString lane = developer == 0 ? "Web" : "Api";
        const QString session = developers_.at(developer);
        const auto ok = [](const QJsonObject& answer) { return answer.value("ok").toBool(); };
        if (!ok(fixture_->agents(leader_, "agents.team_task_create",
                                 {{"title", task + " work"},
                                  {"lane", lane},
                                  {"description", "Work of this lane."},
                                  {"criteria", QJsonArray{"It works"}}})) ||
            !ok(fixture_->agents(
                leader_, "agents.team_task_assign",
                {{"task_id", task}, {"owner", "#" + fixture_->number(session)}})) ||
            !ok(fixture_->agents(session, "agents.team_task_update",
                                 {{"task_id", task}, {"state", "in_progress"}})))
            return {};
        if (finished && !ok(command("team.task.move", {{"team_id", teamId_},
                                                       {"task_id", task},
                                                       {"state", "done"},
                                                       {"user_override", true},
                                                       {"note", "Done by hand."}})))
            return {};
        if (!QTest::qWaitFor([this] { return !fixture_->host->hasActiveSessions(); }, 15000))
            return {};
        for (const QJsonValue& row : team().value("tasks").toArray())
            if (row.toObject().value("id").toString() == task)
                return QFileInfo(row.toObject().value("worktree").toString()).canonicalFilePath();
        return {};
    }
    QString temporaryFolder(const QString& task) {
        for (const QJsonValue& row : team().value("tasks").toArray()) {
            if (row.toObject().value("id").toString() != task)
                continue;
            for (const QJsonValue& value : row.toObject().value("workplaces").toArray()) {
                const QJsonObject place = value.toObject();
                const QString path = QDir::fromNativeSeparators(place.value("path").toString());
                if (place.value("kind") == "temp" && place.value("machine") == "local" &&
                    QDir::isAbsolutePath(path) && path.contains("/.faifocode-tasks/"))
                    return path;
            }
        }
        return {};
    }
    // team.worktrees.list as the refresh dialog asks it, by path.
    QHash<QString, QJsonObject> listed() {
        QJsonObject reply;
        fixture_->host->handleCommandDeferred(
            request("team.worktrees.list", {{"team_id", teamId_}, {"purpose", "refresh"}}),
            "desktop-test", [&reply](const QJsonObject& result) { reply = result; });
        QHash<QString, QJsonObject> rows;
        if (!QTest::qWaitFor([&] { return !reply.isEmpty(); }, 15000))
            return rows;
        for (const QJsonValue& value : reply.value("worktrees").toArray())
            rows.insert(value.toObject().value("path").toString(), value.toObject());
        return rows;
    }
    static QJsonObject shared() {
        QFile file(QStringLiteral(FAIFOCODE_TEST_FIXTURES "/team-refresh-v1.json"));
        if (!file.open(QIODevice::ReadOnly))
            return {};
        return QJsonDocument::fromJson(file.readAll())
            .object()
            .value("localRefreshWorktrees")
            .toObject();
    }
    static QJsonObject choice(const QHash<QString, QJsonObject>& rows, const QString& path) {
        return {{"path", path}, {"mark", rows.value(path).value("mark")}};
    }
    QJsonObject refreshRequest(const QJsonArray& worktrees, const qint64 seen = -1) {
        return request("team.refresh", {{"team_id", teamId_},
                                        {"expected_revision", seen < 0 ? revision() : seen},
                                        {"worktrees", worktrees}});
    }
    void send(const QJsonObject& message, QJsonObject& reply) {
        fixture_->host->handleCommandDeferred(
            message, "desktop-test", [&reply](const QJsonObject& result) { reply = result; });
    }
    static QString reasonFor(const QJsonObject& reply, const QString& path) {
        for (const QJsonValue& value : reply.value("worktrees").toObject().value("kept").toArray())
            if (value.toObject().value("path").toString() == path)
                return value.toObject().value("reason").toString();
        return {};
    }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void init() {
        fixture_ = std::make_unique<Fixture>();
        developers_.clear();
        QVERIFY(fixture_->open());
        // A folder of its own, since task worktrees are made beside it.
        repository_ = fixture_->directory.filePath("repository");
        const QString remote = fixture_->directory.filePath("remote.git");
        QVERIFY(QDir().mkpath(repository_));
        QVERIFY(git(repository_, {"init", "-q", "-b", "integration"}));
        QVERIFY(git(repository_, {"commit", "--allow-empty", "-qm", "Initial"}));
        QVERIFY(git(repository_, {"init", "-q", "--bare", remote}));
        QVERIFY(git(repository_, {"remote", "add", "origin", remote}));
        QVERIFY(git(repository_, {"push", "-q", "origin", "integration"}));
        repository_ = QFileInfo(repository_).canonicalFilePath();
        const QJsonObject claude{{"provider", "claude"}, {"model", "sonnet"}};
        QJsonObject developers = claude;
        developers.insert("count", 2);
        developers.insert("members",
                          QJsonArray{QJsonObject{{"lane", "Web"}}, QJsonObject{{"lane", "Api"}}});
        const QJsonObject made = command(
            "team.create",
            {{"repository", repository_},
             {"name", "Checkout"},
             {"goal", "Ship the checkout"},
             {"integration_branch", "integration"},
             {"merge_policy", "leader"},
             {"plan",
              QJsonObject{{"leader", claude}, {"developers", developers}, {"reviewer", claude}}}});
        QVERIFY2(made.value("ok").toBool(), qPrintable(text(made)));
        const QJsonObject created = made.value("team").toObject();
        teamId_ = created.value("id").toString();
        for (const QJsonValue& value : created.value("members").toArray()) {
            const QJsonObject member = value.toObject();
            if (member.value("role") == "leader")
                leader_ = member.value("session_id").toString();
            else if (member.value("role") == "developer")
                developers_.append(member.value("session_id").toString());
        }
        QTRY_VERIFY_WITH_TIMEOUT(fixture_->count(leader_, "turn.completed") >= 1, 8000);
        QTRY_VERIFY_WITH_TIMEOUT(!fixture_->host->hasActiveSessions(), 8000);
    }

    void cleanup() { fixture_.reset(); }

    void tickedWorktreesOfDoneWorkGoAndTheirTasksAreArchived() {
        const QString done = taskWorktree(0, "T-1", true);
        const QString open = taskWorktree(1, "T-2", false);
        QVERIFY(!done.isEmpty() && !open.isEmpty());
#ifdef Q_OS_WIN
        // The daemon provisions task folders only on Unix. Report a fixture folder on Windows.
        const QString temp = fixture_->directory.filePath(".faifocode-tasks/T-1");
        QVERIFY(QDir().mkpath(temp));
        const auto reported = fixture_->agents(
            developers_.at(0), "agents.team_task_places",
            {{"task_id", "T-1"},
             {"places", QJsonArray{QJsonObject{{"path", temp}, {"kind", "temp"}}}}});
        QVERIFY2(reported.value("ok").toBool(), qPrintable(text(reported)));
#endif
        // An unfinished task can stay on the board after a refresh.
        QVERIFY(fixture_
                    ->agents(developers_.at(1), "agents.team_task_update",
                             {{"task_id", "T-2"}, {"state", "blocked"}, {"question", "Which?"}})
                    .value("ok")
                    .toBool());
        const QString taskTemp = temporaryFolder("T-1");
        QVERIFY(QFileInfo(taskTemp).isDir());
        QCOMPARE(listed().value(done).value("frees_task_ids"), QJsonValue(QJsonArray{}));
        QVERIFY(QDir(taskTemp).removeRecursively());
        const auto rows = listed();
        QCOMPARE(rows.value(done).value("blocked").toString(), QString{});
        QCOMPARE(rows.value(done).value("frees_task_ids").toArray(), QJsonArray{"T-1"});
        QVERIFY2(rows.value(open).value("blocked").toString().contains("not done"),
                 qPrintable(text(rows.value(open))));
        const QString branch = rows.value(done).value("branch").toString();
        // The shared JSON names the fields a client reads.
        QCOMPARE(rows.value(done).keys(),
                 shared().value("list").toObject().value("row").toObject().keys());

        QTRY_VERIFY_WITH_TIMEOUT(refreshAvailable(), 15000);
        const QJsonObject message =
            refreshRequest({choice(rows, done), choice(rows, open),
                            QJsonObject{{"path", repository_}, {"mark", "forged"}}});
        QJsonObject reply;
        QJsonObject again;
        send(message, reply);
        // While the worktrees go, the team takes nothing else.
        if (reply.isEmpty()) {
            QCOMPARE(
                command("team.refresh", {{"team_id", teamId_}, {"expected_revision", revision()}})
                    .value("error_code")
                    .toString(),
                QStringLiteral("team_busy"));
            send(message, again);
        }
        QTRY_VERIFY_WITH_TIMEOUT(!reply.isEmpty(), 20000);
        QVERIFY2(reply.value("ok").toBool(), qPrintable(text(reply)));
        QCOMPARE(reply.value("worktrees").toObject().value("removed").toArray(), QJsonArray{done});
        QCOMPARE(reply.value("worktrees").toObject().value("kept").toArray().size(), 2);
        QVERIFY(!reasonFor(reply, open).isEmpty());
        QCOMPARE(reply.value("worktrees").toObject().keys(),
                 shared().value("refresh").toObject().value("resultWorktrees").toObject().keys());
        QCOMPARE(reply.value("archived_tasks").toInt(), 1);
        QVERIFY(!QFileInfo::exists(done));
        QVERIFY(QDir(open).exists());
        QVERIFY(QDir(repository_).exists());
        QVERIFY(git(repository_, {"rev-parse", "--verify", "refs/heads/" + branch}));
        QCOMPARE(taskIds(), QStringList{"T-2"});
        if (!again.isEmpty())
            QCOMPARE(again, reply);
        // Delivered again after it is done: the same answer, and one round.
        QJsonObject repeated;
        send(message, repeated);
        QTRY_VERIFY(!repeated.isEmpty());
        QCOMPARE(repeated.value("round"), reply.value("round"));
        QCOMPARE(rounds(), 1);
    }

    void aRefusedRefreshRemovesNothing() {
        const QString done = taskWorktree(0, "T-1", true);
        QVERIFY(!done.isEmpty());
        const auto rows = listed();
        const QJsonArray ticked{choice(rows, done)};
        const auto refused = [this](const QJsonObject& message) {
            QJsonObject reply;
            send(message, reply);
            if (!QTest::qWaitFor([&] { return !reply.isEmpty(); }, 15000))
                return QStringLiteral("no answer");
            return reply.value("error_code").toString();
        };
        QCOMPARE(refused(refreshRequest(ticked, 0)), QStringLiteral("stale_team"));
        QCOMPARE(refused(refreshRequest({QJsonObject{{"path", done}}})),
                 QStringLiteral("invalid_payload"));
        // A task somebody is working on.
        QVERIFY(!taskWorktree(1, "T-2", false).isEmpty());
        QCOMPARE(refused(refreshRequest(ticked)), QStringLiteral("team_busy"));
        QVERIFY(QDir(done).exists());
        QCOMPARE(rounds(), 0);
        // Sent without the run that removes them, the choice is refused rather than dropped.
        QCOMPARE(command("team.refresh", {{"team_id", teamId_},
                                          {"expected_revision", revision()},
                                          {"worktrees", ticked}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("invalid_payload"));
    }

    void aWorktreeThatChangedSinceItWasSeenStaysWithItsTask() {
        const QString done = taskWorktree(0, "T-1", true);
        QVERIFY(!done.isEmpty());
        const auto rows = listed();
        QVERIFY(!rows.value(done).value("mark").toString().isEmpty());
        QFile file(QDir(done).filePath("late.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write("work") == 4);
        file.close();
        QTRY_VERIFY_WITH_TIMEOUT(refreshAvailable(), 15000);
        QJsonObject reply;
        send(refreshRequest({choice(rows, done)}), reply);
        QTRY_VERIFY_WITH_TIMEOUT(!reply.isEmpty(), 20000);
        QVERIFY2(reply.value("ok").toBool(), qPrintable(text(reply)));
        QCOMPARE(reasonFor(reply, done), QStringLiteral("It changed after you opened the dialog."));
        QVERIFY(QFileInfo::exists(file.fileName()));
        QCOMPARE(taskIds(), QStringList{"T-1"});
        QCOMPARE(rounds(), 1);
        // The team works again.
        QVERIFY(command("team.refresh", {{"team_id", teamId_}, {"expected_revision", revision()}})
                    .value("ok")
                    .toBool());
    }
};

QTEST_GUILESS_MAIN(TeamRefreshWorktreesTest)
#include "TeamRefreshWorktreesTest.moc"
