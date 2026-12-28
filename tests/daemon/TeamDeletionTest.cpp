// T-69: team.delete with delete_conversations stops the members' work and deletes their
// conversations with the team, against a SessionHost with the scripted fake providers. No real
// provider is started.
#include "AgentTestFixture.h"
#include "teams/Team.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>

using namespace agent_test;

namespace {

struct Members {
    QString teamId;
    QString leader;
    QStringList developers;
    QString reviewer;
    [[nodiscard]] QStringList all() const {
        return QStringList{leader} + developers + QStringList{reviewer};
    }
};

bool git(const QString& directory, const QStringList& arguments) {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start("git",
                  QStringList{"-c", "user.email=t@example.com", "-c", "user.name=T"} + arguments);
    return process.waitForFinished(15000) && process.exitCode() == 0;
}

} // namespace

class TeamDeletionTest final : public QObject {
    Q_OBJECT

  private:
    QJsonObject command(Fixture& fixture, const QString& type, const QJsonObject& payload) {
        return fixture.host->handleCommand(request(type, payload), "desktop-test");
    }

    // team.delete as the desktop sends it; `reply` stays empty until the engine answers.
    void remove(Fixture& fixture, const Members& team, QJsonObject& reply,
                const bool conversations = true) {
        QJsonObject payload{{"team_id", team.teamId}};
        if (conversations)
            payload.insert("delete_conversations", true);
        fixture.host->handleCommandDeferred(
            request("team.delete", payload), "desktop-test",
            [&reply](const QJsonObject& result) { reply = result; });
    }

    Members create(Fixture& fixture, const QString& repository = {}) {
        const QJsonObject claude{{"provider", "claude"}, {"model", "sonnet"}};
        QJsonObject developers = claude;
        developers.insert("count", 2);
        developers.insert("members",
                          QJsonArray{QJsonObject{{"lane", "Web"}}, QJsonObject{{"lane", "Api"}}});
        const QJsonObject made = command(
            fixture, "team.create",
            {{"repository", repository.isEmpty() ? fixture.directory.path() : repository},
             {"name", "Checkout"},
             {"goal", "Ship the checkout"},
             {"integration_branch", "integration"},
             {"merge_policy", "leader"},
             {"plan",
              QJsonObject{{"leader", claude}, {"developers", developers}, {"reviewer", claude}}}});
        const QJsonObject team = made.value("team").toObject();
        Members members{.teamId = team.value("id").toString()};
        for (const QJsonValue& value : team.value("members").toArray()) {
            const QJsonObject member = value.toObject();
            const QString session = member.value("session_id").toString();
            const QString role = member.value("role").toString();
            if (role == "leader")
                members.leader = session;
            else if (role == "reviewer")
                members.reviewer = session;
            else
                members.developers.append(session);
        }
        return members;
    }

    // The leader's first turn, which creating the team starts, is over.
    bool settled(Fixture& fixture, const Members& team) {
        return QTest::qWaitFor([&] { return fixture.count(team.leader, "turn.completed") >= 1; },
                               5000);
    }

    bool turn(Fixture& fixture, const QString& session, const QString& prompt,
              const QString& until = QStringLiteral("turn.started")) {
        const int before = fixture.count(session, until);
        if (fixture.start("claude", prompt, session).isEmpty())
            return false;
        return QTest::qWaitFor([&] { return fixture.count(session, until) > before; }, 5000);
    }

    QStringList listed(Fixture& fixture) {
        QStringList ids;
        for (const QJsonValue& value :
             command(fixture, "session.list", {}).value("sessions").toArray())
            ids.append(value.toObject().value("session_id").toString());
        return ids;
    }

    bool teamExists(Fixture& fixture, const Members& team) {
        return command(fixture, "team.get", {{"team_id", team.teamId}}).value("ok").toBool();
    }

    static void refuseInterrupts(Fixture& fixture) {
        QFile flag(fixture.claudeLog + ".refuse-interrupt");
        QVERIFY(flag.open(QIODevice::WriteOnly));
    }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void runningMembersAreStoppedAndDeletedWithTheTeam() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Members team = create(fixture);
        QVERIFY(settled(fixture, team));
        QCOMPARE(team.all().size(), 4);
        const QString outsider = fixture.start("claude", "hang");
        QVERIFY(!outsider.isEmpty());
        for (const QString& session : {team.leader, team.developers.first(), team.reviewer})
            QVERIFY(turn(fixture, session, "hang"));
        QSignalSpy events(fixture.host.get(), &SessionHost::teamEvent);

        QJsonObject reply;
        remove(fixture, team, reply);
        QTRY_VERIFY(!reply.isEmpty());

        QVERIFY2(reply.value("ok").toBool(), qPrintable(text(reply)));
        const QJsonObject conversations = reply.value("conversations").toObject();
        QCOMPARE(conversations.value("deleted").toArray().size(), 4);
        QCOMPARE(conversations.value("kept").toArray().size(), 0);
        QVERIFY(!teamExists(fixture, team));
        QCOMPARE(listed(fixture), QStringList{outsider});
        // Each is tombstoned at once; its history is purged behind it (ADR 0093).
        for (const QString& session : team.all())
            QVERIFY(!fixture.journal->sessionTombstone(session, 1).sessionId.isEmpty());
        QVERIFY(!logText(fixture.claudeLog).contains("interrupt:" + outsider.toUtf8()));
        QVERIFY(fixture.journal->pendingTeamConversationDeletions().isEmpty());
        for (const QList<QVariant>& event : events)
            QCOMPARE(
                event.at(1).toJsonObject().value("team").toObject().value("open_decisions").toInt(),
                0);
    }

    void membersThatWaitOrRunBackgroundWorkAreDeleted() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Members team = create(fixture);
        QVERIFY(settled(fixture, team));
        QVERIFY(turn(fixture, team.developers.first(), "needs-approval", "approval.requested"));
        QVERIFY(turn(fixture, team.developers.last(), "background", "turn.completed"));

        QJsonObject reply;
        remove(fixture, team, reply);
        QTRY_VERIFY(!reply.isEmpty());

        QVERIFY2(reply.value("ok").toBool(), qPrintable(text(reply)));
        QCOMPARE(reply.value("conversations").toObject().value("kept").toArray().size(), 0);
        QVERIFY(listed(fixture).isEmpty());
        QVERIFY(logText(fixture.claudeLog).contains("task-stop:t1"));
    }

    // A stop the provider refuses: the team does not hang, and says which conversation stayed.
    // Meanwhile nothing starts in it and nothing changes it.
    void aConversationThatDoesNotStopIsKeptAndNamed() {
        Fixture fixture;
        QVERIFY(fixture.open());
        fixture.host->setTeamDeletionTimeout(500);
        const Members team = create(fixture);
        QVERIFY(settled(fixture, team));
        const QString developer = team.developers.first();
        QVERIFY(turn(fixture, developer, "hang"));
        refuseInterrupts(fixture);

        QJsonObject reply;
        remove(fixture, team, reply);
        QVERIFY(reply.isEmpty());
        QCOMPARE(command(fixture, "team.member.remove",
                         {{"team_id", team.teamId}, {"session_id", developer}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("team_deleting"));
        QCOMPARE(command(fixture, "team.delete", {{"team_id", team.teamId}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("team_deleting"));
        QCOMPARE(fixture.agents(team.leader, "agents.team_get").value("error_code").toString(),
                 QStringLiteral("team_deleting"));
        QCOMPARE(fixture.host
                     ->handleCommand(
                         request("session.start_turn",
                                 {{"worktree_path", fixture.directory.path()}, {"prompt", "hello"}},
                                 team.reviewer, 1),
                         "desktop-test")
                     .value("error_code")
                     .toString(),
                 QStringLiteral("session_deleting"));
        QTRY_VERIFY(!reply.isEmpty());

        QVERIFY2(reply.value("ok").toBool(), qPrintable(text(reply)));
        const QJsonObject conversations = reply.value("conversations").toObject();
        QCOMPARE(conversations.value("deleted").toArray().size(), 3);
        const QJsonArray kept = conversations.value("kept").toArray();
        QCOMPARE(kept.size(), 1);
        QCOMPARE(kept.first().toObject().value("session_id").toString(), developer);
        QVERIFY(kept.first().toObject().value("reason").toString().contains("did not stop"));
        QVERIFY(!teamExists(fixture, team));
        QCOMPARE(listed(fixture), QStringList{developer});
    }

    // Its task's worktree stays under a member that did not stop; the others' work goes.
    void theWorktreeOfAConversationThatDoesNotStopIsKept() {
        Fixture fixture;
        QVERIFY(fixture.open());
        fixture.host->setTeamDeletionTimeout(500);
        // Task worktrees are made beside the repository, so it has a folder of its own here.
        const QString repository = fixture.directory.filePath("repository");
        const QString remote = fixture.directory.filePath("remote.git");
        QVERIFY(QDir().mkpath(repository));
        QVERIFY(git(repository, {"init", "-q", "-b", "integration"}));
        QVERIFY(git(repository, {"commit", "--allow-empty", "-qm", "Initial"}));
        QVERIFY(git(repository, {"init", "-q", "--bare", remote}));
        QVERIFY(git(repository, {"remote", "add", "origin", remote}));
        QVERIFY(git(repository, {"push", "-q", "origin", "integration"}));
        const Members team = create(fixture, repository);
        QVERIFY(settled(fixture, team));

        QStringList worktrees;
        const QList<QPair<QString, QString>> assigned{{"T-1", "Web"}, {"T-2", "Api"}};
        for (qsizetype index = 0; index < assigned.size(); ++index) {
            const auto& [task, lane] = assigned.at(index);
            const QString developer = team.developers.at(index);
            QVERIFY(fixture
                        .agents(team.leader, "agents.team_task_create",
                                {{"title", lane + " work"},
                                 {"lane", lane},
                                 {"description", "Work of this lane."},
                                 {"criteria", QJsonArray{"It works"}}})
                        .value("ok")
                        .toBool());
            const QJsonObject given =
                fixture.agents(team.leader, "agents.team_task_assign",
                               {{"task_id", task}, {"owner", "#" + fixture.number(developer)}});
            QVERIFY2(given.value("ok").toBool(), qPrintable(text(given)));
            const QJsonObject started =
                fixture.agents(developer, "agents.team_task_update",
                               {{"task_id", task}, {"state", "in_progress"}});
            QVERIFY2(started.value("ok").toBool(), qPrintable(text(started)));
            const QJsonObject done = command(fixture, "team.task.move",
                                             {{"team_id", team.teamId},
                                              {"task_id", task},
                                              {"state", "done"},
                                              {"user_override", true},
                                              {"note", "Done by hand."}});
            QVERIFY2(done.value("ok").toBool(), qPrintable(text(done)));
            const QJsonObject read = command(fixture, "team.get", {{"team_id", team.teamId}});
            for (const QJsonValue& row : read.value("team").toObject().value("tasks").toArray())
                if (row.toObject().value("id").toString() == task)
                    worktrees.append(row.toObject().value("worktree").toString());
        }
        QCOMPARE(worktrees.size(), 2);
        QVERIFY(QDir(worktrees.first()).exists());
        QVERIFY(QDir(worktrees.last()).exists());
        // What the assignments started is over before one of them is made to hang.
        const QString stuck = team.developers.first();
        QTRY_VERIFY(!fixture.host->hasActiveSessions());
        // The member's conversation stays in the repository; its task's worktree is its by
        // ownership.
        QCOMPARE(fixture.start("claude", "hang", stuck, QFileInfo(repository).canonicalFilePath()),
                 stuck);
        QTRY_VERIFY(fixture.host->hasActiveSessions());
        refuseInterrupts(fixture);

        QJsonObject reply;
        fixture.host->handleCommandDeferred(
            request("team.delete", {{"team_id", team.teamId},
                                    {"delete_conversations", true},
                                    {"remove_worktrees", true}}),
            "desktop-test", [&reply](const QJsonObject& result) { reply = result; });
        QTRY_VERIFY_WITH_TIMEOUT(!reply.isEmpty(), 15000);

        QVERIFY2(reply.value("ok").toBool(), qPrintable(text(reply)));
        const QJsonObject removal = reply.value("worktrees").toObject();
        const QJsonArray kept = removal.value("kept").toArray();
        QVERIFY2(kept.size() == 1, qPrintable(text(reply)));
        QVERIFY(kept.first().toObject().value("reason").toString().contains("did not stop"));
        QCOMPARE(removal.value("removed").toArray().size(), 1);
        QVERIFY(QDir(worktrees.first()).exists());
        QVERIFY(!QDir(worktrees.last()).exists());
        QCOMPARE(listed(fixture), QStringList{stuck});
    }

    void withoutTheOptionTheConversationsStayAndKeepRunning() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Members team = create(fixture);
        QVERIFY(settled(fixture, team));
        QVERIFY(turn(fixture, team.developers.first(), "hang"));

        QJsonObject reply;
        remove(fixture, team, reply, false);
        QTRY_VERIFY(!reply.isEmpty());

        QVERIFY2(reply.value("ok").toBool(), qPrintable(text(reply)));
        QVERIFY(!reply.contains("conversations"));
        QCOMPARE(listed(fixture).size(), 4);
        QVERIFY(!logText(fixture.claudeLog).contains("interrupt:"));
    }

    // Stopped while the members were still stopping: the whole team is there to delete again.
    void aRestartBeforeTheTeamIsDeletedKeepsItWhole() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Members team = create(fixture);
        QVERIFY(settled(fixture, team));
        QVERIFY(turn(fixture, team.developers.first(), "hang"));
        refuseInterrupts(fixture);
        QJsonObject reply;
        remove(fixture, team, reply);
        QVERIFY(reply.isEmpty());

        fixture.restart();

        QVERIFY(reply.isEmpty());
        QVERIFY(teamExists(fixture, team));
        QCOMPARE(listed(fixture).size(), 4);
        QVERIFY(QFile::remove(fixture.claudeLog + ".refuse-interrupt"));
        remove(fixture, team, reply);
        QTRY_VERIFY(!reply.isEmpty());
        QVERIFY2(reply.value("ok").toBool(), qPrintable(text(reply)));
        QVERIFY(listed(fixture).isEmpty());
    }

    // Stopped after the team was deleted: the start finishes the list written with it.
    void aRestartAfterTheTeamIsDeletedFinishesItsConversations() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Members team = create(fixture);
        QVERIFY(settled(fixture, team));
        const QString outsider = fixture.start("claude", "hello");
        QList<QPair<QString, qint64>> conversations;
        for (const QString& session : team.all())
            conversations.append({session, 1});
        QString error;
        QVERIFY2(fixture.journal->deleteTeam(team.teamId.toLongLong(), &error, conversations),
                 qPrintable(error));

        fixture.restart();

        QVERIFY(!teamExists(fixture, team));
        QCOMPARE(listed(fixture), QStringList{outsider});
        QVERIFY(fixture.journal->pendingTeamConversationDeletions().isEmpty());
    }
};

QTEST_GUILESS_MAIN(TeamDeletionTest)
#include "TeamDeletionTest.moc"
