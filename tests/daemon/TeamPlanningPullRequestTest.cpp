// Planning by the leader's pull request
// (docs/decisions/2026-12-14-team-planning-by-pull-request.md): the owner opens planning, the
// leader's plan branch gets a pull request into the integration branch, and its merge ends planning
// and sends the leader to split the work. A fake runtime and a fake remote; no network.
#include "TeamFakeHost.h"
#include "storage/LocalJournal.h"

#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace faifocode::daemon;
using namespace team_test;

namespace {

const QString planUrl = QStringLiteral("https://example.invalid/shop/pull/12");
const QString mergeCommit = QStringLiteral("0123456789abcdef0123456789abcdef01234567");
const QString planHead = QStringLiteral("89abcdef0123456789abcdef0123456789abcdef");

} // namespace

class TeamPlanningPullRequestTest final : public QObject {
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
    QString task(const QString& title) {
        QString id;
        (void)teams_->createTask(team_, {.title = title, .lane = "Web"}, "lead", &id);
        return id;
    }
    void setPlanning(const bool planning) {
        QVERIFY(teams_->update(team_, {{"planning", planning}}, "user").ok());
    }
    void answerPlan(const QString& state, const QString& head = planHead,
                    const QString& base = QStringLiteral("integration"),
                    const QString& branch = {}) {
        host_.pullRequests.insert(
            planUrl, {.state = state,
                      .mergeCommit = state == QStringLiteral("merged") ? mergeCommit : QString{},
                      .error = {},
                      .headCommit = head,
                      .headBranch = branch.isEmpty() ? team().planBranch() : branch,
                      .baseBranch = base,
                      .url = planUrl,
                      .repositoryId = host_.completionRepository(team(), {}).value_or(QString{}),
                      .fromFork = false});
    }
    QStringList planNotes(const bool actionable) {
        QStringList notes;
        for (const TeamUpdateRecord& update : journal_->teamUpdates(team_, false, 300))
            if (update.kind == QStringLiteral("planning_pull_request") &&
                update.actionable == actionable)
                notes.append(update.text);
        return notes;
    }
    int updates(const QString& kind) {
        int count = 0;
        for (const TeamUpdateRecord& update : journal_->teamUpdates(team_, false, 300))
            count += update.kind == kind ? 1 : 0;
        return count;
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
        Team draft = standardTeam();
        draft.goal = QStringLiteral("Ship the checkout");
        draft.planningDocument = true;
        draft.planningByPullRequest = true;
        team_ = teams_->create(draft, "user").teamId;
        QVERIFY(team_ > 0);
    }

    // The owner opens planning: work already started goes on, new work waits, and the leader
    // creates no task until the plan merges.
    void openingPlanningHoldsOnlyUnstartedWork() {
        const QString running = task("Cart");
        const QString waiting = task("Checkout");
        QVERIFY(teams_->assignTask(team_, running, "dev1", "lead").ok());
        QVERIFY(teams_->moveTask(team_, running, state::inProgress, "dev1").ok());

        setPlanning(true);
        QVERIFY(team().planningPullRequestOpen());
        QCOMPARE(team().planNumber, 1);
        QCOMPARE(team().planBranch(), QStringLiteral("team/%1/plan-1").arg(team_));
        QCOMPARE(updates("planning_started"), 1);

        QCOMPARE(
            teams_->createTask(team_, {.title = "Search"}, "lead").error.value_or(TeamError{}).code,
            QStringLiteral("team_planning"));
        QCOMPARE(
            teams_->assignTask(team_, waiting, "dev2", "lead").error.value_or(TeamError{}).code,
            QStringLiteral("team_planning"));
        QVERIFY(!team().planningHolds(*team().task(running)));
        QVERIFY(teams_->moveTask(team_, running, state::inReview, "dev1").ok());

        // Ending planning by hand releases the board, as before.
        setPlanning(false);
        QVERIFY(!team().planningPullRequestOpen());
        QVERIFY(teams_->assignTask(team_, waiting, "dev2", "lead").ok());
        // A new planning gets the next branch.
        setPlanning(true);
        QCOMPARE(team().planBranch(), QStringLiteral("team/%1/plan-2").arg(team_));
    }

    // The plan branch's pull request is found, watched, and its merge ends planning and sends
    // the leader to split the plan into tasks.
    void theMergedPlanEndsPlanningAndWakesTheLeader() {
        setPlanning(true);
        QTRY_VERIFY(!host_.messages.isEmpty() &&
                    host_.messages.last().body.contains(team().planBranch()));
        const QString branch = team().planBranch();
        teams_->checkPullRequests(team_);
        QVERIFY(host_.linkAsks.contains("plan"));
        QVERIFY(team().planPullRequest.isEmpty());

        host_.branchPullRequests.insert(branch, planUrl);
        teams_->setPullRequestPeriod(60 * 60 * 1000, 0);
        teams_->checkPullRequests(team_);
        QCOMPARE(team().planPullRequest, planUrl);
        QCOMPARE(updates("planning_pull_request"), 1);

        answerPlan("open");
        teams_->checkPullRequests(team_);
        QVERIFY(team().planningPullRequestOpen());

        host_.messages.clear();
        answerPlan("merged");
        teams_->checkPullRequests(team_);
        QVERIFY(!team().planning);
        QCOMPARE(team().planMergeCommit, mergeCommit);
        QCOMPARE(team().planHead, planHead);
        QCOMPARE(updates("planning_ended"), 1);
        const auto told = [this] {
            for (const TeamMessage& message : host_.messages)
                if (message.toSession == "lead" && message.body.contains(planUrl) &&
                    message.body.contains("team_task_create"))
                    return true;
            return false;
        };
        QTRY_VERIFY(told());

        // Planning stays closed after a restart, and the leader may now split the work.
        teams_.reset();
        open();
        QVERIFY(!team().planning);
        QCOMPARE(team().planPullRequest, planUrl);
        QVERIFY(!task("Search").isEmpty());
    }

    // A closed pull request, or one that is not from the plan branch into the integration
    // branch, is not the plan: planning stays open and the next one is looked for.
    void onlyTheMergedPlanBranchEndsPlanning() {
        setPlanning(true);
        host_.branchPullRequests.insert(team().planBranch(), planUrl);
        teams_->checkPullRequests(team_);
        QCOMPARE(team().planPullRequest, planUrl);

        answerPlan("merged", planHead, QStringLiteral("main"));
        teams_->checkPullRequests(team_);
        QVERIFY(team().planning);
        QVERIFY(team().planPullRequest.isEmpty());

        teams_->checkPullRequests(team_);
        QCOMPARE(team().planPullRequest, planUrl);
        answerPlan("closed");
        teams_->checkPullRequests(team_);
        QVERIFY(team().planning);
        QVERIFY(team().planPullRequest.isEmpty());
    }

    // A fork, or another repository, can have a branch of the plan's name.
    void aPlanFromAnotherRepositoryDoesNotEndPlanning_data() {
        QTest::addColumn<bool>("fork");
        QTest::newRow("a fork's branch") << true;
        QTest::newRow("another repository") << false;
    }
    void aPlanFromAnotherRepositoryDoesNotEndPlanning() {
        QFETCH(bool, fork);
        setPlanning(true);
        host_.branchPullRequests.insert(team().planBranch(), planUrl);
        teams_->checkPullRequests(team_);
        QCOMPARE(team().planPullRequest, planUrl);
        answerPlan("merged");
        host_.pullRequests[planUrl].fromFork = fork;
        if (!fork)
            host_.pullRequests[planUrl].repositoryId = QStringLiteral("another");
        host_.branchPullRequests.clear();
        teams_->checkPullRequests(team_);
        QVERIFY(team().planningPullRequestOpen());
        QVERIFY(team().planPullRequest.isEmpty());
        QVERIFY(team().planMergeCommit.isEmpty());
        QVERIFY(planNotes(true).join(' ').contains("not from a branch of this team's repository"));
    }

    // The check worker reads the origin with the answer, so applying it starts no git.
    void theAnswerForThePlanCarriesItsOrigin() {
        setPlanning(true);
        host_.branchPullRequests.insert(team().planBranch(), planUrl);
        teams_->checkPullRequests(team_);
        answerPlan("open");
        const int reads = host_.gitReads;
        teams_->checkPullRequests(team_);
        QCOMPARE(host_.gitReads, reads);
        QCOMPARE(team().planPullRequest, planUrl);

        // One read for the checkout the team has left is not compared.
        answerPlan("merged");
        host_.checkoutOfBefore = QStringLiteral("/before");
        teams_->checkPullRequests(team_);
        QVERIFY(team().planningPullRequestOpen());
        QCOMPARE(team().planPullRequest, planUrl);
        host_.checkoutOfBefore.clear();
        teams_->checkPullRequests(team_);
        QVERIFY(!team().planning);
    }

    // An answer without the commit or the source is not taken as the plan, and is said once.
    void aMergedPlanWithMissingFactsWaitsAndIsSaidOnce() {
        setPlanning(true);
        host_.branchPullRequests.insert(team().planBranch(), planUrl);
        teams_->checkPullRequests(team_);
        answerPlan("merged");
        host_.pullRequests[planUrl].fromFork.reset();
        teams_->checkPullRequests(team_);
        teams_->checkPullRequests(team_);
        QVERIFY(team().planningPullRequestOpen());
        QCOMPARE(planNotes(true).filter("GitHub did not say").size(), 1);
        answerPlan("merged", {});
        teams_->checkPullRequests(team_);
        QVERIFY(team().planningPullRequestOpen());
        // A Git that does not answer is not another repository.
        answerPlan("merged");
        host_.unansweredOrigin = true;
        teams_->checkPullRequests(team_);
        QCOMPARE(team().planPullRequest, planUrl);
        QVERIFY(team().planningPullRequestOpen());
        host_.unansweredOrigin = false;
        teams_->checkPullRequests(team_);
        QVERIFY(!team().planning);
    }

    void aPlanWithoutAMatchingPullRequestTellsTheLeaderOnce() {
        setPlanning(true);
        const QString branch = team().planBranch();
        host_.linkProblems.insert(branch, "unanswered");
        teams_->checkPullRequests(team_);
        QCOMPARE(planNotes(false).size(), 1);
        host_.linkProblems.insert(branch, "Two are open.");
        teams_->checkPullRequests(team_);
        teams_->checkPullRequests(team_);
        host_.linkProblems.insert(branch, "unanswered");
        teams_->checkPullRequests(team_);
        host_.linkProblems.insert(branch, "Two are open.");
        teams_->checkPullRequests(team_);
        QCOMPARE(planNotes(true),
                 QStringList{"The plan has no linked pull request. Two are open."});
        QVERIFY(team().planPullRequest.isEmpty());
        host_.linkProblems.clear();
        host_.branchPullRequests.insert(branch, planUrl);
        teams_->checkPullRequests(team_);
        QCOMPARE(team().planPullRequest, planUrl);
    }

    // An answer about another origin than the repository has now is not the plan's.
    void anAnswerForTheOriginOfBeforeIsDropped() {
        setPlanning(true);
        host_.branchPullRequests.insert(team().planBranch(), planUrl);
        host_.holdLinks = true;
        teams_->checkPullRequests(team_);
        host_.movedOrigin = QStringLiteral("another");
        host_.holdLinks = false;
        host_.answer();
        QVERIFY(team().planPullRequest.isEmpty());
        host_.movedOrigin.clear();
        teams_->checkPullRequests(team_);
        QCOMPARE(team().planPullRequest, planUrl);
    }

    // The Markdown plan is read-only now.
    void theMarkdownPlanIsReadOnly() {
        QCOMPARE(
            teams_->savePlanDocument(team_, 0, "# Plan", "user").error.value_or(TeamError{}).code,
            QStringLiteral("plan_read_only"));
    }
};

QTEST_GUILESS_MAIN(TeamPlanningPullRequestTest)
#include "TeamPlanningPullRequestTest.moc"
