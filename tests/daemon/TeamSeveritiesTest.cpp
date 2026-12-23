// ADR 0132: a verdict without a readable faifocode-findings-v1 block is asked for its
// severities once, in the same round, so minor findings can take the developer's own path
// (developer_fixes_minor). A fake runtime; the last case runs the real broker with stand-in
// providers. No provider quota.
#include "AgentTestFixture.h"
#include "TeamFakeHost.h"
#include "storage/LocalJournal.h"
#include "teams/TeamCompletionPolicy.h"
#include "teams/TeamCoordinator.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <memory>

using namespace faifocode::daemon;
using namespace faifocode::daemon::teams;
using namespace team_test;

namespace {

const QString pullRequest = QStringLiteral("https://example.invalid/shop/pull/7");
const QString prose =
    QStringLiteral("- L1 (Low), web/cart.ts:4: the total is stale.\nVerdict: findings");

QJsonObject finding(const QString& severity = QStringLiteral("p2"),
                    const QString& impact = QStringLiteral("behavior"),
                    const bool mandatory = false) {
    return {{"id", "l1"},
            {"severity", severity},
            {"impact", impact},
            {"scope", "task"},
            {"close_when", "regression_passes"},
            {"mandatory_rule", mandatory}};
}

QString block(const QJsonArray& findings) {
    return "```faifocode-findings-v1\n" +
           QString::fromUtf8(QJsonDocument(QJsonObject{{"version", 1}, {"findings", findings}})
                                 .toJson(QJsonDocument::Compact)) +
           "\n```";
}

} // namespace

class TeamSeveritiesTest final : public QObject {
    Q_OBJECT

  private:
    QTemporaryDir directory_;
    FakeHost host_;
    std::unique_ptr<LocalJournal> journal_;
    std::unique_ptr<TeamCoordinator> teams_;
    qint64 team_{0};
    QString id_;
    const QString reviewed_{40, QLatin1Char('a')};
    const QString fix_{40, QLatin1Char('c')};

    const Team& team() const { return *teams_->team(team_); }
    const Task& task() const { return *team().task(id_); }
    // The review in flight, as the reviewer's turn answers it.
    QString request() const { return firstReviews(team()).message; }
    void answer(const QString& text, const QString& failure = {}) {
        teams_->reviewFinished("rev", request(), text, text.contains("Verdict: no findings"),
                               failure);
    }
    // The review messages to `session`: the reviewer's requests, or the findings a developer
    // gets back.
    QList<TeamMessage> sentTo(const QString& session) const {
        QList<TeamMessage> result;
        for (const TeamMessage& message : host_.of("review"))
            if (message.toSession == session)
                result.append(message);
        return result;
    }
    qsizetype asked() const { return sentTo("rev").size(); }
    bool met(const bool value) {
        return teams_
            ->updateTask(team_, id_,
                         {{"met", QJsonArray{QJsonObject{{"index", 0}, {"met", value}}}}}, "dev1")
            .ok();
    }
    // The developer commits `head` and hands the task back.
    TeamResult handBack(const QString& head) {
        host_.heads[task().branch] = head;
        return teams_->moveTask(team_, id_, state::inReview, "dev1");
    }
    // Finishes the review in flight and hands a new task to review, with the settings the team
    // has now.
    void startOver(const QString& url = {}) {
        answer("Fine.\nVerdict: no findings");
        QVERIFY(teams_
                    ->createTask(team_, {.title = "Total", .lane = "Web", .criteria = {"Adds"}},
                                 "lead", &id_)
                    .ok());
        QVERIFY(teams_->assignTask(team_, id_, "dev1", "lead").ok());
        QVERIFY(teams_->moveTask(team_, id_, state::inProgress, "dev1").ok());
        if (!url.isEmpty())
            QVERIFY(teams_->updateTask(team_, id_, {{"pull_request", url}}, "lead").ok());
        QVERIFY(met(true));
        // Each commit belongs to one task.
        QVERIFY(handBack(QString(40, QLatin1Char('b'))).ok());
        QCOMPARE(task().state, state::inReview);
    }
    int updates(const QString& kind, const QString& text = {}) const {
        int found = 0;
        for (const auto& update : journal_->teamUpdates(team_, false, 200))
            found += update.kind == kind && update.text.contains(text);
        return found;
    }
    const HistoryEntry* last(const QString& kind) const {
        const auto& history = task().history;
        const auto it = std::find_if(history.crbegin(), history.crend(),
                                     [&](const HistoryEntry& entry) { return entry.kind == kind; });
        return it == history.crend() ? nullptr : &*it;
    }
    void reload() {
        teams_.reset();
        journal_.reset();
        journal_ = std::make_unique<LocalJournal>(directory_.filePath("journal.sqlite3"));
        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), &host_);
        teams_->setQuietPeriod(3600000);
        teams_->load();
    }
    bool store(const QString& state) {
        return journal_->insertAgentMessage(
            {.id = request(),
             .chainId = request(),
             .toSession = "rev",
             .toGeneration = 1,
             .kind = "review",
             .expectReply = true,
             .state = state,
             .delivery = state == "delivered" ? QStringLiteral("auto") : QString{},
             .deliveredTurn = state == "delivered" ? 10 : 0,
             .createdAt = nowIso()});
    }
    // The kept verdict was recorded without severities: it blocks, in its round, and the team
    // is told why. Nobody is asked again.
    void verifyRecordedWithoutSeverities(const int round = 1) {
        QCOMPARE(task().state, state::inProgress);
        QCOMPARE(task().round, round);
        QVERIFY(request().isEmpty());
        QVERIFY(task().reviewFindings && task().reviewFindings->legacy);
        QCOMPARE(sentTo("dev1").size(), 1);
        QVERIFY(sentTo("dev1").last().body.contains("the total is stale"));
        QVERIFY(!sentTo("dev1").last().body.contains("without another review"));
        QCOMPARE(updates("verdict", "also when asked again, so every finding blocks"), 1);
    }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void init() {
        teams_.reset();
        journal_.reset();
        QFile::remove(directory_.filePath("journal.sqlite3"));
        host_ = {};
        for (const QString& id : {"lead", "dev1", "dev2"})
            host_.add(id);
        host_.add("rev", "claude");
        journal_ = std::make_unique<LocalJournal>(directory_.filePath("journal.sqlite3"));
        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), &host_);
        teams_->load();
        teams_->setQuietPeriod(3600000);
        team_ = teams_->create(standardTeam(), "user").teamId;
        QVERIFY(team().developerFixesMinor);
        QCOMPARE(team().mergePolicy, QStringLiteral("leader"));
        QVERIFY(teams_
                    ->createTask(team_, {.title = "Cart", .lane = "Web", .criteria = {"Adds one"}},
                                 "lead", &id_)
                    .ok());
        QVERIFY(teams_->assignTask(team_, id_, "dev1", "lead").ok());
        QVERIFY(teams_->moveTask(team_, id_, state::inProgress, "dev1").ok());
        QVERIFY(met(true));
        QVERIFY(handBack(reviewed_).ok());
        QCOMPARE(task().state, state::inReview);
        QCOMPARE(asked(), 1);
    }

    // The whole way of a small finding: a verdict in prose, one question for its severities,
    // the developer's fix on a new commit, Ready and offered to the leader. One review pass.
    void aMinorFindingWithoutABlockIsReadyAfterOnePass() {
        const QString first = request();
        answer(prose);
        QCOMPARE(task().state, state::inReview);
        QCOMPARE(task().round, 1);
        QCOMPARE(asked(), 2);
        const TeamMessage question = sentTo("rev").last();
        QCOMPARE(question.toSession, QStringLiteral("rev"));
        QCOMPARE(question.taskId, id_);
        QCOMPARE(question.id, request());
        QVERIFY(question.id != first);
        QVERIFY(question.expectReply);
        QVERIFY(question.body.contains(reviewed_));
        QVERIFY(question.body.contains("the total is stale"));
        QVERIFY(question.body.contains("Do not review again"));
        // Nothing for the leader or the developer yet, and no pass is counted for the question.
        QCOMPARE(updates("verdict"), 0);
        QVERIFY(sentTo("dev1").isEmpty());

        answer(block({finding()}));
        QCOMPARE(task().state, state::inProgress);
        QCOMPARE(task().round, 1);
        QCOMPARE(task().headCommit, reviewed_);
        QVERIFY(task().reviewFindings && !task().reviewFindings->legacy);
        QCOMPARE(task().reviewFindings->reviewer, QStringLiteral("rev"));
        QCOMPARE(sentTo("dev1").size(), 1);
        QCOMPARE(sentTo("dev1").last().toSession, QStringLiteral("dev1"));
        QVERIFY(sentTo("dev1").last().body.contains("the total is stale"));
        QVERIFY(sentTo("dev1").last().body.contains("without another review"));

        QVERIFY(handBack(fix_).ok());
        QCOMPARE(task().state, state::ready);
        QCOMPARE(task().round, 1);
        QCOMPARE(asked(), 2);
        QVERIFY(completion::valid(team(), task()));
        QVERIFY(task().mergeOffered);
        QCOMPARE(updates("merge_ready"), 1);
    }

    void aMalformedBlockIsAskedForToo() {
        QJsonObject noScope = finding();
        noScope.remove("scope");
        answer(block({noScope}) + "\n" + prose);
        QCOMPARE(asked(), 2);
        answer(block({finding()}));
        QVERIFY(handBack(fix_).ok());
        QCOMPARE(task().state, state::ready);
        QCOMPARE(task().round, 1);
    }

    // No findings needs no block. A broken one may name a finding, so it is asked for, and an
    // empty list answers it.
    void aCleanVerdictWithoutABlockIsNotAsked() {
        answer("Fine.\nVerdict: no findings");
        QCOMPARE(task().state, state::ready);
        QCOMPARE(asked(), 1);
    }
    void aCleanVerdictWithABrokenBlockIsReadyOnceItIsRead() {
        answer("```faifocode-findings-v1\n{oops\n```\nVerdict: no findings");
        QCOMPARE(task().state, state::inReview);
        QCOMPARE(asked(), 2);
        answer(block({}));
        QCOMPARE(task().state, state::ready);
        QCOMPARE(task().round, 1);
    }

    void aBlockInTheVerdictIsNotAskedForAgain() {
        answer(block({finding()}) + "\n" + prose);
        QCOMPARE(asked(), 1);
        QCOMPARE(task().state, state::inProgress);
        QVERIFY(handBack(fix_).ok());
        QCOMPARE(task().state, state::ready);
    }

    // Asked once. Whatever the answer is worth, the verdict is recorded and the task goes on.
    void anUnusableAnswerBlocksAsBefore() {
        QFETCH(QString, verdict);
        QFETCH(QString, reply);
        QFETCH(QString, failure);
        answer(verdict);
        QCOMPARE(asked(), 2);
        answer(reply, failure);
        verifyRecordedWithoutSeverities();
        QVERIFY(last("verdict")->text.contains("every finding blocks"));
        // The fix then needs the reviewer, as before.
        QVERIFY(handBack(fix_).ok());
        QCOMPARE(task().state, state::inReview);
        QCOMPARE(asked(), 3);
        QVERIFY(sentTo("rev").last().body.contains("(round 2 of 2)"));
    }
    void anUnusableAnswerBlocksAsBefore_data() {
        QTest::addColumn<QString>("verdict");
        QTest::addColumn<QString>("reply");
        QTest::addColumn<QString>("failure");
        const QString high = "- H1 (High), web/cart.ts:9: loses money.\n" + prose;
        QJsonObject noScope = finding("p1");
        noScope.remove("scope");
        QJsonObject strictRule = finding("p2", "behavior", true);
        strictRule.remove("scope");
        QTest::newRow("prose again") << prose << "It is only a low finding, p2." << "";
        QTest::newRow("malformed again") << prose << block({noScope}) << "";
        QTest::newRow("two blocks")
            << prose << block({finding()}) + "\n" + block({finding()}) << "";
        QTest::newRow("empty list") << prose << block({}) << "";
        QTest::newRow("empty reply") << prose << "" << "";
        QTest::newRow("no reply") << prose << "" << "no_reply";
        QTest::newRow("interrupted") << prose << "" << "turn_interrupted";
        QTest::newRow("a high finding made minor") << high << block({finding()}) << "";
        QTest::newRow("a p1 made minor")
            << block({noScope}) + "\n" + prose << block({finding()}) << "";
        QTest::newRow("a mandatory rule dropped")
            << block({strictRule}) + "\n" + prose << block({finding()}) << "";
    }

    // Only the answer to the question itself counts, and only once.
    void aLateAnswerChangesNothing() {
        const QString review = request();
        answer(prose);
        const QString question = request();
        teams_->reviewFinished("rev", review, "Verdict: no findings", true);
        QCOMPARE(task().state, state::inReview);
        QCOMPARE(request(), question);
        answer({}, "no_reply");
        teams_->reviewFinished("rev", question, block({finding()}), false);
        verifyRecordedWithoutSeverities();
    }

    // The question could not be stored for its reviewer.
    void aQuestionThatCannotBeSentRecordsTheVerdict() {
        host_.postError = "not now";
        answer(prose);
        QCOMPARE(task().state, state::inProgress);
        QCOMPARE(task().round, 1);
        QVERIFY(request().isEmpty());
        QCOMPARE(updates("verdict", "also when asked again"), 1);
    }

    void theQuestionFailingLaterRecordsTheVerdict() {
        answer(prose);
        teams_->severitiesRequestFailed("rev", "another", "stale_team_work");
        QCOMPARE(task().state, state::inReview);
        teams_->severitiesRequestFailed("rev", request(), "reviewer_unsupported");
        verifyRecordedWithoutSeverities();
    }
    // Only a question about severities ends this way; an ordinary review stays as it was.
    void anOrdinaryReviewIsNotEndedByAFailedDelivery() {
        const QString review = request();
        teams_->severitiesRequestFailed("rev", review, "reviewer_unsupported");
        QCOMPARE(task().state, state::inReview);
        QCOMPARE(request(), review);
    }

    void aRestartNeverLosesTheVerdict() {
        QFETCH(QString, stored);
        QFETCH(bool, waits);
        answer(prose);
        const QString question = request();
        if (!stored.isEmpty())
            QVERIFY(store(stored));
        reload();
        if (!waits) {
            verifyRecordedWithoutSeverities();
            if (stored == "delivered")
                QCOMPARE(journal_->agentMessage(question)->state, QStringLiteral("failed"));
            reload();
            QCOMPARE(updates("verdict"), 1);
            return;
        }
        // It is still on its way: its answer counts after the restart.
        QCOMPARE(task().state, state::inReview);
        QCOMPARE(request(), question);
        QCOMPARE(asked(), 2);
        answer(block({finding()}));
        QCOMPARE(task().state, state::inProgress);
        QVERIFY(!task().reviewFindings->legacy);
        QVERIFY(handBack(fix_).ok());
        QCOMPARE(task().state, state::ready);
        QCOMPARE(task().round, 1);
    }
    void aRestartNeverLosesTheVerdict_data() {
        QTest::addColumn<QString>("stored");
        QTest::addColumn<bool>("waits");
        QTest::newRow("its turn was running") << "delivered" << false;
        QTest::newRow("its answer was not recorded") << "answered" << false;
        QTest::newRow("it failed") << "failed" << false;
        QTest::newRow("it was never stored") << "" << false;
        QTest::newRow("queued") << "queued" << true;
        QTest::newRow("held") << "held" << true;
    }

    void aQuestionStillInTheOutboxIsSentAfterARestart() {
        teams_->setDeferSending(true);
        answer(prose);
        const QString question = request();
        QCOMPARE(asked(), 1);
        QVERIFY(!team().outbox.isEmpty());
        reload();
        QCOMPARE(task().state, state::inReview);
        QCOMPARE(request(), question);
        QTRY_COMPARE(asked(), 2);
        QCOMPARE(sentTo("rev").last().id, question);
        answer(block({finding()}));
        QCOMPARE(task().state, state::inProgress);
        QVERIFY(!task().reviewFindings->legacy);
    }

    void aPausedTeamAsksWhenItGoesOn() {
        QVERIFY(teams_->update(team_, {{"paused", true}}, "user").ok());
        answer(prose);
        QCOMPARE(task().state, state::inReview);
        QCOMPARE(asked(), 1);
        reload();
        QCOMPARE(task().state, state::inReview);
        QVERIFY(teams_->update(team_, {{"paused", false}}, "user").ok());
        QTRY_COMPARE(asked(), 2);
        answer(block({finding()}));
        QVERIFY(handBack(fix_).ok());
        QCOMPARE(task().state, state::ready);
    }

    // The kept verdict is the daemon's own state: clients never see it.
    void clientsDoNotReceiveTheKeptVerdict() {
        answer(prose);
        const auto stored = QJsonDocument(toJson(team())).toJson();
        QVERIFY(stored.contains("the total is stale"));
        const auto sent =
            QJsonDocument(teams_->teamJson(team()).value("reviews").toArray()).toJson();
        QVERIFY(!sent.contains("the total is stale"));
        QVERIFY(sent.contains(id_.toUtf8()));
    }

    // On a pull request the verdict is its one comment; the severities are the board's.
    void aPullRequestGetsTheVerdictOnce() {
        QVERIFY(teams_->update(team_, {{"review_place", "pull_request"}}, "user").ok());
        startOver(pullRequest);
        const auto before = asked();
        answer(prose);
        QCOMPARE(host_.comments.size(), 1);
        QCOMPARE(asked(), before + 1);
        // Kept through a restart with the comment it was posted as.
        QVERIFY(store("queued"));
        reload();
        answer(block({finding()}));
        QCOMPARE(host_.comments.size(), 1);
        QVERIFY(last("verdict")->data.value("comment_url").toString().startsWith(pullRequest));
        QCOMPARE(task().state, state::inProgress);
    }

    // Work handed over by its pull request alone names no commit a severity could be bound to:
    // nobody is asked for one, and the line says why the finding blocks.
    void aTaskWithoutAFullCommitIsNotAsked() {
        startOver(pullRequest);
        answer("Verdict: findings", "turn_interrupted");
        host_.heads[task().branch] = task().baseCommit;
        QVERIFY(teams_->moveTask(team_, id_, state::inProgress, "dev1").ok());
        QVERIFY(teams_->moveTask(team_, id_, state::inReview, "dev1").ok());
        QVERIFY(task().headCommit.isEmpty());
        const auto before = asked();
        answer(block({finding()}) + "\n" + prose);
        QCOMPARE(asked(), before);
        QCOMPARE(task().state, state::inProgress);
        QVERIFY(task().reviewFindings->legacy);
        QCOMPARE(updates("verdict", "names no full commit"), 1);
    }

    void anUnreadableBranchKeepsTheVerdictAndAChangedOneVoidsTheRound() {
        answer(prose);
        teams_->reviewTampered(
            "rev", request(),
            {QJsonObject{{"field", "worktree"}, {"before", "readable"}, {"after", "unreadable"}}});
        verifyRecordedWithoutSeverities();
        QVERIFY(handBack(fix_).ok());
        answer(prose);
        teams_->reviewTampered(
            "rev", request(),
            {QJsonObject{{"field", "head"}, {"before", "aaa"}, {"after", "bbb"}}});
        QCOMPARE(task().state, state::blocked);
        QCOMPARE(task().reviewBlock, QStringLiteral("review_tampered"));
        QVERIFY(request().isEmpty());
    }

    // The option does not reach these: the reviewer sees the fix, or the leader decides.
    void aFindingThatMustBeReviewedAgainIs() {
        QFETCH(bool, option);
        QFETCH(QJsonObject, graded);
        QFETCH(bool, sameCommit);
        if (!option)
            QVERIFY(teams_->update(team_, {{"developer_fixes_minor", false}}, "user").ok());
        answer(prose);
        answer(block({graded}));
        QCOMPARE(task().state, state::inProgress);
        QVERIFY(!task().reviewFindings->legacy);
        const auto before = asked();
        QVERIFY(handBack(sameCommit ? reviewed_ : fix_).ok());
        QCOMPARE(task().state, state::inReview);
        QCOMPARE(asked(), before + 1);
        QVERIFY(sentTo("rev").last().body.contains("(round 2 of 2)"));
        QVERIFY(!task().mergeOffered);
    }
    void aFindingThatMustBeReviewedAgainIs_data() {
        QTest::addColumn<bool>("option");
        QTest::addColumn<QJsonObject>("graded");
        QTest::addColumn<bool>("sameCommit");
        QTest::newRow("option off") << false << finding() << false;
        QTest::newRow("p0") << true << finding("p0") << false;
        QTest::newRow("p1") << true << finding("p1") << false;
        QTest::newRow("unknown severity") << true << finding("unknown") << false;
        QTest::newRow("unknown impact") << true << finding("p2", "unknown") << false;
        QTest::newRow("mandatory rule") << true << finding("p2", "behavior", true) << false;
        QTest::newRow("reviewed commit again") << true << finding() << true;
    }

    // One serious finding takes the minor ones along.
    void aSeriousFindingAmongMinorOnesIsReviewedAgain() {
        answer(prose);
        QJsonObject serious = finding("p1");
        serious["id"] = "h1";
        answer(block({finding(), serious}));
        QVERIFY(handBack(fix_).ok());
        QCOMPARE(task().state, state::inReview);
    }

    // The last allowed pass leaves none for the fix, which needs none.
    void theLastPassStillSendsAMinorFixToReady() {
        QVERIFY(teams_->update(team_, {{"max_rounds", 1}}, "user").ok());
        startOver();
        QVERIFY(sentTo("rev").last().body.contains("last review pass"));
        answer(prose);
        // A requirement is not kept on the task at the limit, so somebody has to fix it.
        answer(block({finding("p2", "requirement")}));
        QCOMPARE(task().state, state::inProgress);
        QCOMPARE(task().round, 1);
        QCOMPARE(updates("round_limit"), 0);
        const auto before = asked();
        QVERIFY(handBack(fix_).ok());
        QCOMPARE(task().state, state::ready);
        QCOMPARE(task().round, 1);
        QCOMPARE(asked(), before);
        QVERIFY(task().mergeOffered);
    }

    // The limit was lowered while the developer worked: its fix still needs no pass.
    void aLoweredLimitDoesNotStopAMinorFix() {
        answer(prose);
        answer(block({finding()}));
        QVERIFY(teams_->update(team_, {{"max_rounds", 1}}, "user").ok());
        QVERIFY(handBack(fix_).ok());
        QCOMPARE(task().state, state::ready);
    }

    // Ready without a reviewer needs every criterion met, so the developer hears it at once.
    void aFixWithAnOpenCriterionIsRefused() {
        answer(prose);
        answer(block({finding()}));
        QVERIFY(met(false));
        const TeamResult refused = handBack(fix_);
        QVERIFY(refused.error);
        QCOMPARE(refused.error->code, QStringLiteral("acceptance_incomplete"));
        QCOMPARE(task().state, state::inProgress);
        QCOMPARE(task().headCommit, reviewed_);
        QVERIFY(met(true));
        QVERIFY(handBack(fix_).ok());
        QCOMPARE(task().state, state::ready);
    }

    // The real broker: a question it cannot deliver ends, and the team hears of it.
    void aQuestionTheBrokerCannotDeliverReachesTheTeam() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        // A Codex conversation without Full access cannot review.
        const QString reviewer = fixture.start("codex", "reviewer");
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(reviewer, "turn.completed"), 1, 5000);
        FakeHost board;
        for (const QString& id : {"lead", "dev1", "dev2"})
            board.add(id);
        // It could review when the team was made.
        board.add(reviewer, "claude");
        fixture.host.reset();
        qint64 teamId = 0;
        QString taskId;
        QString question;
        {
            TeamCoordinator teams(fixture.journal.get(), &board);
            teams.load();
            teams.setQuietPeriod(3600000);
            Team team = standardTeam();
            for (Member& member : team.members)
                if (member.role == role::reviewer)
                    member.sessionId = reviewer;
            const TeamResult created = teams.create(team, "user");
            QVERIFY(created.ok());
            teamId = created.teamId;
            QVERIFY(teams
                        .createTask(teamId,
                                    {.title = "Cart", .lane = "Web", .criteria = {"Adds one"}},
                                    "lead", &taskId)
                        .ok());
            QVERIFY(teams.assignTask(teamId, taskId, "dev1", "lead").ok());
            QVERIFY(teams.moveTask(teamId, taskId, state::inProgress, "dev1").ok());
            QVERIFY(teams.moveTask(teamId, taskId, state::inReview, "dev1").ok());
            teams.reviewFinished(reviewer, firstReviews(*teams.team(teamId)).message, prose, false);
            question = firstReviews(*teams.team(teamId)).message;
            QVERIFY(!question.isEmpty());
        }
        QVERIFY(fixture.journal->insertAgentMessage({.id = question,
                                                     .chainId = question,
                                                     .toSession = reviewer,
                                                     .toGeneration = 1,
                                                     .kind = "review",
                                                     .expectReply = true,
                                                     .state = "queued",
                                                     .createdAt = nowIso()}));
        fixture.restart();
        QTRY_COMPARE_WITH_TIMEOUT(fixture.journal->agentMessage(question)->state,
                                  QStringLiteral("failed"), 5000);
        const auto told = [&] {
            const auto updates = fixture.journal->teamUpdates(teamId, false, 100);
            return std::any_of(updates.cbegin(), updates.cend(), [&](const auto& update) {
                return update.kind == "verdict" && update.taskId == taskId &&
                       update.text.contains("also when asked again");
            });
        };
        QTRY_VERIFY_WITH_TIMEOUT(told(), 5000);
    }
};

QTEST_GUILESS_MAIN(TeamSeveritiesTest)
#include "TeamSeveritiesTest.moc"
