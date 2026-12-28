// ADR 0114: the team store and the membership rules, on a real journal with a fake runtime.
// No provider is started.
#include "storage/LocalJournal.h"
#include "teams/TeamCoordinator.h"

#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

using namespace faifocode::daemon;
using namespace faifocode::daemon::teams;

namespace {

class FakeHost final : public TeamHostPort {
  public:
    std::optional<TeamConversation> teamConversation(const QString& sessionId) const override {
        const auto it = conversations.constFind(sessionId);
        if (it == conversations.cend())
            return std::nullopt;
        return it.value();
    }

    // A conversation of these tests stands in its repository's main worktree.
    QString conversationRepository(const QString& sessionId) const override {
        return conversations.value(sessionId).worktree;
    }

    void add(const QString& id, const QString& provider = QStringLiteral("codex"),
             const QString& repository = QStringLiteral("/repo")) {
        conversations.insert(id, {.sessionId = id,
                                  .generation = 1,
                                  .number = QString::number(1000 + conversations.size()),
                                  .title = id,
                                  .provider = provider,
                                  .worktree = repository,
                                  .idle = true});
    }

    QHash<QString, TeamConversation> conversations;
};

Member member(const QString& session, const QString& role, const QString& name) {
    return {.sessionId = session,
            .role = role,
            .name = name,
            .lane = role == role::developer ? name : QString{}};
}

Team draft(const QList<Member>& members) {
    Team team;
    team.repository = QStringLiteral("/repo");
    team.name = QStringLiteral("Checkout");
    team.goal = QStringLiteral("Ship the checkout");
    team.integrationBranch = QStringLiteral("integration");
    team.members = members;
    return team;
}

Team standard() {
    return draft({member("lead", role::leader, "Lead Checkout"),
                  member("dev1", role::developer, "Developer 1"),
                  member("dev2", role::developer, "Developer 2"),
                  member("rev", role::reviewer, "Reviewer")});
}

} // namespace

class TeamStoreTest final : public QObject {
    Q_OBJECT

  private:
    QTemporaryDir directory_;
    FakeHost host_;

    QString journalPath() const { return directory_.filePath(QStringLiteral("journal.sqlite3")); }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void init() {
        QFile::remove(journalPath());
        host_.conversations.clear();
        host_.add(QStringLiteral("lead"));
        for (int number = 1; number <= 11; ++number)
            host_.add(QStringLiteral("dev%1").arg(number));
        for (const QString& id : {"rev", "rev2", "rev3", "rev4"})
            host_.add(id, QStringLiteral("claude"));
        host_.add(QStringLiteral("elsewhere"), QStringLiteral("codex"), QStringLiteral("/other"));
    }

    void teamSurvivesRestartWithIdsAndOrder() {
        qint64 id = 0;
        {
            LocalJournal journal(journalPath());
            TeamCoordinator teams(&journal, &host_);
            teams.load();
            QSignalSpy changed(&teams, &TeamCoordinator::teamChanged);
            const auto result = teams.create(standard(), QStringLiteral("user"));
            QVERIFY2(result.ok(), qPrintable(result.error.value_or(TeamError{}).message));
            id = result.teamId;
            // Creating, then the leader's first turn with the goal (#458).
            QVERIFY(changed.size() >= 1);
            QCOMPARE(changed.first().first().toJsonObject().value("members").toArray().size(), 4);
        }
        LocalJournal journal(journalPath());
        TeamCoordinator teams(&journal, &host_);
        teams.load();
        const Team* team = teams.team(id);
        QVERIFY(team);
        QCOMPARE(team->name, QStringLiteral("Checkout"));
        QCOMPARE(team->members.size(), 4);
        QCOMPARE(team->members.at(0).sessionId, QStringLiteral("lead"));
        QCOMPARE(team->members.at(1).lane, QStringLiteral("Developer 1"));
        QCOMPARE(team->members.at(3).role, role::reviewer);
        QCOMPARE(teams.teamOf(QStringLiteral("dev2"))->id, id);
        // Clients see the leader first, then developers, then the reviewer.
        const QJsonArray members = teams.teamJson(*team).value("members").toArray();
        QCOMPARE(members.at(0).toObject().value("role").toString(), role::leader);
        QCOMPARE(members.at(3).toObject().value("role").toString(), role::reviewer);
        QCOMPARE(members.at(0).toObject().value("number").toString(), QStringLiteral("1000"));
    }

    void onlyTheOwnerWritesSharedRules() {
        LocalJournal journal(journalPath());
        TeamCoordinator teams(&journal, &host_);
        teams.load();
        const auto created = teams.create(standard(), QStringLiteral("user"));
        QVERIFY(created.ok());
        const auto id = created.teamId;
        const QJsonObject change{{"shared_rules", "Use fake providers for tests."},
                                 {"expected_rules_revision", 0}};
        const qint64 revision = teams.team(id)->revision;
        QSignalSpy changed(&teams, &TeamCoordinator::teamChanged);
        for (const QString actor : {"lead", "dev1", "rev"})
            QCOMPARE(teams.updateSharedRules(id, change, actor).error.value_or(TeamError{}).code,
                     QStringLiteral("role_forbidden"));
        QCOMPARE(teams.team(id)->revision, revision);
        QCOMPARE(changed.size(), 0);

        QVERIFY(teams.updateSharedRules(id, change, QStringLiteral("user")).ok());
        QCOMPARE(changed.size(), 1);
        QCOMPARE(teams.team(id)->revision, revision + 1);
        QCOMPARE(teams.team(id)->sharedRulesRevision, 1);
        QCOMPARE(teams.team(id)->sharedRules, change.value("shared_rules").toString());
        const auto updates = journal.teamUpdates(id, false, 1);
        QCOMPARE(updates.size(), 1);
        QCOMPARE(updates.first().kind, QStringLiteral("shared_rules"));
        QVERIFY(!updates.first().actionable);
    }

    void everyRuleIsRefusedWithItsCodeAndChangesNothing_data() {
        QTest::addColumn<int>("which");
        QTest::addColumn<QString>("code");
        QTest::newRow("second leader") << 0 << "role_taken";
        QTest::newRow("no leader") << 1 << "role_required";
        // Without a reviewer the leader reviews; this one runs on Codex without Full access.
        QTest::newRow("no reviewer, leader cannot review") << 2 << "reviewer_unsupported";
        QTest::newRow("eleven developers") << 3 << "team_full";
        QTest::newRow("no developer") << 4 << "last_developer";
        QTest::newRow("other repository") << 5 << "other_repository";
        QTest::newRow("codex reviewer") << 6 << "reviewer_unsupported";
        QTest::newRow("same conversation twice") << 8 << "already_member";
        QTest::newRow("fourth reviewer") << 9 << "role_taken";
        QTest::newRow("empty name") << 10 << "invalid_payload";
    }

    void everyRuleIsRefusedWithItsCodeAndChangesNothing() {
        QFETCH(int, which);
        QFETCH(QString, code);
        LocalJournal journal(journalPath());
        TeamCoordinator teams(&journal, &host_);
        teams.load();
        Team team = standard();
        switch (which) {
        case 0:
            team.members.append(member("dev3", role::leader, "Second lead"));
            break;
        case 1:
            team.members.removeFirst();
            break;
        case 2:
            team.members.removeLast();
            break;
        case 3:
            for (int number = 3; number <= 11; ++number) {
                const QString id = QStringLiteral("dev%1").arg(number);
                team.members.append(member(id, role::developer, id));
            }
            break;
        case 4:
            team.members.removeAt(1);
            team.members.removeAt(1);
            break;
        case 5:
            team.members[1].sessionId = QStringLiteral("elsewhere");
            break;
        case 6:
            team.members[3].sessionId = QStringLiteral("dev3");
            break;
        case 8:
            team.members[2].sessionId = QStringLiteral("dev1");
            break;
        case 9:
            // T-23: three reviewers are allowed, a fourth is not.
            team.members.append(member("rev2", role::reviewer, "Second reviewer"));
            team.members.append(member("rev3", role::reviewer, "Third reviewer"));
            team.members.append(member("rev4", role::reviewer, "Fourth reviewer"));
            break;
        case 10:
            team.members[1].name = QStringLiteral("  ");
            break;
        }
        const auto result = teams.create(team, QStringLiteral("user"));
        QVERIFY(!result.ok());
        QCOMPARE(result.error.value_or(TeamError{}).code, code);
        QVERIFY(teams.teams().isEmpty());
        QVERIFY(journal.teamDocuments().isEmpty());
        QVERIFY(!journal.teamOfSession(QStringLiteral("lead")));
    }

    void membershipChangesFollowTheRules() {
        LocalJournal journal(journalPath());
        TeamCoordinator teams(&journal, &host_);
        teams.load();
        const qint64 id = teams.create(standard(), QStringLiteral("user")).teamId;
        QVERIFY(id > 0);
        // A conversation is on at most one team.
        Team other =
            draft({member("dev3", role::leader, "Lead"), member("dev1", role::developer, "D"),
                   member("rev2", role::reviewer, "R")});
        QCOMPARE(teams.create(other, "user").error.value_or(TeamError{}).code,
                 QStringLiteral("already_member"));
        // The leader stays; the team is deleted instead. The last reviewer stays while the
        // leader, on Codex without Full access, could not review in its place.
        QCOMPARE(teams.removeMember(id, "lead", "user").error.value_or(TeamError{}).code,
                 QStringLiteral("role_required"));
        QCOMPARE(teams.removeMember(id, "rev", "user").error.value_or(TeamError{}).code,
                 QStringLiteral("reviewer_unsupported"));
        // T-23: a second and a third reviewer join, a fourth does not.
        QVERIFY(teams.addMember(id, member("rev2", role::reviewer, "R2"), "user").ok());
        QVERIFY(teams.addMember(id, member("rev3", role::reviewer, "R3"), "user").ok());
        QCOMPARE(teams.addMember(id, member("rev4", role::reviewer, "R4"), "user")
                     .error.value_or(TeamError{})
                     .code,
                 QStringLiteral("role_taken"));
        QVERIFY(teams.removeMember(id, "rev2", "user").ok());
        QVERIFY(teams.removeMember(id, "rev3", "user").ok());
        QCOMPARE(teams.addMember(id, member("elsewhere", role::developer, "E"), "user")
                     .error.value_or(TeamError{})
                     .code,
                 QStringLiteral("other_repository"));
        for (int number = 3; number <= 10; ++number) {
            const QString next = QStringLiteral("dev%1").arg(number);
            QVERIFY(teams.addMember(id, member(next, role::developer, next), "user").ok());
        }
        QCOMPARE(teams.addMember(id, member("dev11", role::developer, "D11"), "user")
                     .error.value_or(TeamError{})
                     .code,
                 QStringLiteral("team_full"));
        // T-10: two developers may share a lane name; a lane owns no files.
        QVERIFY(teams.updateMember(id, "dev1", "Developer 2", "user").ok());
        QCOMPARE(teams.team(id)->member("dev1")->lane, QStringLiteral("Developer 2"));
        for (int number = 2; number <= 10; ++number)
            QVERIFY(teams.removeMember(id, QStringLiteral("dev%1").arg(number), "user").ok());
        QCOMPARE(teams.removeMember(id, "dev1", "user").error.value_or(TeamError{}).code,
                 QStringLiteral("last_developer"));
        // A removed developer can join another team and is archived freely.
        QVERIFY(!teams.isMember("dev2"));
        QVERIFY(!teams.archiveRefusal("dev2"));
        QCOMPARE(teams.archiveRefusal("dev1")->code, QStringLiteral("team_member"));
        // The message says what can be done: a developer is removed, the leader and the
        // reviewer stay as long as the team does.
        QVERIFY(teams.archiveRefusal("dev1")->message.contains("Remove it from the team"));
        const Team& made = *teams.team(id);
        QVERIFY(teams.archiveRefusal(made.memberWithRole(role::leader)->sessionId)
                    ->message.contains("Delete the team"));
        // The last reviewer stays while the leader, on Codex, could not review in its place.
        QVERIFY(teams.archiveRefusal(made.memberWithRole(role::reviewer)->sessionId)
                    ->message.contains("another reviewer"));
        host_.add(QStringLiteral("lead"), QStringLiteral("claude"));
        QVERIFY(teams.archiveRefusal(made.memberWithRole(role::reviewer)->sessionId)
                    ->message.contains("Remove it from the team"));
        QVERIFY(!journal.teamUpdates(id, false, 100).isEmpty());
    }

    void deletedTeamLeavesConversationsAndItsIdIsNeverReused() {
        LocalJournal journal(journalPath());
        TeamCoordinator teams(&journal, &host_);
        teams.load();
        const qint64 first = teams.create(standard(), "user").teamId;
        QSignalSpy removed(&teams, &TeamCoordinator::teamRemoved);
        QVERIFY(!teams.remove(first));
        QCOMPARE(removed.size(), 1);
        QVERIFY(teams.teams().isEmpty());
        QVERIFY(journal.teamUpdates(first, false, 10).isEmpty());
        QVERIFY(!teams.isMember("lead"));
        QVERIFY(host_.teamConversation("lead"));
        const qint64 second = teams.create(standard(), "user").teamId;
        QVERIFY(second > first);
    }

    void deletedConversationsLeaveTheirTeam() {
        LocalJournal journal(journalPath());
        TeamCoordinator teams(&journal, &host_);
        teams.load();
        const qint64 id = teams.create(standard(), "user").teamId;
        teams.conversationDeleted("dev2");
        QCOMPARE(teams.team(id)->count(role::developer), 1);
        QVERIFY(!teams.team(id)->paused);
        // The leader's deletion pauses the team and names the empty role.
        teams.conversationDeleted("lead");
        const Team* team = teams.team(id);
        QVERIFY(team->paused);
        QCOMPARE(team->pausedReason, QStringLiteral("empty_role"));
        QCOMPARE(team->openDecisions(), 1);
        QCOMPARE(team->decisions.first().kind, QStringLiteral("empty_role"));
        QVERIFY(team->decisions.first().question.contains("leader"));
        // Filling the role lifts the pause and withdraws the decision.
        QVERIFY(teams.addMember(id, member("dev3", role::leader, "New lead"), "user").ok());
        QVERIFY(!teams.team(id)->paused);
        QCOMPARE(teams.team(id)->openDecisions(), 0);
    }

    void journalWithoutTeamsOpensAndGetsTheTables() {
        {
            LocalJournal journal(journalPath());
            QVERIFY(journal.isOpen());
        }
        {
            auto database = QSqlDatabase::addDatabase("QSQLITE", "older-journal");
            database.setDatabaseName(journalPath());
            QVERIFY(database.open());
            QSqlQuery query(database);
            QVERIFY(query.exec("DROP TABLE teams"));
            QVERIFY(query.exec("DROP TABLE team_members"));
            QVERIFY(query.exec("DROP TABLE team_updates"));
            database.close();
        }
        QSqlDatabase::removeDatabase("older-journal");
        LocalJournal journal(journalPath());
        QVERIFY(journal.isOpen());
        TeamCoordinator teams(&journal, &host_);
        teams.load();
        QVERIFY(teams.teams().isEmpty());
        QVERIFY(teams.create(standard(), "user").ok());
    }

    // A journal that cannot be read is not a journal without teams: the coordinator says it
    // has not loaded, keeps what it knew, and reads again when asked.
    void anUnreadableJournalIsNotAnEmptyOne() {
        LocalJournal journal(journalPath());
        TeamCoordinator teams(&journal, &host_);
        teams.load();
        QVERIFY(teams.isLoaded());
        QVERIFY(teams.create(standard(), "user").ok());
        const auto sql = [this](const QString& statement) {
            bool ran = false;
            {
                auto database = QSqlDatabase::addDatabase("QSQLITE", "break-journal");
                database.setDatabaseName(journalPath());
                ran = database.open() && QSqlQuery(database).exec(statement);
                database.close();
            }
            QSqlDatabase::removeDatabase("break-journal");
            return ran;
        };
        QVERIFY(sql("ALTER TABLE teams RENAME TO teams_away"));
        QTest::ignoreMessage(QtWarningMsg, "Unable to read the teams from the journal.");
        teams.load();
        QVERIFY(!teams.isLoaded());
        QCOMPARE(teams.teams().size(), 1);
        QVERIFY(sql("ALTER TABLE teams_away RENAME TO teams"));
        teams.load();
        QVERIFY(teams.isLoaded());
        QCOMPARE(teams.teams().size(), 1);
    }

    // The read can also stop on a later row: SQLite hands out the first team and then fails.
    // Half a list is not the list.
    void aReadThatStopsPartWayKeepsTheTeamsItHad() {
        LocalJournal journal(journalPath());
        TeamCoordinator teams(&journal, &host_);
        teams.load();
        QVERIFY(teams.create(standard(), "user").ok());
        const auto sql = [this](const QString& statement) {
            bool ran = false;
            {
                auto database = QSqlDatabase::addDatabase("QSQLITE", "later-row");
                database.setDatabaseName(journalPath());
                ran = database.open() && QSqlQuery(database).exec(statement);
                database.close();
            }
            QSqlDatabase::removeDatabase("later-row");
            return ran;
        };
        QVERIFY(sql("INSERT INTO teams (id, repository, document, revision, created_at, "
                    "changed_at) SELECT id + 1, repository, document, revision, created_at, "
                    "changed_at FROM teams"));
        QVERIFY(sql("ALTER TABLE teams RENAME TO teams_saved"));
        QVERIFY(sql("CREATE VIEW teams AS SELECT id, CASE WHEN id = (SELECT MAX(id) FROM "
                    "teams_saved) THEN json_extract('invalid-json', '$') ELSE document END AS "
                    "document FROM teams_saved"));
        bool read = true;
        QVERIFY(journal.teamDocuments(&read).isEmpty());
        QVERIFY(!read);
        QTest::ignoreMessage(QtWarningMsg, "Unable to read the teams from the journal.");
        teams.load();
        QVERIFY(!teams.isLoaded());
        QCOMPARE(teams.teams().size(), 1);
        QVERIFY(sql("DROP VIEW teams"));
        QVERIFY(sql("DELETE FROM teams_saved WHERE id = (SELECT MAX(id) FROM teams_saved)"));
        QVERIFY(sql("ALTER TABLE teams_saved RENAME TO teams"));
        teams.load();
        QVERIFY(teams.isLoaded());
        QCOMPARE(teams.teams().size(), 1);
    }
};

QTEST_GUILESS_MAIN(TeamStoreTest)
#include "TeamStoreTest.moc"
