// ADR 2026-12-29: the team's handover limit, looked at only after a compaction of the leader's
// context. Scripted fake providers only.
#include "AgentTestFixture.h"
#include "storage/LocalJournal.h"
#include "teams/LeaderHandover.h"

#include <QStandardPaths>
#include <QTest>

#include <memory>

using namespace faifocode::daemon;
namespace handover = faifocode::daemon::teams::handover;

class TeamHandoverLimitTest final : public QObject {
    Q_OBJECT

  private:
    std::unique_ptr<agent_test::Fixture> fixture_;
    QString teamId_;
    QString leader_;

    QJsonObject command(const QString& type, const QJsonObject& payload) {
        return fixture_->host->handleCommand(agent_test::request(type, payload), "desktop-test");
    }
    QJsonObject team() {
        return command("team.get", {{"team_id", teamId_}}).value("team").toObject();
    }
    QString state() { return team().value("leader_handover").toObject().value("state").toString(); }
    QJsonObject update(QJsonObject changes) {
        changes.insert("team_id", teamId_);
        return command("team.update", changes);
    }
    void change(const QJsonObject& changes) {
        const QJsonObject result = update(changes);
        QVERIFY2(result.value("ok").toBool(), qPrintable(agent_test::text(result)));
    }
    QJsonObject record() const {
        return fixture_->journal->teamDocuments().first().value("leader_compaction").toObject();
    }
    QString sessionState() const {
        for (const StoredSession& session : fixture_->journal->sessions())
            if (session.id == leader_)
                return session.state;
        return {};
    }
    bool ready() const { return sessionState() == QStringLiteral("ready"); }
    void touch(const QString& suffix, const QByteArray& content = {}) {
        QFile file(fixture_->claudeLog + suffix);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(content);
    }
    // One turn of the leader's, waited for to its end; a handover it leads to may start at once.
    void turn(const QString& prompt, const QString& provider = QStringLiteral("claude")) {
        const int turns = fixture_->count(leader_, "turn.completed");
        QVERIFY(!fixture_->start(provider, prompt, leader_).isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(fixture_->count(leader_, "turn.completed") > turns, 8000);
        QTRY_VERIFY_WITH_TIMEOUT(ready() || state() == handover::writing, 8000);
    }
    // A turn during which the provider compacted by itself; its size is told before that.
    void compacting() { turn("post-turn 90000 native"); }
    void expectsNone() {
        // Long enough for the handover timer to have run.
        QTest::qWait(300);
        QCOMPARE(state(), QString());
    }
    void expectsOne() {
        QTRY_COMPARE_WITH_TIMEOUT(state(), handover::writing, 8000);
        QCOMPARE(team().value("leader_handover").toObject().value("source").toString(),
                 handover::fromCompaction);
        QVERIFY(record().isEmpty());
    }

    void createTeam(const QString& leader) {
        const QJsonObject created = command(
            "team.create",
            {{"repository", fixture_->directory.path()},
             {"name", "Limit"},
             {"goal", "Ship it"},
             {"integration_branch", "integration"},
             {"plan", QJsonObject{{"leader", QJsonObject{{"provider", leader}}},
                                  {"developers", QJsonObject{{"count", 1}, {"provider", "claude"}}},
                                  {"reviewer", QJsonObject{{"provider", "claude"}}}}}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        teamId_ = created["team"]["id"].toString();
        leader_ = created["team"]["members"][0]["session_id"].toString();
        // A client that does not send the field leaves it off.
        QCOMPARE(created["team"]["leader_handover_tokens"].toInt(-1), 0);
        QTRY_VERIFY_WITH_TIMEOUT(fixture_->count(leader_, "turn.completed") >= 1, 8000);
        QTRY_VERIFY_WITH_TIMEOUT(ready(), 8000);
    }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void init() {
        fixture_ = std::make_unique<agent_test::Fixture>();
        QVERIFY(fixture_->open());
        touch(".hold-handover");
        createTeam("claude");
    }

    void cleanup() { fixture_.reset(); }

    void theLimitIsValidatedAndKept() {
        for (const int bad : {1, 49999, 1000001, 150000, 200000})
            QCOMPARE(update({{"leader_handover_tokens", bad}}).value("error_code").toString(),
                     QStringLiteral("invalid_payload"));
        change({{"leader_handover_tokens", 120000}});
        // Lowering the context limit alone to it or below is refused too.
        QVERIFY(!update({{"leader_compact_tokens", 120000}}).value("ok").toBool());
        QCOMPARE(team().value("leader_compact_tokens").toInt(), 150000);
        // With a Native leader there is no context limit to stay below.
        change({{"leader_compact_tokens", 0}, {"leader_handover_tokens", 200000}});
        fixture_->restart();
        QCOMPARE(team().value("leader_handover_tokens").toInt(), 200000);
        QVERIFY(!team().contains("leader_compaction"));
    }

    void withoutACompactionNothingHappens() {
        change({{"leader_handover_tokens", 80000}});
        turn("post-turn 140000 plain");
        expectsNone();
        QVERIFY(record().isEmpty());
    }

    void offIgnoresCompactions() {
        compacting();
        QVERIFY(record().isEmpty());
        turn("post-turn 140000 plain");
        expectsNone();
    }

    void theFirstSizeAfterACompactionDecides_data() {
        QTest::addColumn<int>("size");
        QTest::addColumn<bool>("handsOver");
        QTest::newRow("below") << 70000 << false;
        QTest::newRow("equal") << 80000 << false;
        QTest::newRow("above") << 80001 << true;
    }
    void theFirstSizeAfterACompactionDecides() {
        QFETCH(int, size);
        QFETCH(bool, handsOver);
        change({{"leader_handover_tokens", 80000}});
        compacting();
        // The size told before the compaction decides nothing.
        expectsNone();
        QVERIFY(!record().isEmpty());
        turn(QStringLiteral("post-turn %1 plain").arg(size));
        if (handsOver)
            expectsOne();
        else
            expectsNone();
        QVERIFY(record().isEmpty());
    }

    void theEnginesAndTheUsersCompactionsCount_data() {
        QTest::addColumn<bool>("byUser");
        QTest::newRow("context limit") << false;
        QTest::newRow("by the user") << true;
    }
    void theEnginesAndTheUsersCompactionsCount() {
        QFETCH(bool, byUser);
        change({{"leader_handover_tokens", 80000}});
        touch(".compact-size", "90000");
        if (byUser) {
            const QJsonObject asked = fixture_->host->handleCommand(
                agent_test::request("session.compact", {}, leader_, 1), "desktop-test");
            QVERIFY2(asked.value("ok").toBool(), qPrintable(agent_test::text(asked)));
        } else {
            QVERIFY(!fixture_->start("claude", "post-turn 160000 plain", leader_).isEmpty());
        }
        expectsOne();
    }

    void aFailedHandoverWaitsForTheNextCompaction() {
        change({{"leader_handover_tokens", 80000}});
        compacting();
        turn("post-turn 90000 plain");
        expectsOne();
        touch(".end-handover", "failed");
        QTRY_COMPARE_WITH_TIMEOUT(state(), handover::failed, 8000);
        QVERIFY(!team().value("leader_handover").toObject().value("error").toString().isEmpty());
        // The failed turn leaves the conversation failed, not ready; the next turn is taken.
        fixture_->restart();
        turn("post-turn 90000 plain");
        QTest::qWait(300);
        QCOMPARE(state(), handover::failed);
        // By hand it can still be asked.
        QVERIFY(command("team.leader_handover", {{"team_id", teamId_}}).value("ok").toBool());
    }

    // No second handover is queued behind the one that is writing.
    void aCompactionWhileTheNoteIsWrittenAsksNothing() {
        change({{"leader_handover_tokens", 80000}});
        touch(".compact-handover");
        compacting();
        turn("post-turn 90000 plain");
        expectsOne();
        QTest::qWait(300);
        QVERIFY(record().isEmpty());
        QCOMPARE(state(), handover::writing);
    }

    void aLimitChangedBeforeTheSizeWaitsForTheNextCompaction_data() {
        QTest::addColumn<bool>("offAndOn");
        QTest::newRow("lowered") << false;
        QTest::newRow("off and on again") << true;
    }
    void aLimitChangedBeforeTheSizeWaitsForTheNextCompaction() {
        QFETCH(bool, offAndOn);
        change({{"leader_handover_tokens", 100000}});
        compacting();
        if (offAndOn)
            change({{"leader_handover_tokens", 0}});
        change({{"leader_handover_tokens", 75000}});
        QVERIFY(record().isEmpty());
        turn("post-turn 90000 plain");
        expectsNone();
        compacting();
        turn("post-turn 90000 plain");
        expectsOne();
    }

    void aReadingStartedBeforeTheCompactionDoesNotDecide() {
        change({{"leader_handover_tokens", 80000}});
        compacting();
        touch(".stale-reading");
        turn("post-turn 140000 plain");
        expectsNone();
        QVERIFY(!record().isEmpty());
        QFile::remove(fixture_->claudeLog + ".stale-reading");
        turn("post-turn 90000 plain");
        expectsOne();
    }

    void aPlanningTeamHandsOverAfterwards() {
        change({{"leader_handover_tokens", 80000}});
        compacting();
        change({{"planning", true}});
        turn("post-turn 90000 plain");
        expectsNone();
        QCOMPARE(record().value("tokens").toInt(), 90000);
        change({{"planning", false}});
        expectsOne();
    }

    void codexTellsACompactionByItsMarker_data() {
        QTest::addColumn<QString>("behavior");
        QTest::addColumn<bool>("decidedInTheTurn");
        QTest::newRow("marker alone") << "marker" << false;
        QTest::newRow("marker and item") << "marker-both" << true;
    }
    void codexTellsACompactionByItsMarker() {
        QFETCH(QString, behavior);
        QFETCH(bool, decidedInTheTurn);
        fixture_ = std::make_unique<agent_test::Fixture>();
        QVERIFY(fixture_->open());
        createTeam("codex");
        change({{"leader_handover_tokens", 80000}});
        turn("post-turn 90000 " + behavior, "codex");
        if (decidedInTheTurn) {
            // The size after the marker was below, and the item is not a second compaction.
            QVERIFY(record().isEmpty());
            turn("post-turn 90000 plain", "codex");
            expectsNone();
        } else {
            QVERIFY(!record().isEmpty());
            QVERIFY(!fixture_->start("codex", "post-turn 90000 plain", leader_).isEmpty());
            QTRY_COMPARE_WITH_TIMEOUT(
                team().value("leader_handover").toObject().value("source").toString(),
                handover::fromCompaction, 8000);
        }
    }

    void aHandoverByHandAnswersTheCompactionThatWaits() {
        change({{"leader_handover_tokens", 80000}});
        compacting();
        change({{"paused", true}});
        turn("post-turn 90000 plain");
        QCOMPARE(record().value("tokens").toInt(), 90000);
        QVERIFY(command("team.leader_handover", {{"team_id", teamId_}}).value("ok").toBool());
        QVERIFY(record().isEmpty());
    }

    void aPausedTeamHandsOverAfterwards_data() {
        QTest::addColumn<int>("limitThen");
        QTest::addColumn<bool>("handsOver");
        QTest::newRow("kept") << 80000 << true;
        QTest::newRow("turned off") << 0 << false;
        QTest::newRow("raised") << 100000 << false;
    }
    void aPausedTeamHandsOverAfterwards() {
        QFETCH(int, limitThen);
        QFETCH(bool, handsOver);
        change({{"leader_handover_tokens", 80000}});
        compacting();
        change({{"paused", true}});
        turn("post-turn 90000 plain");
        expectsNone();
        // Once per compaction also across a restart.
        fixture_->restart();
        expectsNone();
        QCOMPARE(record().value("tokens").toInt(), 90000);
        change({{"leader_handover_tokens", limitThen}});
        change({{"paused", false}});
        if (handsOver) {
            expectsOne();
        } else {
            QTRY_VERIFY_WITH_TIMEOUT(record().isEmpty(), 8000);
            expectsNone();
        }
    }

    // A draft holds the team until the user answers it. In none of its states does the limit
    // ask for a second handover or write over it.
    void aCompactionWaitsForTheDraftTheUserHasNotAnswered_data() {
        QTest::addColumn<QString>("end");
        QTest::addColumn<bool>("refreshed");
        QTest::newRow("writing, discarded") << QString() << false;
        QTest::newRow("drafted, discarded") << QStringLiteral("completed") << false;
        QTest::newRow("failed, discarded") << QStringLiteral("failed") << false;
        QTest::newRow("drafted, refreshed") << QStringLiteral("completed") << true;
    }
    void aCompactionWaitsForTheDraftTheUserHasNotAnswered() {
        QFETCH(QString, end);
        QFETCH(bool, refreshed);
        const auto draft = [this] { return team().value("leader_handover").toObject(); };
        const auto waits = [&](const QString& at) {
            QTest::qWait(300);
            QCOMPARE(state(), at);
            QCOMPARE(draft().value("source").toString(), handover::fromRefreshDraft);
            QCOMPARE(record().value("tokens").toInt(), 90000);
        };
        change({{"leader_handover_tokens", 80000}});
        compacting();
        change({{"paused", true}});
        turn("post-turn 90000 plain");
        const QJsonObject asked =
            command("team.refresh_handover.prepare",
                    {{"team_id", teamId_}, {"expected_revision", team().value("revision")}});
        QVERIFY2(asked.value("ok").toBool(), qPrintable(agent_test::text(asked)));
        change({{"paused", false}});
        QTRY_COMPARE_WITH_TIMEOUT(state(), handover::writing, 8000);
        waits(handover::writing);
        if (!end.isEmpty()) {
            if (end == QStringLiteral("completed"))
                QVERIFY(
                    fixture_->agents(leader_, "agents.team_leader_handover", {{"note", "Rules"}})
                        .value("ok")
                        .toBool());
            touch(".end-handover", end.toUtf8());
            const QString at =
                end == QStringLiteral("completed") ? handover::drafted : handover::failed;
            QTRY_COMPARE_WITH_TIMEOUT(state(), at, 8000);
            QTRY_VERIFY_WITH_TIMEOUT(sessionState() != QStringLiteral("running"), 8000);
            waits(at);
            QFile::remove(fixture_->claudeLog + ".end-handover");
        }
        if (refreshed) {
            const QJsonObject done =
                command("team.refresh",
                        {{"team_id", teamId_},
                         {"expected_revision", team().value("revision")},
                         {"handover", QJsonObject{{"draft_id", draft().value("draft_id")},
                                                  {"revision", draft().value("revision")}}}});
            QVERIFY2(done.value("ok").toBool(), qPrintable(agent_test::text(done)));
            QTRY_VERIFY_WITH_TIMEOUT(record().isEmpty(), 8000);
            // The new context is not handed over for what the old one held.
            turn("post-turn 40000 plain");
            QTest::qWait(300);
            QVERIFY(state() != handover::requested && state() != handover::writing);
            QVERIFY(draft().value("source").toString() != handover::fromCompaction);
        } else {
            const QJsonObject dropped =
                command("team.refresh_handover.discard",
                        {{"team_id", teamId_}, {"draft_id", draft().value("draft_id")}});
            QVERIFY2(dropped.value("ok").toBool(), qPrintable(agent_test::text(dropped)));
            expectsOne();
        }
    }

    void aRestartBeforeTheSizeStillDecides() {
        change({{"leader_handover_tokens", 80000}});
        compacting();
        fixture_->restart();
        turn("post-turn 90000 plain");
        expectsOne();
    }

    void aLeaderAwaitingAReplyHandsOverAfterIt() {
        change({{"leader_handover_tokens", 80000}});
        compacting();
        // Its turn ends with a question, at 85000 tokens.
        turn("ask-approval");
        expectsNone();
        QCOMPARE(record().value("tokens").toInt(), 85000);
        turn("post-turn 85000 plain");
        expectsOne();
    }
};

QTEST_GUILESS_MAIN(TeamHandoverLimitTest)
#include "TeamHandoverLimitTest.moc"
