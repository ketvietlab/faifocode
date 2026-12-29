// The owner's optional review of a plan before merging it
// (docs/decisions/2026-12-29-team-plan-review.md). A fake runtime and a fake remote; no network.
#include "TeamFakeHost.h"
#include "storage/LocalJournal.h"

#include <QFile>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace faifocode::daemon;
using namespace team_test;

namespace {

const QString planUrl = QStringLiteral("https://example.invalid/team/shop/pull/12");
const QString headA = QStringLiteral("89abcdef0123456789abcdef0123456789abcdef");
const QString headB = QStringLiteral("0123456789abcdef0123456789abcdef01234567");
const QString findingsReply = QStringLiteral(
    "plan.md:3 p2 the criteria are missing.\n\n```faifocode-findings-v1\n"
    "{\"version\":1,\"findings\":[{\"id\":\"f1\",\"severity\":\"p2\",\"impact\":\"preference\","
    "\"scope\":\"task\",\"close_when\":\"done\",\"mandatory_rule\":false}]}\n```\n"
    "Verdict: findings");

} // namespace

class TeamPlanReviewTest final : public QObject {
    Q_OBJECT

  private:
    QTemporaryDir directory_;
    FakeHost host_;
    std::unique_ptr<LocalJournal> journal_;
    std::unique_ptr<TeamCoordinator> teams_;
    qint64 team_{0};

    void open() {
        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), &host_);
        teams_->setQuietPeriod(60 * 60 * 1000);
        teams_->setPullRequestPeriod(60 * 60 * 1000, 0);
        teams_->load();
    }
    const Team& team() { return *teams_->team(team_); }
    void answerPlan(const QString& state, const QString& head = headA) {
        host_.pullRequests.insert(
            planUrl, {.state = state,
                      .error = {},
                      .headCommit = head,
                      .headBranch = team().planBranch(),
                      .baseBranch = QStringLiteral("integration"),
                      .url = planUrl,
                      .repositoryId = host_.completionRepository(team(), {}).value_or(QString{}),
                      .fromFork = false});
    }
    void openPlanning() {
        QVERIFY(teams_->update(team_, {{"planning", true}}, "user").ok());
        host_.branchPullRequests.insert(team().planBranch(), planUrl);
        answerPlan(QStringLiteral("open"));
    }
    // The error code, or the decision's id.
    QString offer(const QString& head = headA, const QString& session = QStringLiteral("lead")) {
        QString result;
        teams_->offerPlanReview(
            session, team().planNumber, head,
            [&result](const std::optional<TeamError>& error, const QString& id) {
                result = error ? error->code : id;
            });
        return result;
    }
    QString answer(const QString& id, const int choice) {
        const auto result = teams_->answerDecision(
            team_, id, std::as_const(team()).decision(id)->choices.at(choice), "user");
        return result.ok() ? QString{} : result.error->code;
    }
    // Sent from the outbox, on the next turn of the event loop.
    QList<TeamMessage> sent(const QString& kind) const {
        for (int turn = 0; turn < 5; ++turn)
            QCoreApplication::processEvents();
        return host_.of(kind);
    }
    QList<TeamMessage> reviews() const { return sent(QStringLiteral("review")); }
    qsizetype reports(const QString& words) const {
        return std::ranges::count_if(sent(QStringLiteral("team")), [&](const TeamMessage& message) {
            return message.toSession == "lead" && message.body.contains(words);
        });
    }
    void restart() {
        teams_.reset();
        open();
    }
    // The team as first stored with a review in this state: what a stop right there leaves.
    void keepFirstStored(const QString& state, QJsonObject& kept) {
        QObject::connect(teams_.get(), &TeamCoordinator::teamChanged, teams_.get(), [&, state] {
            const auto documents = journal_->teamDocuments();
            if (kept.isEmpty() && !documents.isEmpty() &&
                !teamFromJson(documents.first()).planReviews.isEmpty() &&
                teamFromJson(documents.first()).planReviews.last().state == state)
                kept = documents.first();
        });
    }
    // The engine stops there: nothing after that write happened.
    void restartFrom(const QJsonObject& kept) {
        QVERIFY(!kept.isEmpty());
        Team stored = teamFromJson(kept);
        const qint64 revision = team().revision;
        stored.revision = revision;
        teams_.reset();
        QVERIFY(journal_->saveTeam(team_, revision, toJson(stored), stored.memberSessions()));
        host_.messages.clear();
        open();
    }
    QString stateOf(const QString& head = headA) {
        QString state;
        for (const PlanReview& review : team().planReviews)
            if (review.head == head)
                state = review.state;
        return state;
    }
    void start(const bool withReviewer = true) {
        Team draft = standardTeam();
        if (!withReviewer)
            draft.members.removeIf([](const Member& m) { return m.role == role::reviewer; });
        draft.planningDocument = true;
        draft.planningByPullRequest = true;
        team_ = teams_->create(draft, "user").teamId;
        QVERIFY(team_ > 0);
        openPlanning();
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
        open();
    }

    void oneDecisionPerHeadWithTwoChoices() {
        start();
        QCOMPARE(offer(headA, "dev1"), QStringLiteral("role_forbidden"));
        QCOMPARE(offer(headB), QStringLiteral("stale_head"));
        const QString id = offer();
        QVERIFY2(id.startsWith("D-"), qPrintable(id));
        QCOMPARE(offer(), id);
        const Decision* decision = team().decision(id);
        QCOMPARE(decision->choices, QStringList({"Request review", "I'll review it myself"}));
        QCOMPARE(decision->recommended, QStringLiteral("Request review"));
        QVERIFY(decision->context.contains(planUrl));
        QVERIFY(decision->context.contains(headA.left(12)));
    }

    void theWireFixtureMatches() {
        QFile file(QFINDTESTDATA("fixtures/team-plan-review-v1.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto fixture = QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(fixture.value("capability").toString(), plan_review::capability);
        start();
        const QString id = offer();
        const auto wanted = fixture.value("decision").toObject();
        const auto decision = toJson(*team().decision(id));
        for (const QString& key : wanted.keys())
            QCOMPARE(decision.value(key), wanted.value(key));
        const auto record = fixture.value("plan_reviews").toArray().first().toObject();
        QCOMPARE(toJson(planReviewFromJson(record)), record);
    }

    void noReviewerNoDecision() {
        host_.add("lead", "claude");
        start(false);
        QCOMPARE(offer(), QStringLiteral("no_reviewer"));
        QVERIFY(team().decisions.isEmpty());
    }

    void onlyTheUserAnswersWithOneOfTheChoices() {
        start();
        const QString id = offer();
        for (const QString& actor : {"lead", "dev1", "rev"})
            QCOMPARE(teams_->answerDecision(team_, id, "Request review", actor).error->code,
                     QStringLiteral("role_forbidden"));
        QCOMPARE(teams_->answerDecision(team_, id, "Sure", "user").error->code,
                 QStringLiteral("invalid_choice"));
        QCOMPARE(teams_->withdrawDecision(team_, id, "no", "lead").error->code,
                 QStringLiteral("role_forbidden"));
    }

    void reviewingItMyselfStartsNothing() {
        start();
        const QString id = offer();
        const qsizetype sent = host_.messages.size();
        QCOMPARE(answer(id, 1), QString{});
        QCOMPARE(host_.messages.size(), sent);
        QCOMPARE(stateOf(), QStringLiteral("declined"));
        QCOMPARE(offer(), QStringLiteral("already_offered"));
    }

    void requestReviewSendsOneAndReturnsTheFindingsOnce() {
        start();
        QCOMPARE(answer(offer(), 0), QString{});
        QCOMPARE(reviews().size(), 1);
        const TeamMessage request = reviews().first();
        QCOMPARE(request.toSession, QStringLiteral("rev"));
        QVERIFY(request.expectReply);
        QVERIFY(request.body.contains(planUrl));
        QVERIFY(request.body.contains(headA));
        QVERIFY(request.body.contains(team().planBranch()));
        QVERIFY(teams_->reviewScope("rev", request.id));
        teams_->reviewFinished("rev", request.id, findingsReply, false, {});
        teams_->reviewFinished("rev", request.id, findingsReply, false, {});
        QCOMPARE(reports("criteria are missing"), 1);
        QCOMPARE(team().planReviews.last().findings, 1);
        QCOMPARE(stateOf(), QStringLiteral("reviewed"));
        // A new head is offered again; the engine starts no round by itself.
        answerPlan(QStringLiteral("open"), headB);
        QCOMPARE(reviews().size(), 1);
        QVERIFY(offer(headB).startsWith("D-"));
    }

    void aReplyWithoutVerdictIsAskedAgainThenReported() {
        start();
        QCOMPARE(answer(offer(), 0), QString{});
        teams_->reviewFinished("rev", reviews().last().id, "Looks fine.", false, {});
        QCOMPARE(reviews().size(), 2);
        teams_->reviewFinished("rev", reviews().last().id, "Looks fine.", false, {});
        QCOMPARE(reviews().size(), 2);
        QCOMPARE(stateOf(), QStringLiteral("no_verdict"));
        QCOMPARE(host_.messages.last().toSession, QStringLiteral("lead"));
    }

    void aBusyReviewerTakesThePlanAfterTheTaskReview() {
        start();
        QVERIFY(teams_->update(team_, {{"planning", false}}, "user").ok());
        QString task;
        (void)teams_->createTask(team_, {.title = "Cart", .lane = "Web"}, "lead", &task);
        QVERIFY(teams_->assignTask(team_, task, "dev1", "lead").ok());
        QVERIFY(teams_->moveTask(team_, task, state::inProgress, "dev1").ok());
        QVERIFY(teams_->moveTask(team_, task, state::inReview, "dev1").ok());
        QCOMPARE(reviews().size(), 1);
        openPlanning();
        QCOMPARE(answer(offer(), 0), QString{});
        QCOMPARE(reviews().size(), 1);
        QCOMPARE(stateOf(), QStringLiteral("queued"));
        teams_->reviewFinished("rev", reviews().first().id, "Verdict: no findings", true, {});
        QCOMPARE(reviews().size(), 2);
        QVERIFY(reviews().last().body.contains(headA));
        QCOMPARE(stateOf(), QStringLiteral("reviewing"));
    }

    void whatMovesThePlanOnCancelsTheReview_data() {
        QTest::addColumn<QString>("change");
        for (const char* change : {"head", "closed", "ended", "reviewer"})
            QTest::newRow(change) << QString::fromLatin1(change);
    }
    void whatMovesThePlanOnCancelsTheReview() {
        QFETCH(QString, change);
        host_.add("lead", "claude");
        start();
        const QString id = offer();
        if (change == "head") {
            answerPlan(QStringLiteral("open"), headB);
            teams_->checkPullRequests(team_);
        } else if (change == "closed") {
            answerPlan(QStringLiteral("closed"));
            teams_->checkPullRequests(team_);
        } else if (change == "ended") {
            QVERIFY(teams_->update(team_, {{"planning", false}}, "user").ok());
        } else {
            QVERIFY(teams_->removeMember(team_, "rev", "user").ok());
        }
        QCOMPARE(team().decision(id)->state, QStringLiteral("withdrawn"));
        QCOMPARE(stateOf(), QStringLiteral("cancelled"));
    }

    void refreshTeamIsRefusedWhileAPlanIsReviewed() {
        start();
        answer(offer(), 0);
        const auto blockers = teams_->refreshState(team_).value("blockers").toArray();
        QVERIFY(std::ranges::any_of(blockers, [](const QJsonValue& blocker) {
            return blocker.toObject().value("kind") == "plan_merging";
        }));
    }

    // F1
    void specDrivenPlanningStillEndsTheReviewOfAnOldHead() {
        start();
        Team stored = team();
        stored.planSdd = {{"revision", 1}, {"state", "checked"}, {"head", headA}};
        QVERIFY(
            journal_->saveTeam(team_, stored.revision, toJson(stored), stored.memberSessions()));
        restart();
        const QString id = offer();
        answerPlan(QStringLiteral("open"), headB);
        host_.pullRequests[planUrl].sddRound = team().planNumber;
        host_.pullRequests[planUrl].sddRevision = 1;
        teams_->checkPullRequests(team_);
        QCOMPARE(team().decision(id)->state, QStringLiteral("withdrawn"));
        QCOMPARE(stateOf(), QStringLiteral("cancelled"));
    }

    // F2: the answered review has no open decision to withdraw.
    void aMovedHeadStaysMovedAfterARestart() {
        start();
        const QString id = offer();
        // Settled first, so that the moved head is the only news below.
        teams_->checkPullRequests(team_);
        answer(id, 1);
        answerPlan(QStringLiteral("open"), headB);
        teams_->checkPullRequests(team_);
        // What a restart would read.
        QVERIFY(teamFromJson(journal_->teamDocuments().first()).planReviews.last().superseded);
    }

    // F3: a stop right after the write that records the request.
    void aStopAfterRecordingTheRequestStillSendsIt() {
        start();
        const QString id = offer();
        QJsonObject kept;
        keepFirstStored(QStringLiteral("reviewing"), kept);
        answer(id, 0);
        restartFrom(kept);
        QCOMPARE(reviews().size(), 1);
        QCOMPARE(stateOf(), QStringLiteral("reviewing"));
    }

    // F3: the same for the report to the leader.
    void aStopAfterRecordingTheVerdictStillReportsIt() {
        start();
        answer(offer(), 0);
        const QString request = reviews().first().id;
        QJsonObject kept;
        keepFirstStored(QStringLiteral("reviewed"), kept);
        teams_->reviewFinished("rev", request, "Verdict: no findings", true, {});
        restartFrom(kept);
        QCOMPARE(reports("no findings"), 1);
        restart();
        QCOMPARE(reports("no findings"), 1);
    }

    // F4
    void aCancelledRequestIsNeverSent() {
        start();
        answer(offer(), 0);
        answerPlan(QStringLiteral("open"), headB);
        teams_->checkPullRequests(team_);
        QCOMPARE(stateOf(), QStringLiteral("cancelled"));
        QVERIFY(reviews().isEmpty());
    }

    // F5: only the engine's record names the link of a decision.
    void theDecisionNamesThePlansPullRequest() {
        start();
        const QString id = offer();
        QCOMPARE(team().pullRequestOfDecision(id), planUrl);
        QCOMPARE(team().pullRequestOfDecision(QStringLiteral("D-99")), QString{});
    }

    // F6
    void aRequestThatCannotBeSentFreesTheReviewer() {
        start();
        host_.postError = QStringLiteral("journal_refused");
        host_.postErrorKind = QStringLiteral("review");
        answer(offer(), 0);
        QVERIFY(reviews().isEmpty());
        QCOMPARE(stateOf(), QStringLiteral("failed"));
        QVERIFY(!team().reviewingPlan("rev"));
        QCOMPARE(reports("journal_refused"), 1);
    }

    // F7
    void aReportThatCannotBeSentIsKeptAndSentLater() {
        start();
        answer(offer(), 0);
        const QString request = reviews().first().id;
        host_.postError = QStringLiteral("journal_refused");
        host_.postErrorKind = QStringLiteral("team");
        teams_->reviewFinished("rev", request, "Verdict: no findings", true, {});
        QCOMPARE(reports("no findings"), 0);
        QCOMPARE(team().outbox.size(), 1);
        const QString id = team().outbox.first().toObject().value("id").toString();
        host_.postError.clear();
        restart();
        QCOMPARE(reports("no findings"), 1);
        QCOMPARE(host_.of(QStringLiteral("team")).last().id, id);
    }

    // F8: a stop right after the write that releases what a pause held.
    void aStopWhileResumingKeepsTheRequest() {
        start();
        const QString id = offer();
        QVERIFY(teams_->update(team_, {{"paused", true}}, "user").ok());
        answer(id, 0);
        QVERIFY(reviews().isEmpty());
        QCOMPARE(team().held.size(), 1);
        QJsonObject kept;
        QObject::connect(teams_.get(), &TeamCoordinator::teamChanged, teams_.get(), [&] {
            const auto documents = journal_->teamDocuments();
            if (kept.isEmpty() && !documents.isEmpty() &&
                teamFromJson(documents.first()).held.isEmpty())
                kept = documents.first();
        });
        QVERIFY(teams_->update(team_, {{"paused", false}}, "user").ok());
        restartFrom(kept);
        QCOMPARE(reviews().size(), 1);
    }

    // F9: a start that marked the delivered request and stopped before storing the review.
    void aSecondStopWhileRecoveringStillRequeuesTheReview() {
        start();
        answer(offer(), 0);
        const QString id = reviews().first().id;
        AgentMessageRecord record;
        record.id = id;
        record.toSession = QStringLiteral("rev");
        record.kind = QStringLiteral("review");
        record.body = QStringLiteral("review");
        record.state = QStringLiteral("failed");
        record.error = QStringLiteral("daemon_restart");
        QVERIFY(journal_->insertAgentMessage(record));
        host_.messages.clear();
        restart();
        QCOMPARE(reviews().size(), 1);
        QVERIFY(reviews().first().id != id);
        QCOMPARE(stateOf(), QStringLiteral("reviewing"));
    }

    // F10: a report that waited is not sent once its head is gone.
    void aReportOfAnOldHeadIsNotSent_data() {
        QTest::addColumn<bool>("paused");
        QTest::newRow("retry") << false;
        QTest::newRow("resume") << true;
    }
    void aReportOfAnOldHeadIsNotSent() {
        QFETCH(bool, paused);
        start();
        answer(offer(), 0);
        const QString request = reviews().first().id;
        if (paused) {
            QVERIFY(teams_->update(team_, {{"paused", true}}, "user").ok());
        } else {
            host_.postError = QStringLiteral("journal_refused");
            host_.postErrorKind = QStringLiteral("team");
        }
        teams_->reviewFinished("rev", request, "Verdict: no findings", true, {});
        QCOMPARE(reports("no findings"), 0);
        answerPlan(QStringLiteral("open"), headB);
        teams_->checkPullRequests(team_);
        host_.postError.clear();
        if (paused)
            QVERIFY(teams_->update(team_, {{"paused", false}}, "user").ok());
        else
            restart();
        QCOMPARE(reports("no findings"), 0);
        QVERIFY(team().outbox.isEmpty());
        QVERIFY(team().held.isEmpty());
    }

    void aLateResultOfACancelledReviewIsIgnored() {
        start();
        QCOMPARE(answer(offer(), 0), QString{});
        const QString request = reviews().last().id;
        QVERIFY(teams_->update(team_, {{"planning", false}}, "user").ok());
        const qsizetype sent = host_.messages.size();
        teams_->reviewFinished("rev", request, findingsReply, false, {});
        QCOMPARE(host_.messages.size(), sent);
        QCOMPARE(stateOf(), QStringLiteral("cancelled"));
    }

    void aRestartKeepsTheReviewAndSendsNoSecondOne() {
        start();
        QCOMPARE(answer(offer(), 0), QString{});
        const QString request = reviews().last().id;
        teams_.reset();
        open();
        QCOMPARE(reviews().size(), 1);
        QCOMPARE(stateOf(), QStringLiteral("reviewing"));
        teams_->reviewFinished("rev", request, "Verdict: no findings", true, {});
        QCOMPARE(stateOf(), QStringLiteral("reviewed"));
        QCOMPARE(team().planReviews.last().findings, 0);
    }
};

QTEST_GUILESS_MAIN(TeamPlanReviewTest)
#include "TeamPlanReviewTest.moc"
