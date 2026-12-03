#include "AgentTestFixture.h"
#include "runtime/TeamGit.h"

#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QtTest>

using namespace agent_test;
using ketplus::daemon::team_git::output;

namespace {

void git(const QString& directory, const QStringList& args) {
    QVERIFY2(output(directory, args).has_value(), qPrintable(args.join(' ')));
}

void seedRepository(const QString& directory) {
    QVERIFY(QDir().mkpath(directory));
    git(directory, {"init", "-q", "-b", "main"});
    git(directory, {"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid", "-c",
                    "commit.gpgsign=false", "commit", "-qm", "seed", "--allow-empty"});
    git(directory, {"remote", "add", "origin", "."});
    git(directory, {"update-ref", "refs/remotes/origin/main", "HEAD"});
    git(directory, {"update-ref", "refs/remotes/origin/release/team", "HEAD"});
}

QString branch(const QString& path) {
    return output(path, {"branch", "--show-current"}).value_or(QString{}).trimmed();
}

QJsonObject create(Fixture& fixture, const QString& path, const QString& goal = {}) {
    return fixture.host->handleCommand(
        request("team.create",
                {{"repository", path},
                 {"name", "Cart"},
                 {"goal", goal},
                 {"integration_branch", "release/team"},
                 {"plan", QJsonObject{{"leader", QJsonObject{{"provider", "claude"}}},
                                      {"developers", QJsonObject{{"provider", "codex"}}},
                                      {"reviewer", QJsonObject{{"provider", "claude"}}}}}}),
        "desktop-test");
}

QString leaderOf(const QJsonObject& result) {
    return result.value("team")
        .toObject()
        .value("members")
        .toArray()
        .at(0)
        .toObject()
        .value("session_id")
        .toString();
}

StoredSession executionOf(Fixture& fixture, const QString& id) {
    for (const auto& stored : fixture.journal->sessions())
        if (stored.id == id)
            return stored;
    return {};
}

QJsonObject turn(Fixture& fixture, const QString& sessionId, qint64 revision) {
    return fixture.host->handleCommand(
        request("session.start_turn",
                {{"prompt", "Check the checkout"}, {"expected_context_revision", revision}},
                sessionId, 1),
        "desktop-test");
}

QJsonObject switchTo(Fixture& fixture, const QString& sessionId, const QString& path) {
    return fixture.host->handleCommand(
        request("session.worktree.switch",
                {{"worktree_path", path}, {"expected_context_revision", 1}}, sessionId, 1),
        "desktop-test");
}

} // namespace

class TeamLeaderCheckoutTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void theLeaderUsesTheConfiguredBranchAtCreationAndTurnStart() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        seedRepository(repo);
        const auto created = create(fixture, repo, "Ship the cart");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QVERIFY(!leader.isEmpty());
        const auto initial = executionOf(fixture, leader);
        QCOMPARE(initial.contextRevision, 2);
        QCOMPARE(branch(initial.worktreePath), QStringLiteral("release/team"));
        QCOMPARE(branch(repo), QStringLiteral("main"));
        QTRY_COMPARE(fixture.count(leader, "turn.completed"), 1);

        git(initial.worktreePath, {"switch", "--detach"});
        const auto next = turn(fixture, leader, initial.contextRevision);
        QVERIFY2(next.value("ok").toBool(), qPrintable(text(next)));
        const auto selected = executionOf(fixture, leader);
        QVERIFY(selected.worktreePath != initial.worktreePath);
        QCOMPARE(branch(selected.worktreePath), QStringLiteral("release/team"));
        QCOMPARE(branch(repo), QStringLiteral("main"));
        QTRY_COMPARE(fixture.count(leader, "turn.completed"), 2);

        const QString other = fixture.directory.filePath("other");
        seedRepository(other);
        QCOMPARE(switchTo(fixture, leader, other).value("error_code").toString(),
                 QStringLiteral("team_integration_locked"));

        const QString ordinary = fixture.start("codex", "Ordinary conversation", {}, repo);
        QVERIFY(!ordinary.isEmpty());
        QTRY_COMPARE(fixture.count(ordinary, "turn.completed"), 1);
        const auto moved = switchTo(fixture, ordinary, other);
        QVERIFY2(moved.value("ok").toBool(), qPrintable(text(moved)));
        QCOMPARE(branch(other), QStringLiteral("main"));
    }

    void aDirtyOrUnpublishedCheckoutBlocksTheTurn_data() {
        QTest::addColumn<bool>("dirty");
        QTest::newRow("untracked file") << true;
        QTest::newRow("unpublished commit") << false;
    }

    void aDirtyOrUnpublishedCheckoutBlocksTheTurn() {
        QFETCH(bool, dirty);
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        seedRepository(repo);
        const auto created = create(fixture, repo);
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QVERIFY(!leader.isEmpty());
        const auto initial = executionOf(fixture, leader);
        const QString checkout = initial.worktreePath;
        git(checkout, {"switch", "-c", "topic"});
        QFile pending(checkout + "/pending");
        if (dirty) {
            QVERIFY(pending.open(QIODevice::WriteOnly));
            QCOMPARE(pending.write("my edits"), 8);
            pending.close();
        } else {
            git(checkout,
                {"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid", "-c",
                 "commit.gpgsign=false", "commit", "-qm", "private", "--allow-empty"});
        }
        const auto head = output(checkout, {"rev-parse", "HEAD"});
        const auto refused = turn(fixture, leader, initial.contextRevision);
        QCOMPARE(refused.value("error_code").toString(), QStringLiteral("team_checkout_blocked"));
        QVERIFY(
            refused.value("error_message")
                .toString()
                .contains(dirty ? QStringLiteral("uncommitted") : QStringLiteral("unpublished")));
        QCOMPARE(executionOf(fixture, leader).worktreePath, checkout);
        QCOMPARE(branch(checkout), QStringLiteral("topic"));
        QCOMPARE(output(checkout, {"rev-parse", "HEAD"}), head);
        QCOMPARE(pending.exists(), dirty);
        QCOMPARE(fixture.count(leader, "user.message"), 0);
    }

    void theLeaderFollowsBranchAndRepositoryChanges() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        seedRepository(repo);
        const auto created = create(fixture, repo);
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QVERIFY(!leader.isEmpty());
        const QString teamId = created.value("team").toObject().value("id").toString();

        git(repo, {"branch", "release/next"});
        const auto updated = fixture.host->handleCommand(
            request("team.update", {{"team_id", teamId}, {"integration_branch", "release/next"}}),
            "desktop-test");
        QVERIFY2(updated.value("ok").toBool(), qPrintable(text(updated)));
        QCOMPARE(branch(executionOf(fixture, leader).worktreePath), QStringLiteral("release/next"));
        QCOMPARE(branch(repo), QStringLiteral("main"));

        const QString nextRepo = fixture.directory.filePath("new-project");
        seedRepository(nextRepo);
        const QString checkout = fixture.directory.filePath("integration checkout");
        git(nextRepo, {"worktree", "add", "-b", "release/team", "--", checkout, "HEAD"});
        const auto moved = fixture.agents(leader, "agents.team_repository_set",
                                          {{"repository", nextRepo},
                                           {"integration_branch", "release/team"},
                                           {"reason", "The cart moved here."}});
        QVERIFY2(moved.value("ok").toBool(), qPrintable(text(moved)));
        const auto selected = executionOf(fixture, leader);
        QCOMPARE(selected.worktreePath, QFileInfo(checkout).canonicalFilePath());
        QCOMPARE(selected.contextRevision, 4);
        const auto next = turn(fixture, leader, selected.contextRevision);
        QVERIFY2(next.value("ok").toBool(), qPrintable(text(next)));
        QCOMPARE(branch(nextRepo), QStringLiteral("main"));
        QCOMPARE(branch(checkout), QStringLiteral("release/team"));
        QTRY_COMPARE(fixture.count(leader, "turn.completed"), 1);
    }
};

QTEST_GUILESS_MAIN(TeamLeaderCheckoutTest)
#include "TeamLeaderCheckoutTest.moc"
