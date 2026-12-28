// T-69: team.delete with delete_conversations stops the members' work and deletes their
// conversations with the team, against a SessionHost with the scripted fake providers. No real
// provider is started.
#include "AgentTestFixture.h"
#include "teams/Team.h"

#include <QDateTime>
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

        const QJsonObject planningTeam{{"team_id", team.teamId}};
        const QJsonObject planningRound{{"team_id", team.teamId}, {"round", 1}};
        const auto paired = [&](const QString& type, const QJsonObject& payload) {
            QJsonObject result;
            fixture.host->remoteTeamCommand(request(type, payload), {},
                                            [&](const QJsonObject& answer) { result = answer; });
            return result;
        };
        for (const QString& type :
             {QStringLiteral("team.planning.overview"), QStringLiteral("team.planning.history")}) {
            const auto local = command(fixture, type, planningTeam);
            QVERIFY2(local.value("ok").toBool(), qPrintable(text(local)));
            QCOMPARE(paired(type, planningTeam), local);
        }
        const QString roundRead = QStringLiteral("team.planning.round.get");
        const auto missingRound = command(fixture, roundRead, planningRound);
        QCOMPARE(missingRound.value("error_code"), QJsonValue("planning_round_not_found"));
        QCOMPARE(paired(roundRead, planningRound), missingRound);

        QJsonObject reply;
        remove(fixture, team, reply);
        QVERIFY(reply.isEmpty());
        for (const QString& type :
             {QStringLiteral("team.planning.overview"), QStringLiteral("team.planning.history")}) {
            QCOMPARE(command(fixture, type, planningTeam).value("error_code"),
                     QJsonValue("team_deleting"));
            QCOMPARE(paired(type, planningTeam).value("error_code"), QJsonValue("team_deleting"));
        }
        QCOMPARE(command(fixture, roundRead, planningRound), missingRound);
        QCOMPARE(paired(roundRead, planningRound), missingRound);
        QCOMPARE(fixture.host->handleCommand(request(roundRead, planningRound), "cloud-control-v2")
                     .value("error_code"),
                 QJsonValue("forbidden"));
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
    // A repository in a folder of its own, since task worktrees are made beside it, with its
    // branch pushed. Empty when git failed.
    static QString pushedRepository(Fixture& fixture) {
        const QString repository = fixture.directory.filePath("repository");
        const QString remote = fixture.directory.filePath("remote.git");
        const bool made = QDir().mkpath(repository) &&
                          git(repository, {"init", "-q", "-b", "integration"}) &&
                          git(repository, {"commit", "--allow-empty", "-qm", "Initial"}) &&
                          git(repository, {"init", "-q", "--bare", remote}) &&
                          git(repository, {"remote", "add", "origin", remote}) &&
                          git(repository, {"push", "-q", "origin", "integration"});
        return made ? QFileInfo(repository).canonicalFilePath() : QString{};
    }

    // Assigns a new task to a developer, starts it and, unless it stays open, ends it by hand.
    // The task's worktree, or empty.
    QString taskWorktree(Fixture& fixture, const Members& team, const int developer,
                         const QString& task, const bool finished = true) {
        const QString lane = developer == 0 ? "Web" : "Api";
        const QString session = team.developers.at(developer);
        if (!fixture
                 .agents(team.leader, "agents.team_task_create",
                         {{"title", task + " work"},
                          {"lane", lane},
                          {"description", "Work of this lane."},
                          {"criteria", QJsonArray{"It works"}}})
                 .value("ok")
                 .toBool() ||
            !fixture
                 .agents(team.leader, "agents.team_task_assign",
                         {{"task_id", task}, {"owner", "#" + fixture.number(session)}})
                 .value("ok")
                 .toBool() ||
            !fixture
                 .agents(session, "agents.team_task_update",
                         {{"task_id", task}, {"state", "in_progress"}})
                 .value("ok")
                 .toBool())
            return {};
        if (finished && !command(fixture, "team.task.move",
                                 {{"team_id", team.teamId},
                                  {"task_id", task},
                                  {"state", "done"},
                                  {"user_override", true},
                                  {"note", "Done by hand."}})
                             .value("ok")
                             .toBool())
            return {};
        const QJsonObject read = command(fixture, "team.get", {{"team_id", team.teamId}});
        for (const QJsonValue& row : read.value("team").toObject().value("tasks").toArray())
            if (row.toObject().value("id").toString() == task)
                return QFileInfo(row.toObject().value("worktree").toString()).canonicalFilePath();
        return {};
    }

    // team.worktrees.list, by path.
    QHash<QString, QJsonObject> worktreesOf(Fixture& fixture, const Members& team) {
        QJsonObject reply;
        fixture.host->handleCommandDeferred(
            request("team.worktrees.list", {{"team_id", team.teamId}}), "desktop-test",
            [&reply](const QJsonObject& result) { reply = result; });
        QHash<QString, QJsonObject> rows;
        if (!QTest::qWaitFor([&] { return !reply.isEmpty(); }, 15000))
            return rows;
        for (const QJsonValue& value : reply.value("worktrees").toArray())
            rows.insert(value.toObject().value("path").toString(), value.toObject());
        return rows;
    }

    static QJsonObject choice(const QHash<QString, QJsonObject>& rows, const QString& path) {
        return {{"path", path}, {"mark", rows.value(path).value("mark")}};
    }

    static bool writeFile(const QString& path) {
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write("work") == 4;
    }

    // Writes the content and puts the file's time back: neither size nor time tells.
    static bool rewriteUnseen(const QString& path, const QByteArray& content) {
        const QDateTime modified = QFileInfo(path).lastModified();
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(content) == content.size() &&
               file.flush() && file.setFileTime(modified, QFileDevice::FileModificationTime);
    }

    static QString reasonFor(const QJsonObject& reply, const QString& path) {
        for (const QJsonValue& value : reply.value("worktrees").toObject().value("kept").toArray())
            if (value.toObject().value("path").toString() == path)
                return value.toObject().value("reason").toString();
        return {};
    }

    void onlyTheTickedWorktreesAreRemovedAsTheyWereSeen() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repository = pushedRepository(fixture);
        QVERIFY(!repository.isEmpty());
        const Members team = create(fixture, repository);
        QVERIFY(settled(fixture, team));
        const QString clean = taskWorktree(fixture, team, 0, "T-1");
        const QString dirty = taskWorktree(fixture, team, 0, "T-2");
        const QString ahead = taskWorktree(fixture, team, 0, "T-3");
        const QString locked = taskWorktree(fixture, team, 0, "T-4");
        const QString changing = taskWorktree(fixture, team, 0, "T-5");
        const QString gone = taskWorktree(fixture, team, 0, "T-6");
        const QString unticked = taskWorktree(fixture, team, 1, "T-7", false);
        for (const QString& path : {clean, dirty, ahead, locked, changing, gone, unticked})
            QVERIFY(!path.isEmpty());
        QTRY_VERIFY(!fixture.host->hasActiveSessions());
        QVERIFY(writeFile(dirty + "/notes.txt"));
        QVERIFY(git(ahead, {"commit", "--allow-empty", "-qm", "Local only"}));
        QVERIFY(git(repository, {"worktree", "lock", locked}));

        const auto rows = worktreesOf(fixture, team);
        // The seven tasks' and the lead's own checkout.
        QCOMPARE(rows.size(), 8);
        QVERIFY(!rows.contains(repository));
        QString leadCheckout;
        for (auto row = rows.cbegin(); row != rows.cend(); ++row)
            if (row->value("branch").toString().endsWith("/leader"))
                leadCheckout = row.key();
        QVERIFY(!leadCheckout.isEmpty());
        QCOMPARE(rows.value(clean).value("uncommitted").toInt(), 0);
        QCOMPARE(rows.value(clean).value("unpushed").toInt(), 0);
        QCOMPARE(rows.value(clean).value("blocked").toString(), QString{});
        QCOMPARE(rows.value(clean).value("task_id").toString(), QString("T-1"));
        QVERIFY(!rows.value(clean).value("branch").toString().isEmpty());
        QCOMPARE(rows.value(dirty).value("uncommitted").toInt(), 1);
        QVERIFY(rows.value(dirty).value("size_bytes").toInteger() > 0);
        QCOMPARE(rows.value(ahead).value("unpushed").toInt(), 1);
        QVERIFY(rows.value(locked).value("blocked").toString().contains("locked"));
        QCOMPARE(rows.value(unticked).value("task_id").toString(), QString("T-7"));

        // After the dialog opened.
        QVERIFY(writeFile(changing + "/late.txt"));
        QVERIFY(git(repository, {"worktree", "remove", gone}));

        QJsonObject reply;
        fixture.host->handleCommandDeferred(
            request("team.delete",
                    {{"team_id", team.teamId},
                     {"delete_conversations", true},
                     {"worktrees",
                      QJsonArray{choice(rows, clean), choice(rows, dirty), choice(rows, ahead),
                                 choice(rows, locked), choice(rows, changing), choice(rows, gone),
                                 QJsonObject{{"path", repository}, {"mark", "forged"}}}}}),
            "desktop-test", [&reply](const QJsonObject& result) { reply = result; });
        QTRY_VERIFY_WITH_TIMEOUT(!reply.isEmpty(), 30000);

        QVERIFY2(reply.value("ok").toBool(), qPrintable(text(reply)));
        QVERIFY(!teamExists(fixture, team));
        QCOMPARE(reply.value("worktrees").toObject().value("removed").toArray(),
                 (QJsonArray{clean, dirty, ahead}));
        QVERIFY2(reasonFor(reply, locked).contains("locked"), qPrintable(text(reply)));
        QVERIFY2(reasonFor(reply, changing).contains("changed"), qPrintable(text(reply)));
        QVERIFY(reasonFor(reply, repository).contains("not a worktree of this team"));
        QCOMPARE(reply.value("worktrees").toObject().value("kept").toArray().size(), 3);
        for (const QString& path : {clean, dirty, ahead, gone})
            QVERIFY2(!QDir(path).exists(), qPrintable(path));
        for (const QString& path : {locked, changing, unticked, leadCheckout, repository})
            QVERIFY2(QDir(path).exists(), qPrintable(path));
        // Branches and their commits stay.
        const QString branch = rows.value(ahead).value("branch").toString();
        QVERIFY(git(repository, {"rev-parse", "--verify", "refs/heads/" + branch}));
        QVERIFY(git(repository, {"merge-base", "--is-ancestor", "integration", branch}));
    }

    void aChangeThatLeavesTheStatusAloneKeepsTheWorktree() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repository = pushedRepository(fixture);
        QVERIFY(!repository.isEmpty());
        const Members team = create(fixture, repository);
        QVERIFY(settled(fixture, team));
        const QString staged = taskWorktree(fixture, team, 0, "T-1");
        const QString untracked = taskWorktree(fixture, team, 0, "T-2");
        const QString pruned = taskWorktree(fixture, team, 0, "T-3");
        for (const QString& path : {staged, untracked, pruned})
            QVERIFY(!path.isEmpty());
        QTRY_VERIFY(!fixture.host->hasActiveSessions());

        const QString tracked = staged + "/notes.txt";
        QVERIFY(writeFile(tracked));
        QVERIFY(git(staged, {"add", "notes.txt"}));
        QVERIFY(rewriteUnseen(tracked, "tree"));
        QVERIFY(writeFile(untracked + "/notes.txt"));
        QVERIFY(git(pruned, {"commit", "--allow-empty", "-qm", "Published"}));
        QVERIFY(git(pruned, {"push", "-q", "origin", "HEAD:refs/heads/published"}));

        const auto rows = worktreesOf(fixture, team);
        QCOMPARE(rows.value(pruned).value("unpushed").toInt(), 0);

        // After the dialog opened: another blob staged under the same status, another content in
        // an untracked file of the same size and time, and the remote branch gone.
        QVERIFY(rewriteUnseen(tracked, "next"));
        QVERIFY(git(staged, {"add", "notes.txt"}));
        QVERIFY(rewriteUnseen(tracked, "tree"));
        QVERIFY(rewriteUnseen(untracked + "/notes.txt", "more"));
        QVERIFY(git(repository, {"update-ref", "-d", "refs/remotes/origin/published"}));

        QJsonObject reply;
        auto held = std::make_shared<int>(0);
        const std::weak_ptr<int> released = held;
        fixture.host->handleCommandDeferred(
            request("team.delete",
                    {{"team_id", team.teamId},
                     {"delete_conversations", true},
                     {"worktrees", QJsonArray{choice(rows, staged), choice(rows, untracked),
                                              choice(rows, pruned)}}}),
            "desktop-test", [&reply, held](const QJsonObject& result) { reply = result; });
        held.reset();
        QTRY_VERIFY_WITH_TIMEOUT(!reply.isEmpty(), 30000);
        QVERIFY2(reply.value("ok").toBool(), qPrintable(text(reply)));
        for (const QString& path : {staged, untracked, pruned}) {
            QVERIFY2(reasonFor(reply, path).contains("changed"), qPrintable(text(reply)));
            QVERIFY2(QDir(path).exists(), qPrintable(path));
        }
        // Nothing of the finished deletion, its callback included, is held on to.
        QTRY_VERIFY(released.expired());
    }

    void aWorktreeAnotherTeamsArchivedTaskWorksInIsKept() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repository = pushedRepository(fixture);
        QVERIFY(!repository.isEmpty());
        const Members team = create(fixture, repository);
        QVERIFY(settled(fixture, team));
        const Members other = create(fixture, repository);
        QVERIFY(settled(fixture, other));
        const QString shared = taskWorktree(fixture, team, 0, "T-1");
        QVERIFY(!shared.isEmpty());
        QTRY_VERIFY(!fixture.host->hasActiveSessions());
        faifocode::daemon::TeamRoundItem item;
        item.teamId = other.teamId.toLongLong();
        item.round = 1;
        item.kind = "task";
        item.number = 9;
        item.itemId = "T-9";
        item.document = {{"id", "T-9"}, {"state", "done"}, {"worktree", shared}};
        QString error;
        const faifocode::daemon::TeamRoundRecord round{.teamId = item.teamId,
                                                       .round = 1,
                                                       .startedAt = "2026-01-01T00:00:00Z",
                                                       .closedAt = "2026-01-02T00:00:00Z",
                                                       .actor = "user"};
        QVERIFY2(fixture.journal->writeTeamRound(round, {item}, &error), qPrintable(error));

        QVERIFY(worktreesOf(fixture, team)
                    .value(shared)
                    .value("blocked")
                    .toString()
                    .contains("T-9 of another team"));
    }

    void aWorktreeWhereAConversationStaysIsKept() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repository = pushedRepository(fixture);
        QVERIFY(!repository.isEmpty());
        const Members team = create(fixture, repository);
        QVERIFY(settled(fixture, team));
        const QString own = fixture.directory.filePath("own");
        const QString shared = fixture.directory.filePath("shared");
        QVERIFY(git(repository, {"worktree", "add", "-q", "-b", "feat/own", own}));
        QVERIFY(git(repository, {"worktree", "add", "-q", "-b", "feat/shared", shared}));
        const QString ownPath = QFileInfo(own).canonicalFilePath();
        const QString sharedPath = QFileInfo(shared).canonicalFilePath();
        const QString member = fixture.start("claude", "hello", {}, ownPath);
        QVERIFY(!member.isEmpty());
        QTRY_VERIFY(!fixture.host->hasActiveSessions());
        const QJsonObject joined = command(fixture, "team.member.join",
                                           {{"team_id", team.teamId}, {"session_id", member}});
        QVERIFY2(joined.value("ok").toBool(), qPrintable(text(joined)));
        QTRY_VERIFY(!fixture.host->hasActiveSessions());

        auto rows = worktreesOf(fixture, team);
        // The member's and the lead's own checkout.
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows.value(ownPath).value("task_id").toString(), QString{});
        QCOMPARE(rows.value(ownPath).value("session_ids").toArray(), QJsonArray{member});

        QJsonObject reply;
        fixture.host->handleCommandDeferred(
            request("team.delete",
                    {{"team_id", team.teamId}, {"worktrees", QJsonArray{choice(rows, ownPath)}}}),
            "desktop-test", [&reply](const QJsonObject& result) { reply = result; });
        QTRY_VERIFY_WITH_TIMEOUT(!reply.isEmpty(), 15000);
        QVERIFY2(reply.value("ok").toBool(), qPrintable(text(reply)));
        QVERIFY(!reply.contains("conversations"));
        QVERIFY2(reasonFor(reply, ownPath).contains("stays"), qPrintable(text(reply)));
        QVERIFY(QDir(ownPath).exists());
        QVERIFY(QDir(sharedPath).exists());
        QVERIFY(listed(fixture).contains(member));
    }

    void aMembersOwnWorktreeGoesWithItsConversation() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repository = pushedRepository(fixture);
        QVERIFY(!repository.isEmpty());
        const Members team = create(fixture, repository);
        QVERIFY(settled(fixture, team));
        const QString own = fixture.directory.filePath("own");
        QVERIFY(git(repository, {"worktree", "add", "-q", "-b", "feat/own", own}));
        const QString path = QFileInfo(own).canonicalFilePath();
        const QString member = fixture.start("claude", "hello", {}, path);
        QVERIFY(!member.isEmpty());
        QTRY_VERIFY(!fixture.host->hasActiveSessions());
        QVERIFY(
            command(fixture, "team.member.join", {{"team_id", team.teamId}, {"session_id", member}})
                .value("ok")
                .toBool());
        QTRY_VERIFY(!fixture.host->hasActiveSessions());
        auto rows = worktreesOf(fixture, team);

        // A conversation outside the team in the folder keeps it.
        const QString outsider = fixture.start("claude", "hello", {}, path);
        QVERIFY(!outsider.isEmpty());
        QTRY_VERIFY(!fixture.host->hasActiveSessions());
        QVERIFY(worktreesOf(fixture, team)
                    .value(path)
                    .value("blocked")
                    .toString()
                    .contains("outside this team"));
        qint64 generation = 0;
        for (const auto& session : fixture.journal->sessions())
            if (session.id == outsider)
                generation = session.generation;
        const QJsonObject deleted = fixture.host->handleCommand(
            request("session.delete", {}, outsider, generation), "desktop-test");
        QVERIFY2(deleted.value("ok").toBool(), qPrintable(text(deleted)));

        rows = worktreesOf(fixture, team);
        QJsonObject reply;
        fixture.host->handleCommandDeferred(
            request("team.delete", {{"team_id", team.teamId},
                                    {"delete_conversations", true},
                                    {"worktrees", QJsonArray{choice(rows, path)}}}),
            "desktop-test", [&reply](const QJsonObject& result) { reply = result; });
        QTRY_VERIFY_WITH_TIMEOUT(!reply.isEmpty(), 30000);
        QVERIFY2(reply.value("ok").toBool(), qPrintable(text(reply)));
        QVERIFY2(!QDir(path).exists(), qPrintable(text(reply)));
        QVERIFY(listed(fixture).isEmpty());
    }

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
