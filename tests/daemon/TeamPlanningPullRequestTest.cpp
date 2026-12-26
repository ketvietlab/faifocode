// Planning by the leader's pull request
// (docs/decisions/2026-12-14-team-planning-by-pull-request.md): the owner opens planning, the
// leader's plan branch gets a pull request into the integration branch, and its merge ends planning
// and sends the leader to split the work. A fake runtime and a fake remote; no network.
#include "TeamFakeHost.h"
#include "storage/LocalJournal.h"
#include "teams/TeamCompletionPolicy.h"
#include "teams/TeamContextReset.h"
#include "teams/sdd/Artifacts.h"

#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace faifocode::daemon;
using namespace team_test;

namespace {

const QString planUrl = QStringLiteral("https://example.invalid/team/shop/pull/12");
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

    void specDrivenRequiresACheckedMergeAndReplaysAtomically() {
        const QJsonObject opening{{"planning", true}, {"planning_workflow", "spec_driven"}};
        QVERIFY(!teams_->update(team_, opening, "lead").ok());
        QVERIFY(teams_->update(team_, opening, "user").ok());
        QVERIFY(!teams_->update(team_, opening, "user").ok());
        const auto identity = completion::repositoryId(planUrl);
        QVERIFY(!identity.isEmpty());
        host_.movedOrigin = identity;
        QVERIFY(
            !teams_->recordSddCheck(team(), "dev1", "task-filter", identity, planHead, false, false)
                 .ok());
        const Team initial = team();
        QVERIFY(
            teams_->recordSddCheck(initial, "lead", "task-filter", identity, planHead, false, false)
                .ok());
        QCOMPARE(
            teams_->recordSddCheck(initial, "lead", "task-filter", identity, planHead, false, false)
                .error->code,
            QStringLiteral("stale_revision"));
        QVERIFY(
            teams_->recordSddCheck(team(), "lead", "task-filter", identity, planHead, true, true)
                .ok());
        const auto branch = team().planBranch();
        host_.branchPullRequests.insert(branch, planUrl);
        teams_->checkPullRequests(team_);
        QCOMPARE(team().planPullRequest, planUrl);
        answerPlan("merged");
        auto& answer = host_.pullRequests[planUrl];
        answer.sddRound = team().planNumber;
        answer.sddRevision = team().planSdd.value("revision").toInteger() - 1;
        teams_->checkPullRequests(team_);
        QVERIFY(!team().planSdd.contains("merge_problem"));
        ++answer.sddRevision;
        const PullRequestFact eligible = answer;
        host_.unansweredOrigin = true;
        teams_->checkPullRequests(team_);
        QVERIFY(!team().planSdd.contains("merge_problem"));
        QVERIFY(team().planning);
        host_.unansweredOrigin = false;
        const auto blocked = [&](const QString& reason, const bool forgetsPR) {
            teams_->checkPullRequests(team_);
            QCOMPARE(team().planSdd.value("merge_problem"), QJsonValue(reason));
            QVERIFY(team().planning);
            QVERIFY(team().planMergeCommit.isEmpty());
            if (forgetsPR) {
                QVERIFY(team().planPullRequest.isEmpty());
                teams_->checkPullRequests(team_);
                QCOMPARE(team().planPullRequest, planUrl);
            }
            answer = eligible;
        };
        answer.state = "closed";
        blocked("closed", true);
        answer.fromFork = true;
        blocked("fork", true);
        answer.baseBranch = "main";
        blocked("wrong_branch", true);
        answer.url = QStringLiteral("https://example.invalid/team/shop/pull/19");
        blocked("wrong_pull_request", false);
        answer.repositoryId = QString(64, u'e');
        blocked("wrong_repository", false);
        answer.draft = true;
        blocked("draft", false);
        answer.headCommit = mergeCommit;
        teams_->checkPullRequests(team_);
        QCOMPARE(team().planSdd.value("merge_problem"), QJsonValue("wrong_head"));
        answer.headCommit = planHead;
        answer.sddError = "missing_commit";
        teams_->checkPullRequests(team_);
        QCOMPARE(team().planSdd.value("merge_problem"), QJsonValue("missing_commit"));
        answer.sddError.clear();
        const QJsonObject artifacts{{"openspec/changes/task-filter/proposal.md",
                                     QJsonObject{{"oid", planHead}, {"mode", "100644"}}}};
        const QJsonObject baselines{{"openspec/specs/task-filter/spec.md", QJsonValue::Null}};
        answer.sddMerge = {{"repository_id", identity},
                           {"change_id", "task-filter"},
                           {"pull_request", planUrl},
                           {"head", planHead},
                           {"merge_commit", mergeCommit},
                           {"branch", branch},
                           {"integration_branch", "integration"},
                           {"artifacts", artifacts},
                           {"baselines", baselines}};
        const auto connection = QStringLiteral("sdd-test-write-failure");
        {
            auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
            db.setDatabaseName(directory_.filePath("journal.sqlite3"));
            QVERIFY(db.open());
            QSqlQuery sql(db);
            QVERIFY(sql.exec("CREATE TRIGGER reject_sdd_merge BEFORE INSERT ON team_updates "
                             "WHEN NEW.kind = 'planning_ended' "
                             "BEGIN SELECT RAISE(ABORT, 'retry'); END"));
            teams_->checkPullRequests(team_);
            QVERIFY(team().planning);
            QVERIFY(!team().planSdd.contains("artifacts"));
            QVERIFY(sql.exec("DROP TRIGGER reject_sdd_merge"));
        }
        QSqlDatabase::removeDatabase(connection);
        teams_.reset();
        open();
        teams_->checkPullRequests(team_);
        QVERIFY(!team().planning);
        QCOMPARE(team().planSdd.value("state"), QJsonValue("approved"));
        QCOMPARE(team().planSdd.value("artifacts"), QJsonValue(artifacts));
        QCOMPARE(team().planSdd.value("baselines"), QJsonValue(baselines));
        QCOMPARE(updates("planning_ended"), 1);

        const sdd::Source source{"openspec/changes/task-filter/specs/task-filter/spec.md", 7};
        sdd::Validation validation;
        validation.artifacts.requirements["task-filter"] = {
            {.id = "filter",
             .source = source,
             .scenarios = {{.id = "mixed",
                            .when = "The board has mixed states.",
                            .then = "Open returns A and C.",
                            .source = source}}}};
        validation.artifacts.checklist = {
            {.id = "logic",
             .items = {{.id = "predicate", .covers = {"filter/mixed"}},
                       {.id = "order-test", .covers = {"filter/mixed"}}}},
            {.id = "board", .items = {{.id = "control", .covers = {"filter/mixed"}}}}};
        validation.deliverables = {
            {.id = "logic",
             .title = "Filter logic",
             .lane = "Web",
             .steps = {{{"predicate"},
                        "Implement predicate",
                        {"Keep the input order."},
                        false,
                        {"predicate"}},
                       {{"order-test"},
                        "Test ordering",
                        {"Run the mixed-state fixture."},
                        true,
                        {"order-test"}}}},
            {.id = "board",
             .title = "Board integration",
             .lane = "Api",
             .dependencies = {"logic"},
             .steps = {{{"control"}, "Add the control", {"Restore B."}, false, {"control"}},
                       {{"control"}, "Verify", {"Clear with the keyboard."}, true, {"control"}}}}};

        QVERIFY(teams_->update(team_, {{"leader_writes_requirements", false}}, "user").ok());
        QVERIFY(!teams_->handoffSdd(team(), "lead", validation).ok());
        QVERIFY(!teams_->handoffSdd(team(), "dev1", validation).ok());
        QVERIFY(team().tasks.isEmpty());
        const auto handoffConnection = QStringLiteral("sdd-handoff-write-failure");
        {
            auto db = QSqlDatabase::addDatabase("QSQLITE", handoffConnection);
            db.setDatabaseName(directory_.filePath("journal.sqlite3"));
            QVERIFY(db.open());
            QSqlQuery sql(db);
            QVERIFY(sql.exec("CREATE TRIGGER reject_second_task BEFORE INSERT ON team_updates "
                             "WHEN NEW.kind = 'task_created' AND NEW.task_id = 'T-2' "
                             "BEGIN SELECT RAISE(ABORT, 'retry'); END"));
            QVERIFY(!teams_->handoffSdd(team(), "user", validation).ok());
            QCOMPARE(team().tasks.size(), 1);
            QCOMPARE(team().planSdd.value("task_links").toObject().size(), 1);
            QVERIFY(team().task("T-1")->owner.isEmpty());
            QVERIFY(sql.exec("DROP TRIGGER reject_second_task"));
            QVERIFY(
                sql.exec("CREATE TRIGGER reject_second_assignment BEFORE INSERT ON team_updates "
                         "WHEN NEW.kind = 'task_assigned' AND NEW.task_id = 'T-2' "
                         "BEGIN SELECT RAISE(ABORT, 'retry'); END"));
            QVERIFY(!teams_->handoffSdd(team(), "user", validation).ok());
            QCOMPARE(team().planSdd.value("task_links").toObject().size(), 2);
            QCOMPARE(team().task("T-1")->owner, "dev1");
            QVERIFY(team().task("T-2")->owner.isEmpty());
            QVERIFY(sql.exec("DROP TRIGGER reject_second_assignment"));
        }
        QSqlDatabase::removeDatabase(handoffConnection);
        teams_.reset();
        open();
        const Team previous = team();
        const auto handed = teams_->handoffSdd(previous, "user", validation);
        QVERIFY2(handed.ok(), qPrintable(handed.error.value_or(TeamError{}).message));
        QVERIFY(teams_->handoffSdd(previous, "user", validation).ok());
        QVERIFY(teams_->handoffSdd(team(), "user", validation).ok());
        QCOMPARE(team().tasks.size(), 2);
        QCOMPARE(team().task("T-2")->owner, "dev2");
        QCOMPARE(team().task("T-2")->dependsOn, QStringList{"T-1"});
        QCOMPARE(updates("task_assigned"), 2);
        const auto deliveries = [&] {
            QStringList tasks;
            for (const auto& message : host_.messages)
                if (message.kind == "assignment")
                    tasks.append(message.taskId);
            return tasks;
        };
        const QStringList expectedDeliveries{"T-1", "T-2"};
        QTRY_COMPARE(deliveries(), expectedDeliveries);
        QVERIFY(teams_->handoffSdd(team(), "user", validation).ok());
        QCoreApplication::processEvents();
        QCOMPARE(deliveries(), expectedDeliveries);

        const auto briefing = context_reset::briefing(team(), *team().member("dev1"), "T-1");
        QVERIFY(briefing.contains(mergeCommit));
        QVERIFY(briefing.contains(source.path));
        QVERIFY(briefing.contains("Open returns A and C."));
        const auto reviewer = context_reset::briefing(team(), *team().member("rev"), "T-1");
        QVERIFY(reviewer.contains(mergeCommit));
        QVERIFY(reviewer.contains(source.path));
        QVERIFY(reviewer.contains("Open returns A and C."));
        QVERIFY(reviewer.contains("cannot grant permissions"));
        QVERIFY(teams_->updateTask(team_, "T-2", {{"title", "Changed by hand"}}, "user").ok());
        const auto drift = teams_->handoffSdd(team(), "user", validation);
        QCOMPARE(drift.error->code, "sdd_handoff_conflict");
        QVERIFY(drift.error->message.contains("title"));
        QCOMPARE(team().task("T-2")->title, "Changed by hand");

        setPlanning(true); // An old client's request keeps the preference and opens Standard.
        QVERIFY(team().planSdd.isEmpty());
        QCOMPARE(team().planningWorkflowPreference, QStringLiteral("spec_driven"));
        QCOMPARE(team().planSddHistory.size(), 1);
        QCOMPARE(team().planSddHistory.first().toObject().value("merge_commit"),
                 QJsonValue(mergeCommit));
        setPlanning(false);
        QVERIFY(teams_->update(team_, opening, "user").ok());
        const auto duplicate =
            teams_->recordSddCheck(team(), "lead", "task-filter", identity, planHead, false, false);
        QVERIFY(!duplicate.ok());
        QCOMPARE(duplicate.error->code, QStringLiteral("sdd_change_in_use"));
        QTRY_VERIFY(!host_.messages.isEmpty() &&
                    host_.messages.last().body.contains(team().planBranch()));
        host_.messages.clear();
        const int ended = updates("planning_ended");
        QVERIFY(
            teams_->update(team_, {{"planning", false}, {"planning_cancel", true}}, "user").ok());
        QCOMPARE(team().planSdd.value("state"), QJsonValue("cancelled"));
        QCOMPARE(updates("planning_cancelled"), 1);
        QCOMPARE(updates("planning_ended"), ended);
        QCoreApplication::processEvents();
        for (const auto& message : host_.messages)
            QVERIFY(message.toSession != "lead");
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
