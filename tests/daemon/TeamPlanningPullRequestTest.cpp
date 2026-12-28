// Planning by the leader's pull request
// (docs/decisions/2026-12-14-team-planning-by-pull-request.md): the owner opens planning, the
// leader's plan branch gets a pull request into the integration branch, and its merge ends planning
// and sends the leader to split the work. A fake runtime and a fake remote; no network.
#include "TeamFakeHost.h"
#include "runtime/TeamGit.h"
#include "storage/LocalJournal.h"
#include "teams/TeamCompletionPolicy.h"
#include "teams/TeamContextReset.h"
#include "teams/TeamPlanning.h"
#include "teams/TeamPlanningView.h"
#include "teams/TeamSddConvergence.h"
#include "teams/sdd/Artifacts.h"

#include <QJsonObject>
#include <QSignalSpy>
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
    void openingPlanningKeepsKnownFieldsOfALegacyStandardRound() {
        Team stored = team();
        stored.planNumber = 3;
        stored.planning = false;
        stored.planningByPullRequest = true;
        stored.tracksStandardPlan = false;
        stored.planPullRequest = planUrl;
        QVERIFY(
            journal_->saveTeam(team_, stored.revision, toJson(stored), stored.memberSessions()));
        teams_.reset();
        open();
        setPlanning(true);
        const auto result =
            teams::planning_view::read(&team(), "team.planning.round.get", {{"round", 3}});
        const auto prior = result.value("planning").toObject();
        QCOMPARE(prior.value("workflow"), QJsonValue("standard"));
        QCOMPARE(prior.value("pull_request").toObject().value("url"), QJsonValue(planUrl));
        QVERIFY(!prior.contains("tasks"));
    }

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

    void switchingPlanningDiscardsLateSourcePullRequestAndKeepsStartedTasks() {
        const auto running = task("Started work");
        const auto waiting = task("Waiting work");
        QVERIFY(teams_->assignTask(team_, running, "dev1", "lead").ok());
        const auto source = team().repository;
        setPlanning(true);
        const auto oldBranch = team().planBranch();
        host_.branchPullRequests.insert(oldBranch, planUrl);
        host_.holdLinks = true;
        teams_->checkPullRequests(team_);
        QVERIFY(!host_.held.isEmpty());
        const PlanningRepositoryCheckout destination{.repository = "/destination",
                                                     .integrationBranch = "integration",
                                                     .worktree = "/destination-plan"};
        const QJsonObject changes{{"repository", destination.repository},
                                  {"planning_switch", true},
                                  {"expected_revision", team().revision}};
        QVERIFY(teams_->update(team_, changes, "user", &destination).ok());
        QVERIFY(team().planningPullRequestOpen());
        QVERIFY(team().planBranch() != oldBranch);
        QCOMPARE(team().task(running)->repository, source);
        QCOMPARE(taskScope(team(), *team().task(waiting)).repository, destination.repository);
        host_.holdLinks = false;
        const auto late = host_.held.takeFirst();
        late();
        QVERIFY(team().planPullRequest.isEmpty());

        host_.branchPullRequests.insert(team().planBranch(), planUrl);
        teams_->checkPullRequests(team_);
        QCOMPARE(team().planPullRequest, planUrl);
        const PlanningRepositoryCheckout other{
            .repository = "/other", .integrationBranch = "integration", .worktree = "/other-plan"};
        const auto refused = teams_->update(team_,
                                            {{"repository", other.repository},
                                             {"planning_switch", true},
                                             {"expected_revision", team().revision}},
                                            "user", &other);
        QVERIFY(!refused.ok());
        QCOMPARE(refused.error->code, QStringLiteral("planning_conflict"));
        answerPlan("merged");
        teams_->checkPullRequests(team_);
        QVERIFY(!team().planning);
        QCOMPARE(team().planMergeCommit, mergeCommit);
    }

    void switchingStandardPlanningKeepsHistoryAndTaskLinksAcrossRestart() {
        setPlanning(true);
        const auto approvedRound = team().planNumber;
        host_.branchPullRequests.insert(team().planBranch(), planUrl);
        teams_->checkPullRequests(team_);
        answerPlan("merged");
        teams_->checkPullRequests(team_);
        QCOMPARE(team().planMergeCommit, mergeCommit);
        QString linked;
        QVERIFY(teams_
                    ->createTask(team_, {.title = "Linked work", .description = planUrl}, "lead",
                                 &linked)
                    .ok());
        QCOMPARE(teams::planning_view::taskRound(team(), linked), approvedRound);

        setPlanning(true);
        const auto sourceRound = team().planNumber;
        const PlanningRepositoryCheckout destination{.repository = "/destination",
                                                     .integrationBranch = "integration",
                                                     .worktree = "/destination-plan",
                                                     .source = "/source-plan"};
        QVERIFY(teams_
                    ->update(team_,
                             {{"repository", destination.repository},
                              {"planning_switch", true},
                              {"expected_revision", team().revision}},
                             "user", &destination)
                    .ok());
        teams_.reset();
        open();

        QCOMPARE(team().repository, destination.repository);
        QCOMPARE(team().planSwitchWorktree, destination.worktree);
        QCOMPARE(team().planSwitchSource, destination.source);
        QCOMPARE(team().planNumber, sourceRound + 1);
        QVERIFY(team().planningPullRequestOpen());
        QVERIFY(team().planPullRequest.isEmpty());
        QVERIFY(team().planHead.isEmpty());
        QVERIFY(team().planMergeCommit.isEmpty());
        QVERIFY(team().planSdd.isEmpty());
        QVERIFY(team().tracksStandardPlan);
        QVERIFY(team().standardPlanTasks.isEmpty());
        QCOMPARE(teams::planning_view::taskRound(team(), linked), approvedRound);
        const auto history = teams::planning_view::read(&team(), "team.planning.history", {})
                                 .value("rounds")
                                 .toArray();
        QCOMPARE(history.size(), 3);
        QCOMPARE(history.at(0).toObject().value("stage"), QJsonValue("writing"));
        QCOMPARE(history.at(1).toObject().value("round").toInteger(), sourceRound);
        QCOMPARE(history.at(1).toObject().value("stage"), QJsonValue("ended"));
        QCOMPARE(history.at(2).toObject().value("round").toInteger(), approvedRound);
        QCOMPARE(history.at(2).toObject().value("tasks_total"), QJsonValue(1));
        QCOMPARE(history.at(2).toObject().value("pull_request").toObject().value("url"),
                 QJsonValue(planUrl));
    }

    void switchingSpecDrivenPlanningKeepsItsFormat_data() {
        QTest::addColumn<int>("version");
        QTest::newRow("legacy spec-driven") << 1;
        QTest::newRow("spec kit") << 2;
    }

    void switchingSpecDrivenPlanningKeepsItsFormat() {
        QFETCH(int, version);
        const bool specKit = version == 2;
        const auto openVersion = planning::canStartSddVersion(version) ? version : 1;
        QVERIFY(teams_
                    ->update(team_,
                             {{"planning", true},
                              {"planning_workflow", "spec_driven"},
                              {"planning_sdd_version", openVersion}},
                             "user")
                    .ok());
        if (openVersion != version) {
            Team stored = team();
            stored.planSdd = planning::newSpecDrivenRound(version);
            QVERIFY(journal_->saveTeam(team_, stored.revision, toJson(stored),
                                       stored.memberSessions()));
            teams_.reset();
            open();
        }
        const QString feature = specKit ? "001-task-filter" : "task-filter";
        const QString artifact =
            specKit ? "specs/001-task-filter/spec.md" : "openspec/changes/task-filter/proposal.md";
        const QJsonObject artifacts{{artifact, QJsonObject{{"oid", planHead}, {"mode", "100644"}}}};
        const QJsonObject baselines{
            {specKit ? "AGENTS.md" : "openspec/specs/task-filter/spec.md", QJsonValue::Null}};
        host_.movedOrigin = completion::repositoryId("https://example.invalid/team/source");
        QVERIFY(
            teams_
                ->recordSddCheck(team(), "lead", feature, host_.movedOrigin, planHead, false, false)
                .ok());
        const auto sourceSnapshot = team();
        QVERIFY(teams_
                    ->recordSddCheck(sourceSnapshot, "lead", feature, host_.movedOrigin, planHead,
                                     true, true, {}, artifacts, baselines)
                    .ok());
        const auto revision = team().revision;
        const auto round = team().planNumber;
        QTemporaryDir destination;
        QVERIFY(destination.isValid());
        const PlanningRepositoryCheckout prepared{.repository = destination.path(),
                                                  .integrationBranch = "integration",
                                                  .worktree = "/destination-plan"};
        QVERIFY(teams_
                    ->update(team_,
                             {{"repository", prepared.repository},
                              {"planning_switch", true},
                              {"expected_revision", revision}},
                             "user", &prepared)
                    .ok());
        QCOMPARE(team().planNumber, round + 1);
        QCOMPARE(planning::sddVersion(team().planSdd), version);
        QCOMPARE(team().planSdd.value("state").toString(), QStringLiteral("undeclared"));
        const auto prior = team().planSddHistory.last().toObject();
        QCOMPARE(prior.value("number").toInteger(), round);
        QCOMPARE(prior.value("state").toString(), QStringLiteral("repository_switched"));
        const auto staleEnd =
            teams_->update(team_, {{"planning", false}, {"expected_revision", revision}}, "user");
        QVERIFY(!staleEnd.ok());
        QCOMPARE(staleEnd.error->code, QStringLiteral("stale_revision"));
        QVERIFY(team().planningPullRequestOpen());

        const auto origin = QStringLiteral("https://example.invalid/team/shop");
        const auto identity = completion::repositoryId(origin);
        host_.movedOrigin = identity;
        QVERIFY(!teams_
                     ->recordSddCheck(sourceSnapshot, "lead", feature, identity, planHead, true,
                                      true, {}, artifacts, baselines)
                     .ok());
        const auto branch = team().planBranch();
        const auto git = [&](const QStringList& args) {
            return team_git::output(prepared.repository, args);
        };
        QVERIFY(git({"init", "-q", "-b", branch}));
        QVERIFY(git({"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid", "-c",
                     "commit.gpgsign=false", "commit", "-qm", "Destination", "--allow-empty"}));
        QVERIFY(git({"remote", "add", "origin", origin}));
        QVERIFY(git({"update-ref", "refs/remotes/origin/integration", "HEAD"}));
        const auto destinationHead = git({"rev-parse", "HEAD"}).value_or(QString{}).trimmed();
        QVERIFY(!destinationHead.isEmpty());
        QVERIFY(
            teams_->recordSddCheck(team(), "lead", feature, identity, destinationHead, false, false)
                .ok());
        QVERIFY(teams_
                    ->recordSddCheck(team(), "lead", feature, identity, destinationHead, true, true,
                                     {}, artifacts, baselines)
                    .ok());
        QVERIFY(team_git::checkPlanningPullRequestTarget(
                    team(), prepared.repository,
                    {{"repository", origin}, {"head", branch}, {"base", "integration"}})
                    .isEmpty());

        host_.branchPullRequests.insert(branch, planUrl);
        teams_->checkPullRequests(team_);
        QCOMPARE(team().planPullRequest, planUrl);
        answerPlan("merged", destinationHead);
        auto& fact = host_.pullRequests[planUrl];
        fact.sddRound = team().planNumber;
        fact.sddRevision = team().planSdd.value("revision").toInteger();
        fact.sddMerge = {{"repository_id", identity},
                         {specKit ? "feature_id" : "change_id", feature},
                         {"pull_request", planUrl},
                         {"head", destinationHead},
                         {"merge_commit", mergeCommit},
                         {"branch", branch},
                         {"integration_branch", "integration"},
                         {"artifacts", artifacts},
                         {"baselines", baselines}};
        if (specKit)
            fact.sddMerge.insert("planning_sdd_version", 2);
        teams_->checkPullRequests(team_);
        QVERIFY(!team().planning);
        QCOMPARE(team().planSdd.value("state").toString(), QStringLiteral("approved"));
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

    void specDrivenRequiresACheckedMergeAndReplaysAtomically_data() {
        QTest::addColumn<bool>("archive");
        QTest::addColumn<bool>("specKit");
        QTest::addColumn<bool>("ownerOnly");
        QTest::newRow("handoff") << false << false << false;
        QTest::newRow("archive") << true << false << false;
        QTest::newRow("spec-kit-approval") << false << true << false;
        QTest::newRow("spec-kit-owner-approval") << false << true << true;
    }

    void specDrivenRequiresACheckedMergeAndReplaysAtomically() {
        QFETCH(bool, archive);
        QFETCH(bool, specKit);
        QFETCH(bool, ownerOnly);
        const QJsonObject opening{{"planning", true}, {"planning_workflow", "spec_driven"}};
        const QString feature = specKit ? "001-task-filter" : "task-filter";
        const QString artifact =
            specKit ? "specs/001-task-filter/spec.md" : "openspec/changes/task-filter/proposal.md";
        const QJsonObject artifacts{{artifact, QJsonObject{{"oid", planHead}, {"mode", "100644"}}}};
        const QString baseline = specKit ? "AGENTS.md" : "openspec/specs/task-filter/spec.md";
        const QJsonObject baselines{{baseline, QJsonValue::Null}};
        QVERIFY(!teams_->update(team_, opening, "lead").ok());
        QVERIFY(teams_->update(team_, opening, "user").ok());
        QVERIFY(!teams_->update(team_, opening, "user").ok());
        if (specKit) {
            // Exercise approval of a stored V2 round while V2 creation is disabled.
            Team stored = team();
            stored.planSdd = teams::planning::newSpecDrivenRound(2);
            QVERIFY(journal_->saveTeam(team_, stored.revision, toJson(stored),
                                       stored.memberSessions()));
            teams_.reset();
            open();
        }
        const auto identity = completion::repositoryId(planUrl);
        QVERIFY(!identity.isEmpty());
        host_.movedOrigin = identity;
        QVERIFY(!teams_->recordSddCheck(team(), "dev1", feature, identity, planHead, false, false)
                     .ok());
        const Team initial = team();
        QVERIFY(teams_->recordSddCheck(initial, "lead", feature, identity, planHead, false, false)
                    .ok());
        QCOMPARE(teams_->recordSddCheck(initial, "lead", feature, identity, planHead, false, false)
                     .error->code,
                 QStringLiteral("stale_revision"));
        QVERIFY(teams_
                    ->recordSddCheck(team(), "lead", feature, identity, planHead, true, true, {},
                                     artifacts, baselines)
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
        answer.state = "open";
        answer.headCommit = mergeCommit;
        const auto seen = team().revision;
        const auto settings = team().settingsRevision;
        const auto members = team().membersRevision;
        teams_->checkPullRequests(team_);
        QCOMPARE(team().planSdd.value("merge_problem"), QJsonValue("wrong_head"));
        QCOMPARE(team().revision, seen + 1);
        QCOMPARE(team().settingsRevision, settings);
        QCOMPARE(team().membersRevision, members);
        QCOMPARE(teams::planning_view::summary(team()).toObject().value("stage"),
                 QJsonValue("needs_check"));
        teams_->checkPullRequests(team_);
        QCOMPARE(team().revision, seen + 1);
        answer.headCommit.clear();
        teams_->checkPullRequests(team_);
        QCOMPARE(team().planSdd.value("merge_problem"), QJsonValue("wrong_head"));
        answer.fromFork = std::nullopt;
        answer.headCommit = planHead;
        teams_->checkPullRequests(team_);
        QCOMPARE(team().planSdd.value("merge_problem"), QJsonValue("wrong_head"));
        answer.fromFork = false;
        answer.headCommit = planHead;
        teams_->checkPullRequests(team_);
        QVERIFY(!team().planSdd.contains("merge_problem"));
        QCOMPARE(teams::planning_view::summary(team()).toObject().value("stage"),
                 QJsonValue("waiting_owner"));
        answer.state = "merged";
        answer.headCommit = mergeCommit;
        teams_->checkPullRequests(team_);
        QCOMPARE(team().planSdd.value("merge_problem"), QJsonValue("wrong_head"));
        answer.headCommit = planHead;
        answer.sddError = "missing_commit";
        teams_->checkPullRequests(team_);
        QCOMPARE(team().planSdd.value("merge_problem"), QJsonValue("missing_commit"));
        answer.sddError.clear();
        answer.sddMerge = {{"repository_id", identity},
                           {specKit ? "feature_id" : "change_id", feature},
                           {"pull_request", planUrl},
                           {"head", planHead},
                           {"merge_commit", mergeCommit},
                           {"branch", branch},
                           {"integration_branch", "integration"},
                           {"artifacts", artifacts},
                           {"baselines", baselines}};
        if (specKit) {
            answer.sddMerge.insert("planning_sdd_version", 2);
            const auto verifiedReceipt = answer.sddMerge;
            answer.sddMerge.insert("artifacts", QJsonObject{{"wrong", true}});
            teams_->checkPullRequests(team_);
            QVERIFY(team().planning);
            QCOMPARE(team().planSdd.value("merge_problem"), QJsonValue("missing_snapshot"));
            answer.sddMerge = verifiedReceipt;
            answer.state = "open";
            teams_->checkPullRequests(team_);
            QVERIFY(team().planning);
            answer.state = "merged";
        }
        if (ownerOnly)
            QVERIFY(teams_->update(team_, {{"leader_writes_requirements", false}}, "user").ok());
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
            QVERIFY(TeamCoordinator::approvedSddHandoffRequest(team()).isEmpty());
            QVERIFY(sql.exec("DROP TRIGGER reject_sdd_merge"));
        }
        QSqlDatabase::removeDatabase(connection);
        if (!specKit) {
            teams_.reset();
            open();
        }
        QSignalSpy dispatch(teams_.get(), &TeamCoordinator::approvedSddHandoffReady);
        teams_->checkPullRequests(team_);
        QVERIFY(!team().planning);
        QCOMPARE(team().planSdd.value("state"), QJsonValue("approved"));
        QCOMPARE(team().planSdd.value("artifacts"), QJsonValue(artifacts));
        QCOMPARE(team().planSdd.value("baselines"), QJsonValue(baselines));
        QCOMPARE(updates("planning_ended"), 1);

        if (specKit) {
            QVERIFY(team().tasks.isEmpty());
            const auto request = TeamCoordinator::approvedSddHandoffRequest(team());
            QCOMPARE(request.value("state"), QJsonValue(ownerOnly ? "owner_required" : "pending"));
            QCOMPARE(request.value("merge_commit"), QJsonValue(mergeCommit));
            QCOMPARE(dispatch.size(), ownerOnly ? 0 : 1);
            teams_->checkPullRequests(team_);
            QCOMPARE(dispatch.size(), ownerOnly ? 0 : 1);
            teams_.reset();
            open();
            QCOMPARE(TeamCoordinator::approvedSddHandoffRequest(team()), request);
            auto wrong = request;
            wrong.insert("expected_revision", -1);
            teams_->recordApprovedSddHandoffResult(team_, wrong, {{"ok", true}});
            QCOMPARE(TeamCoordinator::approvedSddHandoffRequest(team()), request);
            return;
        }
        QVERIFY(TeamCoordinator::approvedSddHandoffRequest(team()).isEmpty());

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
        const QStringList expectedDeliveries{"T-1"};
        QTRY_COMPARE(deliveries(), expectedDeliveries);
        QVERIFY(teams_->handoffSdd(team(), "user", validation).ok());
        QCoreApplication::processEvents();
        QCOMPARE(deliveries(), expectedDeliveries);

        if (archive) {
            verifyArchiveReplay(identity);
            return;
        }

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

    void amendmentHandoffReusesTasksAndOnlyDispatchesTheDelta() {
        const auto identity = completion::repositoryId(planUrl);
        const auto makeGroup = [](QString id, QString lane, QString criterion) {
            return sdd::DeliverableDescription{
                .id = id,
                .title = "Work " + id,
                .lane = lane,
                .steps = {{{id + "-item"}, "Implement", {criterion}, false, {id + "-item"}}}};
        };
        const auto validationFor = [](const QList<sdd::DeliverableDescription>& groups) {
            sdd::Validation model;
            model.deliverables = groups;
            for (const auto& group : groups)
                model.artifacts.checklist.append(
                    {.id = group.id,
                     .items = {{.id = group.id + "-item", .covers = {"FR-001/AS-001"}}}});
            return model;
        };
        const auto approved = [&](const QString& feature, const QString& merge) {
            return QJsonObject{{"state", "approved"},       {"planning_sdd_version", 2},
                               {"feature_id", feature},     {"revision", 2},
                               {"merge_commit", merge},     {"repository", team().repository},
                               {"repository_id", identity}, {"integration_branch", "integration"}};
        };
        const auto replaceJournal = [&](const Team& stored) {
            const auto saved =
                journal_->saveTeam(team_, stored.revision, toJson(stored), stored.memberSessions());
            if (saved) {
                teams_.reset();
                open();
            }
            return saved;
        };
        QList<sdd::DeliverableDescription> original{
            makeGroup("keep", "Web", "Keep original work."),
            makeGroup("replace", "Api", "Meet old requirement."),
            makeGroup("removed", "Api", "Old scope.")};
        for (int index = 4; index <= 21; ++index)
            original.append(
                makeGroup(QStringLiteral("group-%1").arg(index), "Web", "Retain scope."));
        const auto base = validationFor(original);
        Team stored = team();
        stored.planning = false;
        stored.planNumber = 1;
        stored.planMergeCommit = mergeCommit;
        stored.planSdd = approved("001-base", mergeCommit);
        QVERIFY(replaceJournal(stored));
        QVERIFY(teams_->handoffSdd(team(), "user", base, mergeCommit).ok());
        const auto before = team().planSdd.value("task_links").toObject();
        const auto kept = before.value("keep")["task"].toString();
        const auto replaced = before.value("replace")["task"].toString();
        const auto retired = before.value("removed")["task"].toString();
        QVERIFY(teams_->moveTask(team_, kept, state::inProgress, "dev1").ok());
        const auto priorCriteria = sddTaskShape(*team().task(replaced));
        const auto assignmentCount = updates("task_assigned");

        auto added = makeGroup("added", "Api", "Implement new scope.");
        added.dependencies = {"keep", "group-4"};
        const auto adopted = makeGroup("adopted", "Api", "Supply follow-up evidence.");
        QString adoption;
        QStringList outside;
        for (int index = 1; index <= 21; ++index) {
            const bool crossRepository = index <= 7;
            const QJsonObject source{{"id", QStringLiteral("follow-up-%1").arg(index)},
                                     {"reason", "Observed after initial approval."},
                                     {"kind", crossRepository ? "cross_repository" : "independent"},
                                     {"round", 1},
                                     {"revision", 2},
                                     {"deliverable", "keep"}};
            const bool willAdopt = index == 8;
            const QString repository =
                crossRepository ? absoluteTestPath(QStringLiteral("external-%1").arg(index))
                                : QString{};
            TaskDraft draft{.title = willAdopt ? adopted.title : source.value("id").toString(),
                            .lane = "Api",
                            .repository = repository,
                            .sddFollowUp = source};
            if (willAdopt)
                draft.steps = {{"Implement", step_kind::plain, {"Supply follow-up evidence."}}};
            QString id;
            QVERIFY(teams_->createTask(team_, draft, "user", &id).ok());
            if (willAdopt)
                adoption = id;
            if (crossRepository) {
                outside.append(id);
                QCOMPARE(team().task(id)->repository, repository);
            }
            QCOMPARE(teams_->createTask(team_, draft, "user").error.value_or(TeamError{}).code,
                     QString("duplicate_follow_up"));
        }
        QCOMPARE(team().tasks.size(), 42);
        auto candidate = original;
        candidate[1] = makeGroup("replace", "Api", "Meet new requirement.");
        candidate.removeAt(2);
        candidate.append(added);
        candidate.append(adopted);
        const auto proposed = validationFor(candidate);
        QJsonArray preview;
        for (const auto& group : original) {
            preview.append(QJsonObject{{"id", group.id},
                                       {"change", group.id == "removed"   ? "removed"
                                                  : group.id == "replace" ? "changed"
                                                                          : "unchanged"},
                                       {"previous_task", before.value(group.id)["task"]}});
        }
        preview.append(QJsonObject{{"id", "added"}, {"change", "added"}});
        preview.append(QJsonObject{{"id", "adopted"}, {"change", "added"}});
        stored = team();
        const auto finished = before.value("group-4")["task"].toString();
        auto archived = *stored.task(finished);
        archived.state = state::done; // A legacy Done without a sealed merge receipt.
        QString archiveError;
        QVERIFY2(journal_->writeTeamRound({.teamId = team_,
                                           .round = 1,
                                           .startedAt = "2026-12-01T00:00:00Z",
                                           .closedAt = "2026-12-02T00:00:00Z",
                                           .actor = "user",
                                           .tasks = 1},
                                          {{.teamId = team_,
                                            .round = 1,
                                            .kind = "task",
                                            .number = finished.mid(2).toInt(),
                                            .itemId = finished,
                                            .document = toJson(archived)}},
                                          &archiveError),
                 qPrintable(archiveError));
        stored.tasks.removeIf([&](const Task& task) { return task.id == finished; });
        auto historical = stored.planSdd;
        historical.insert("number", 1);
        stored.planSddHistory.append(historical);
        stored.planNumber = 2;
        stored.planPullRequest = planUrl;
        stored.planMergeCommit.clear();
        stored.leaderWritesRequirements = false;
        stored.planSdd = approved("002-amendment", planHead);
        stored.planSdd.insert("amendment",
                              QJsonObject{{"round", 1},
                                          {"revision", 2},
                                          {"merge_commit", mergeCommit},
                                          {"bindings", QJsonObject{{"adopted", adoption}}},
                                          {"preview", QJsonObject{{"groups", preview}}}});
        const QString checkedHead(40, 'b');
        const QJsonObject artifacts{{"specs/002-amendment/spec.md", checkedHead}};
        const QJsonObject baselines{{"AGENTS.md", QJsonValue::Null}};
        stored.planSdd.insert("head", checkedHead);
        stored.planSdd.remove("merge_commit");
        stored.planSdd.insert("checked_artifacts", artifacts);
        stored.planSdd.insert("checked_baselines", baselines);
        stored.planSdd.insert("state", "checked");
        stored.planning = true;
        QVERIFY(replaceJournal(stored));
        QVERIFY(!teams_->handoffSdd(team(), "user", proposed, planHead).ok());
        QCOMPARE(team().tasks.size(), 41);
        host_.movedOrigin = identity;
        answerPlan("open", checkedHead);
        auto& fact = host_.pullRequests[planUrl];
        fact.sddRound = 2;
        fact.sddRevision = 2;
        teams_->checkPullRequests(team_);
        QVERIFY(team().planning);
        fact.state = "merged";
        fact.mergeCommit = planHead;
        fact.headCommit = mergeCommit;
        teams_->checkPullRequests(team_);
        QCOMPARE(team().planSdd.value("merge_problem"), QJsonValue("wrong_head"));
        fact.headCommit = checkedHead;
        fact.sddMerge = {{"repository_id", identity},
                         {"feature_id", "002-amendment"},
                         {"pull_request", planUrl},
                         {"head", checkedHead},
                         {"merge_commit", planHead},
                         {"branch", team().planBranch()},
                         {"integration_branch", "integration"},
                         {"artifacts", artifacts},
                         {"baselines", baselines},
                         {"planning_sdd_version", 2}};
        teams_->checkPullRequests(team_);
        QVERIFY(!team().planning);
        QCOMPARE(TeamCoordinator::approvedSddHandoffRequest(team()).value("state"),
                 QJsonValue("owner_required"));
        const Team approvedCandidate = team();
        stored = approvedCandidate;
        stored.revision = team().revision;
        stored.tasks = team().tasks;
        stored.task(adoption)->repository = absoluteTestPath("wrong-adoption-repo");
        QVERIFY(replaceJournal(stored));
        QVERIFY(!teams_->handoffSdd(team(), "user", proposed, planHead).ok());
        QCOMPARE(team().tasks.size(), 41);
        stored = approvedCandidate;
        stored.revision = team().revision;
        QVERIFY(replaceJournal(stored));
        QVERIFY(!teams_->handoffSdd(team(), "lead", proposed, planHead).ok());
        QCOMPARE(team().tasks.size(), 41);
        const auto connection = QStringLiteral("amendment-partial-handoff");
        {
            auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
            db.setDatabaseName(directory_.filePath("journal.sqlite3"));
            QVERIFY(db.open());
            QSqlQuery sql(db);
            QVERIFY(sql.exec("CREATE TRIGGER reject_amendment_task BEFORE INSERT ON team_updates "
                             "WHEN NEW.kind = 'task_created' AND NEW.task_id = 'T-44' "
                             "BEGIN SELECT RAISE(ABORT, 'retry'); END"));
            QVERIFY(!teams_->handoffSdd(team(), "user", proposed, planHead).ok());
            QCOMPARE(team().tasks.size(), 42);
            QVERIFY(sql.exec("DROP TRIGGER reject_amendment_task"));
        }
        QSqlDatabase::removeDatabase(connection);
        teams_.reset();
        open();
        const auto result = teams_->handoffSdd(team(), "user", proposed, planHead);
        QVERIFY2(result.ok(), qPrintable(result.error.value_or(TeamError{}).message));
        QCOMPARE(team().tasks.size(), 43);
        const auto links = team().planSdd.value("task_links").toObject();
        QCOMPARE(links.value("keep")["task"].toString(), kept);
        QCOMPARE(links.value("replace")["replaces_task"].toString(), replaced);
        QCOMPARE(links.value("removed"), QJsonValue(QJsonValue::Undefined));
        QVERIFY(team().task(retired));
        QCOMPARE(links.value("adopted")["task"].toString(), adoption);
        QCOMPARE(links.value("group-4")["task"].toString(), finished);
        for (const auto& id : outside)
            QVERIFY(team().task(id)->owner.isEmpty());
        QVERIFY(team().planSdd.value("convergence")["evidence"].toArray().isEmpty());
        QCOMPARE(team().task(links.value("added")["task"].toString())->dependsOn,
                 (QStringList{kept, finished}));
        QCOMPARE(sddTaskShape(*team().task(replaced)), priorCriteria);
        QCOMPARE(team().task(kept)->state, state::inProgress);
        QCOMPARE(TeamCoordinator::sddTaskRevision(team(), *team().task(kept)), mergeCommit);
        QCOMPARE(team().planSddHistory.first().toObject().value("task_links"), QJsonValue(before));
        QCOMPARE(updates("task_assigned"), assignmentCount + 3);
        teams_.reset();
        open();
        QVERIFY(teams_->handoffSdd(team(), "user", proposed, planHead).ok());
        QCOMPARE(team().tasks.size(), 43);
        QCOMPARE(updates("task_assigned"), assignmentCount + 3);

        // The inherited archived task still counts at exact-head acceptance and merge.
        const auto addedId = links.value("added")["task"].toString();
        const QString delivery = "https://example.invalid/team/shop/pull/59";
        stored = team();
        stored.task(kept)->state = state::done;
        auto* ready = stored.task(addedId);
        ready->state = state::ready;
        ready->headCommit = host_.taskCommit(stored, *ready);
        ready->pullRequest = delivery;
        for (auto& criterion : ready->criteria)
            criterion.met = true;
        QVERIFY(completion::seal(stored, *ready, "owner_acceptance", "user", identity));
        auto unknownDependency = stored;
        unknownDependency.archivedDoneDependencies.clear();
        QVERIFY(!completion::canFinish(unknownDependency, *unknownDependency.task(addedId)));
        QVERIFY(completion::canFinish(stored, *ready));
        host_.pullRequests.insert(delivery, host_.openPullRequest(stored, *ready));
        QVERIFY(replaceJournal(stored));
        QVERIFY(completion::canFinish(team(), *team().task(addedId)));
        auto& deliveryFact = host_.pullRequests[delivery];
        deliveryFact.state = "merged";
        deliveryFact.mergeCommit = QString(40, u'c');
        teams_->checkPullRequests(team_);
        QCOMPARE(team().task(addedId)->state, state::done);
        const auto proof = team().planSdd.value("convergence")["evidence"].toArray();
        QVERIFY(std::any_of(proof.cbegin(), proof.cend(), [&](const QJsonValue& item) {
            return item["task_id"] == addedId && item["merge_commit"] == deliveryFact.mergeCommit;
        }));

        const QString oldRepository = team().repository;
        const TaskDraft sourceDraft{.title = "Keep traceability",
                                    .sddFollowUp = QJsonObject{{"id", "fold-source"},
                                                               {"reason", "Found after approval"},
                                                               {"kind", "independent"},
                                                               {"round", 1},
                                                               {"revision", 2}}};
        QString sourceId;
        QString targetId;
        QVERIFY(teams_->createTask(team_, sourceDraft, "user", &sourceId).ok());
        QVERIFY(teams_->createTask(team_, {.title = "Collect notes"}, "user", &targetId).ok());
        QVERIFY(team().task(sourceId)->branch.isEmpty());
        QCOMPARE(team().task(sourceId)->repository, oldRepository);
        QVERIFY(teams_->foldTask(team_, sourceId, targetId, "user").ok());
        teams_.reset();
        open();
        const auto folded = team().task(targetId)->foldedSddFollowUps;
        QCOMPARE(folded.size(), 1);
        QCOMPARE(folded.first()["id"], QJsonValue("fold-source"));
        QCOMPARE(folded.first()["folded_task"], QJsonValue(sourceId));
        QCOMPARE(teams_->createTask(team_, sourceDraft, "user").error.value_or(TeamError{}).code,
                 QString("duplicate_follow_up"));

        auto pending = sourceDraft;
        auto provenance = pending.sddFollowUp.toObject();
        provenance.insert("id", "after-switch");
        pending.sddFollowUp = provenance;
        QVERIFY(teams_->createTask(team_, pending, "user", &sourceId).ok());
        const auto historicalScope = TeamCoordinator::sddHandoffRound(team(), 1);
        QVERIFY(historicalScope);
        QVERIFY(teams_->update(team_, {{"repository", absoluteTestPath("new-team-repo")}}, "user")
                    .ok());
        const auto beforeRetry = toJson(team());
        QVERIFY(!TeamCoordinator::sddHandoffRound(team(), 1));
        QCOMPARE(teams_->handoffSdd(*historicalScope, "user", base, mergeCommit)
                     .error.value_or(TeamError{})
                     .code,
                 QString("sdd_handoff_conflict"));
        QCOMPARE(toJson(team()), beforeRetry);
        QCOMPARE(taskScope(team(), *team().task(sourceId)).repository, oldRepository);
        QCOMPARE(taskScope(team(), *team().task(targetId)).repository, oldRepository);
        QCOMPARE(teams_->createTask(team_, pending, "user").error.value_or(TeamError{}).code,
                 QString("wrong_follow_up_repository"));
    }

    void manualRecoveryKeepsTheEndAndDoesNotCreateTasks() {
        const auto feature = QStringLiteral("task-filter");
        const auto repository = completion::repositoryId(planUrl);
        QVERIFY(
            teams_
                ->update(team_, {{"planning", true}, {"planning_workflow", "spec_driven"}}, "user")
                .ok());
        QVERIFY(teams_->recordSddCheck(team(), "lead", feature, repository, planHead, false, false)
                    .ok());
        QVERIFY(
            teams_->recordSddCheck(team(), "lead", feature, repository, planHead, true, true).ok());
        setPlanning(false);
        const auto snapshot = team();
        const auto number = snapshot.planNumber;
        const auto scope = TeamCoordinator::sddRecoveryRound(snapshot, number);
        QVERIFY(scope);
        QVERIFY(!TeamCoordinator::sddRecoveryRound(snapshot, number + 7));
        QCOMPARE(scope->planSdd.value("state"), QJsonValue("ended_manually"));
        PullRequestFact fact{.state = "merged",
                             .mergeCommit = mergeCommit,
                             .headCommit = planHead,
                             .url = planUrl,
                             .sddRound = number,
                             .sddRevision = scope->planSdd.value("revision").toInteger()};
        QVERIFY(!teams_->recoverSddApproval(snapshot, number, fact, {}, {}).ok());
        fact.sddMerge = {{"repository_id", repository},
                         {"change_id", feature},
                         {"integration_branch", scope->integrationBranch},
                         {"head", planHead},
                         {"pull_request", planUrl},
                         {"merge_commit", mergeCommit}};
        const auto taskCount = team().tasks.size();
        QCOMPARE(updates("planning_ended"), 1);
        const auto setScope = [&](const QString& checkout, const QString& base) {
            const PlanningRepositoryCheckout prepared{.repository = checkout,
                                                      .integrationBranch = base};
            return teams_->update(team_, {{"repository", checkout}, {"integration_branch", base}},
                                  "user", &prepared);
        };
        const auto assertRefused = [&] {
            const auto moved = team();
            QVERIFY(!TeamCoordinator::sddRecoveryRound(moved, number));
            const auto refused = teams_->recoverSddApproval(moved, number, fact, {}, {});
            QVERIFY(!refused.ok());
            QCOMPARE(refused.error->code, QString("round_not_recoverable"));
            QCOMPARE(team().planSdd, moved.planSdd);
            QCOMPARE(updates("planning_recovered"), 0);
        };
        QVERIFY(setScope("/other-recovery-repository", snapshot.integrationBranch).ok());
        assertRefused();
        QVERIFY(setScope(snapshot.repository, "other-integration").ok());
        assertRefused();
        QVERIFY(setScope(snapshot.repository, snapshot.integrationBranch).ok());
        QVERIFY(teams_->recoverSddApproval(team(), number, fact, {}, {}).ok());
        QCOMPARE(updates("planning_ended"), 1);
        QCOMPARE(updates("planning_recovered"), 1);
        QCOMPARE(team().tasks.size(), taskCount);
        QVERIFY(!teams_->recoverSddApproval(snapshot, number, fact, {}, {}).ok());
        teams_.reset();
        open();
        QCOMPARE(team().planSdd.value("state"), QJsonValue("approved"));
        QCOMPARE(team().planSdd.value("recovered_from"), QJsonValue("ended_manually"));
        QCOMPARE(team().planMergeCommit, mergeCommit);
        QCOMPARE(team().tasks.size(), taskCount);
    }

    void recoveryReconcilesTwentyOneGroupsWithoutAdoptingUnrelatedTasks() {
        auto board = team();
        const auto scope = board;
        sdd::Validation validation;
        QJsonObject choices;
        for (int index = 1; index <= 21; ++index) {
            const auto id = QStringLiteral("group-%1").arg(index);
            const auto taskId = QStringLiteral("T-%1").arg(index);
            const auto title = QStringLiteral("Implement group %1").arg(index);
            validation.deliverables.append({.id = id, .title = title, .lane = "Developer 1"});
            if (index % 2 == 0) {
                choices.insert(id, QJsonValue::Null);
                continue;
            }
            board.tasks.append({.id = taskId, .title = title, .lane = "Developer 1"});
            choices.insert(id, taskId);
        }
        board.tasks.append({.id = "T-22", .title = "Unrelated", .lane = "Developer 1"});
        const auto preview = TeamCoordinator::sddRecoveryLinks(board, scope, validation, {}, false);
        QCOMPARE(preview.value("groups").toArray().size(), 21);
        QVERIFY(preview.value("links").toObject().isEmpty());
        const auto selected =
            TeamCoordinator::sddRecoveryLinks(board, scope, validation, choices, true);
        QVERIFY(selected.value("problems").toArray().isEmpty());
        QCOMPARE(selected.value("links").toObject().size(), 11);
        QCOMPARE(selected.value("links")["group-21"]["task"], QJsonValue("T-21"));
        choices.insert("group-21", "T-22");
        const auto invalid =
            TeamCoordinator::sddRecoveryLinks(board, scope, validation, choices, true);
        QVERIFY(invalid.value("problems").toArray().contains("group-21"));
    }

  private:
    void verifyArchiveReplay(const QString& identity) {
        const auto restart = [&] {
            teams_.reset();
            open();
        };
        const auto save = [&](const Team& saved) {
            QVERIFY(
                journal_->saveTeam(team_, saved.revision, toJson(saved), saved.memberSessions()));
            restart();
        };
        const auto ready = [&](const QString& id, const QString& url) {
            Team saved = team();
            auto* task = saved.task(id);
            task->state = state::ready;
            task->reviewBlock.clear();
            task->headCommit = host_.taskCommit(saved, *task);
            task->pullRequest = url;
            for (auto& criterion : task->criteria)
                criterion.met = true;
            QVERIFY(completion::seal(saved, *task, "owner_acceptance", "user", identity));
            host_.pullRequests.insert(url, host_.openPullRequest(saved, *task));
            QStringList sessions;
            for (const auto& member : saved.members)
                sessions.append(member.sessionId);
            QVERIFY(journal_->saveTeam(team_, saved.revision, toJson(saved), sessions));
            restart();
            QVERIFY(completion::valid(team(), *team().task(id)));
        };
        const auto number = team().planNumber;
        const auto revision = team().planSdd.value("revision").toInteger();
        QString closure;
        const auto create = [&](const QString& actor = "user") {
            return teams_->createSddArchiveTask(team_, number, revision, mergeCommit, actor,
                                                &closure);
        };
        const auto first = QStringLiteral("https://example.invalid/team/shop/pull/31");
        const auto second = QStringLiteral("https://example.invalid/team/shop/pull/32");
        const auto final = QStringLiteral("https://example.invalid/team/shop/pull/33");
        const auto merge = [&](const QString& url, const QString& commit) {
            auto& fact = host_.pullRequests[url];
            fact.state = "merged";
            fact.mergeCommit = commit;
            teams_->checkPullRequests(team_);
        };
        QCOMPARE(create("lead").error.value_or(TeamError{}).code, "forbidden");
        ready("T-1", first);
        merge(first, QString(40, u'a'));
        QCOMPARE(team().task("T-1")->state, state::done);
        const auto fullLinks = team().planSdd.value("task_links").toObject();
        {
            Team partial = team();
            auto links = fullLinks;
            links.remove("board");
            partial.planSdd.insert("task_links", links);
            save(partial);
            QCOMPARE(create().error.value_or(TeamError{}).code, "sdd_archive_not_ready");
            partial = team();
            partial.planSdd.insert("task_links", fullLinks);
            save(partial);
        }
        ready("T-2", second);
        QCOMPARE(create().error.value_or(TeamError{}).code, "sdd_archive_not_ready");
        QCOMPARE(team().tasks.size(), 2);
        auto& secondFact = host_.pullRequests[second];
        const auto rightHead = secondFact.headCommit;
        secondFact.headCommit = QString(40, u'd');
        merge(second, QString(40, u'b'));
        QVERIFY(!create().ok());
        secondFact.headCommit = rightHead;
        teams_->checkPullRequests(team_);
        QCOMPARE(team().task("T-2")->state, state::done);
        {
            Team lost = team();
            const auto sealed = lost.task("T-1")->acceptance;
            QVERIFY(sealed);
            lost.task("T-1")->acceptance.reset();
            save(lost);
            QCOMPARE(create().error.value_or(TeamError{}).code, "sdd_archive_not_ready");
            lost = team();
            lost.task("T-1")->acceptance = sealed;
            save(lost);
        }
        const auto created = create();
        QVERIFY2(created.ok(), qPrintable(created.error.value_or(TeamError{}).message));
        QCOMPARE(closure, QStringLiteral("T-3"));
        const auto round = TeamCoordinator::sddArchiveRound(team(), closure);
        QCOMPARE(TeamCoordinator::sddArchiveItems(team(), round).size(), 3);
        const auto pinned = round.value("archive").toObject();
        QVERIFY(pinned.value("path").toString().startsWith("openspec/changes/archive/"));
        setPlanning(true);
        setPlanning(false);
        restart();
        QVERIFY(create().ok());
        QCOMPARE(team().tasks.size(), 3);
        QCOMPARE(TeamCoordinator::sddArchiveRound(team(), closure).value("archive"), pinned);
        QVERIFY(teams_->assignTask(team_, closure, "dev1", "user").ok());
        QVERIFY(teams_->moveTask(team_, closure, state::inProgress, "dev1").ok());
        const auto base = QString(40, u'b');
        QVERIFY(teams_
                    ->prepareSddArchive(team_, closure, "user",
                                        TeamCoordinator::sddArchiveRound(team(), closure), base)
                    .ok());
        QVERIFY(teams_->updateTask(team_, closure, {{"pull_request", final}}, "dev1").ok());
        teams_->checkPullRequests(team_);
        QCOMPARE(TeamCoordinator::sddArchiveRound(team(), closure)
                     .value("archive")
                     .toObject()
                     .value("state"),
                 QJsonValue("in_progress"));
        ready(closure, final);
        merge(final, QString(40, u'c'));
        QVERIFY(team().task(closure)->state != state::done);
        auto& proof = host_.pullRequests[final].archiveEvidence;
        proof = {{"number", number},
                 {"revision", revision},
                 {"change_id", "task-filter"},
                 {"base_commit", base},
                 {"head", team().task(closure)->headCommit},
                 {"path", pinned.value("path")},
                 {"merge_commit", QString(40, u'c')}};
        const auto validMergeFact = host_.pullRequests.value(final);
        const auto checkout = team().task(closure)->worktree;
        host_.dirty.insert(checkout);
        teams_->checkPullRequests(team_);
        QCOMPARE(TeamCoordinator::sddArchiveRound(team(), closure)
                     .value("archive")
                     .toObject()
                     .value("state"),
                 QJsonValue("conflict"));
        QVERIFY(team().task(closure)->state != state::done);
        host_.dirty.remove(checkout);
        ready(closure, final);
        host_.pullRequests.insert(final, validMergeFact);
        const QString connection = "sdd-archive-final-write-failure";
        bool stayedOpen = false;
        {
            auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
            db.setDatabaseName(directory_.filePath("journal.sqlite3"));
            QVERIFY(db.open());
            QSqlQuery sql(db);
            QVERIFY(sql.exec("CREATE TRIGGER reject_sdd_archive BEFORE INSERT ON team_updates "
                             "WHEN NEW.kind = 'sdd_archived' BEGIN "
                             "SELECT RAISE(ABORT, 'fixture rollback'); END"));
            teams_->checkPullRequests(team_);
            stayedOpen =
                team().task(closure)->state != state::done &&
                TeamCoordinator::sddArchiveRound(team(), closure).value("state") != "archived";
            QVERIFY(sql.exec("DROP TRIGGER reject_sdd_archive"));
        }
        QSqlDatabase::removeDatabase(connection);
        QVERIFY(stayedOpen);
        teams_->checkPullRequests(team_);
        QCOMPARE(team().task(closure)->state, state::done);
        restart();
        QVERIFY(create().ok());
        QCOMPARE(updates("sdd_archived"), 1);
        const auto archived = TeamCoordinator::sddArchiveRound(team(), closure);
        QCOMPARE(archived.value("state"), QJsonValue("archived"));
        QCOMPARE(archived.value("merge_commit"), QJsonValue(mergeCommit));
        QCOMPARE(archived.value("archive").toObject().value("merge_commit"),
                 QJsonValue(QString(40, u'c')));
    }

  private slots:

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
