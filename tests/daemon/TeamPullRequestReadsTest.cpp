// SPDX-License-Identifier: MPL-2.0
// A batched read of pull requests decides whether a task is merged as a read of each one does:
// it says the same in every field, and leaves to the single read what it could not tell.
#include "FakeGitHub.h"
#include "TestPaths.h"
#include "runtime/TeamPullRequestBatch.h"
#include "runtime/TeamPullRequests.h"
#include "runtime/TeamWorkflowRuns.h"

#include <QElapsedTimer>
#include <QtTest>

#include <memory>

using namespace faifocode::daemon;
using fixtures::FakeGitHub;
using fixtures::FakePullRequest;
using fixtures::fakeRun;
using team_pull_requests::Limits;
using team_pull_requests::MonitoredBranches;
using team_pull_requests::WorkflowRunMemory;

namespace {

const QJsonObject passed{{"status", "COMPLETED"}, {"conclusion", "SUCCESS"}};
const QJsonObject failed{{"status", "COMPLETED"}, {"conclusion", "FAILURE"}};
const QJsonObject running{{"status", "IN_PROGRESS"}, {"conclusion", ""}};
const QJsonObject refusedStatus{{"state", "ERROR"}};

FakePullRequest openOne(const int number) {
    FakePullRequest pull;
    pull.number = number;
    pull.branch = QStringLiteral("feat/%1").arg(number);
    pull.checks = {passed};
    pull.runs = {fakeRun(100 + number, 1, "completed", "success", "2026-12-20T10:00:00Z")};
    return pull;
}

MonitoredBranches scopes(const QList<FakePullRequest>& pulls) {
    MonitoredBranches branches;
    for (const auto& pull : pulls)
        branches.insert(pull.url(), {.branch = pull.branch, .integration = pull.base});
    return branches;
}

QStringList urls(const QList<FakePullRequest>& pulls) {
    QStringList found;
    for (const auto& pull : pulls)
        found.append(pull.url());
    return found;
}

} // namespace

class TeamPullRequestReadsTest final : public QObject {
    Q_OBJECT

    std::unique_ptr<FakeGitHub> github_;

    QHash<QString, teams::PullRequestFact> ask(const QList<FakePullRequest>& pulls,
                                               const MonitoredBranches& branches,
                                               WorkflowRunMemory* runs = nullptr,
                                               const Limits limits = {}) const {
        return team_pull_requests::ask(github_->path(), urls(pulls), github_->tool(), limits,
                                       nullptr, branches, runs);
    }

  private slots:
    void init() {
        FAIFOCODE_SKIP_ON_WINDOWS("The fake gh is a shell script.");
        github_ = std::make_unique<FakeGitHub>();
    }
    void cleanup() { github_.reset(); }

    void aBatchSaysWhatASingleReadSays_data() {
        QTest::addColumn<FakePullRequest>("pull");
        QTest::newRow("open") << openOne(1);
        auto pull = openOne(2);
        pull.draft = true;
        pull.checks = {passed, running, QJsonObject{{"state", "PENDING"}}};
        pull.runs = {fakeRun(7, 3, "in_progress", {}, "2026-12-20T10:00:00Z")};
        QTest::newRow("draft with running checks") << pull;
        pull = openOne(3);
        pull.state = "MERGED";
        pull.mergeCommit = QString(40, u'c');
        QTest::newRow("merged") << pull;
        pull = openOne(4);
        pull.state = "CLOSED";
        QTest::newRow("closed") << pull;
        pull = openOne(5);
        pull.headOwner = "someone";
        QTest::newRow("from a fork") << pull;
        pull.state = "MERGED";
        pull.mergeCommit = QString(40, u'd');
        QTest::newRow("merged from a fork") << pull;
        pull = openOne(6);
        pull.checks = {passed, failed, refusedStatus,
                       QJsonObject{{"status", "COMPLETED"}, {"conclusion", "CANCELLED"}},
                       QJsonObject{{"status", "COMPLETED"}, {"conclusion", "SKIPPED"}}};
        pull.runs = {fakeRun(8, 1, "completed", "failure", "2026-12-20T10:00:00Z"),
                     fakeRun(9, 2, "completed", "success", "2026-12-20T10:05:00Z")};
        QTest::newRow("failed checks") << pull;
        pull = openOne(7);
        pull.checks = {};
        pull.runs = {};
        QTest::newRow("no checks") << pull;
        pull = openOne(8);
        pull.checks = {passed, passed, failed};
        pull.moreChecks = true;
        QTest::newRow("more checks than a page") << pull;
    }
    void aBatchSaysWhatASingleReadSays() {
        QFETCH(FakePullRequest, pull);
        github_->set(pull);
        for (const bool matching : {true, false}) {
            const auto branches = matching ? scopes({pull}) : MonitoredBranches{};
            const auto batched = ask({pull}, branches).value(pull.url());
            const auto batchedCalls = github_->takeCalls();
            github_->mark("graphql-offline");
            const auto single = ask({pull}, branches).value(pull.url());
            const auto singleCalls = github_->takeCalls();
            github_->mark("graphql-offline", false);

            QCOMPARE(batchedCalls.value("batched pull requests"), 1);
            QCOMPARE(batchedCalls.value("view"), 0);
            QCOMPARE(batchedCalls.value("view with checks"), matching && pull.moreChecks ? 1 : 0);
            QCOMPARE(singleCalls.value("view"), 1);
            QCOMPARE(singleCalls.value("view with checks"), matching ? 1 : 0);

            QCOMPARE(single.state, pull.state.toLower());
            QCOMPARE(single.fromFork, std::optional<bool>(pull.headOwner != "octo"));
            QCOMPARE(single.mergeCommit, pull.mergeCommit);
            QCOMPARE(batched.state, single.state);
            QCOMPARE(batched.title, single.title);
            QCOMPARE(batched.draft, single.draft);
            QCOMPARE(batched.mergeCommit, single.mergeCommit);
            QCOMPARE(batched.error, single.error);
            QCOMPARE(batched.headCommit, single.headCommit);
            QCOMPARE(batched.headBranch, single.headBranch);
            QCOMPARE(batched.baseBranch, single.baseBranch);
            QCOMPARE(batched.url, single.url);
            QCOMPARE(batched.repositoryId, single.repositoryId);
            QCOMPARE(batched.fromFork, single.fromFork);
            QCOMPARE(batched.checkRollup, single.checkRollup);
            QCOMPARE(batched.workflowRuns, single.workflowRuns);
            QCOMPARE(single.checkRollup.isEmpty(), !matching);
            QCOMPARE(single.workflowRuns.size(), matching ? pull.runs.size() : 0);
            // Only a batch has these, also when the checks had to be read apart.
            QCOMPARE(batched.review, QStringLiteral("approved"));
            QCOMPARE(batched.conflict, std::optional<bool>(false));
            QVERIFY(batched.commentTimes.has_value());
        }
    }

    // The pull request of a task is read, and nothing of its checks or runs, when its branch, its
    // base or its repository is not the task's.
    void aPullRequestOutsideTheScopeHasNoChecks_data() {
        QTest::addColumn<QString>("route");
        QTest::addColumn<QString>("branch");
        QTest::addColumn<QString>("base");
        const QString route = openOne(1).url();
        QTest::newRow("another branch") << route << "feat/2" << "integration";
        QTest::newRow("another base") << route << "feat/1" << "main";
        QTest::newRow("another pull request")
            << "https://github.com/octo/other/pull/1" << "feat/1" << "integration";
    }
    void aPullRequestOutsideTheScopeHasNoChecks() {
        QFETCH(QString, route);
        QFETCH(QString, branch);
        QFETCH(QString, base);
        auto pull = openOne(1);
        github_->set(pull);
        WorkflowRunMemory memory;
        // Its runs are known from when it matched.
        QCOMPARE(ask({pull}, scopes({pull}), &memory).value(pull.url()).workflowRuns.size(), 1);
        for (const bool offline : {false, true}) {
            github_->mark("graphql-offline", offline);
            (void)github_->takeCalls();
            const auto fact =
                ask({pull}, {{route, {.branch = branch, .integration = base}}}, &memory)
                    .value(pull.url());
            QCOMPARE(fact.state, QStringLiteral("open"));
            QVERIFY(fact.checkRollup.isEmpty());
            QVERIFY(fact.workflowRuns.isEmpty());
            const auto calls = github_->takeCalls();
            QCOMPARE(calls.value("view with checks"), 0);
            QCOMPARE(calls.value("runs"), 0);
        }
    }

    // What the batch leaves out is asked by itself: a pull request GitHub does not have is an
    // error, one on another host or that the batch missed is read.
    void whatTheBatchLeavesOutIsAskedByItself() {
        const auto known = openOne(1);
        auto missed = openOne(2);
        missed.missedByBatch = true;
        const auto gone = openOne(3);
        github_->set(known);
        github_->set(missed);
        auto pulls = QList{known, missed, gone};
        const auto branches = scopes(pulls);
        const QString elsewhere = "https://git.example.invalid/octo/widgets/pull/1";
        for (const bool offline : {false, true}) {
            github_->mark("graphql-offline", offline);
            (void)github_->takeCalls();
            const auto facts = team_pull_requests::ask(github_->path(), urls(pulls) << elsewhere,
                                                       github_->tool(), {}, nullptr, branches);
            QCOMPARE(facts.size(), 4);
            QCOMPARE(facts.value(known.url()).state, QStringLiteral("open"));
            QCOMPARE(facts.value(missed.url()).state, QStringLiteral("open"));
            QCOMPARE(facts.value(missed.url()).workflowRuns.size(), 1);
            QCOMPARE(facts.value(elsewhere).state, QStringLiteral("open"));
            QVERIFY(facts.value(elsewhere).checkRollup.isEmpty());
            QVERIFY(facts.value(gone.url()).state.isEmpty());
            QCOMPARE(facts.value(gone.url()).error,
                     QStringLiteral("gh could not read the pull request."));
            QCOMPARE(github_->takeCalls().value("view"), offline ? 4 : 3);
        }
    }

    // A batch that hangs takes at most half of the time. The single reads have the rest of it, and
    // the first one that hangs too ends them: what was not asked is left out, not an error.
    void aSilentBatchLeavesTimeForTheSingleReads() {
        const auto pulls = QList{openOne(1), openOne(2)};
        for (const auto& pull : pulls)
            github_->set(pull);
        github_->mark("hold-graphql");
        QElapsedTimer clock;
        clock.start();
        const auto facts =
            ask(pulls, scopes(pulls), nullptr, {.requestMs = 6000, .batchMs = 12000});
        QVERIFY2(clock.elapsed() < 15000, qPrintable(QString::number(clock.elapsed())));
        QCOMPARE(facts.size(), 2);
        for (const auto& fact : facts)
            QCOMPARE(fact.state, QStringLiteral("open"));

        github_->mark("hold-view");
        clock.restart();
        const auto silent =
            ask(pulls, scopes(pulls), nullptr, {.requestMs = 1000, .batchMs = 12000});
        QVERIFY2(clock.elapsed() < 6000, qPrintable(QString::number(clock.elapsed())));
        QCOMPARE(silent.size(), 1);
        QVERIFY(silent.value(pulls.first().url()).error.contains("in time"));
    }

    // A single read that hangs does not take away what the batch said of the ones after it.
    void aSilentSingleReadKeepsTheBatch() {
        auto silent = openOne(1);
        auto unasked = openOne(2);
        silent.missedByBatch = unasked.missedByBatch = true;
        const auto known = openOne(3);
        const auto pulls = QList{silent, unasked, known};
        for (const auto& pull : pulls)
            github_->set(pull);
        github_->mark("hold-view-octo-widgets-1");
        const auto facts =
            ask(pulls, scopes(pulls), nullptr, {.requestMs = 2000, .batchMs = 12000});
        QVERIFY(facts.value(silent.url()).error.contains("in time"));
        QVERIFY(!facts.contains(unasked.url()));
        QCOMPARE(facts.value(known.url()).state, QStringLiteral("open"));
        QCOMPARE(facts.value(known.url()).checkRollup.value("succeeded").toInt(), 1);
    }

    // GitHub can answer a part of a query and report an error for the rest.
    void anErrorInTheAnswerIsNotAFact() {
        const QString url = openOne(1).url();
        const auto parsed = [&url](const QJsonArray& path) {
            const QJsonObject commit{{"statusCheckRollup", {}},
                                     {"checkSuites", QJsonObject{{"nodes", QJsonArray{}}}}};
            const QJsonObject node{
                {"url", url},
                {"state", "OPEN"},
                {"headRefOid", QString(40, u'a')},
                {"commits", QJsonObject{{"nodes", QJsonArray{QJsonObject{{"commit", commit}}}}}}};
            const QJsonObject answer{
                {"data", QJsonObject{{"repository", QJsonObject{{"p0", node}}}}},
                {"errors", QJsonArray{QJsonObject{{"message", "No."}, {"path", path}}}}};
            return team_pull_requests::parseBatch(QJsonDocument(answer).toJson(), {url});
        };
        const auto other = parsed({"repository", "p1"}).value(url);
        QCOMPARE(other.checkRollup.size(), 6);
        QVERIFY(other.runStates.has_value());
        const auto checks = parsed({"repository", "p0", "commits", "nodes", 0}).value(url);
        QCOMPARE(checks.state, QStringLiteral("open"));
        QVERIFY(checks.checkRollup.isEmpty());
        QVERIFY(!checks.runStates);
        QCOMPARE(parsed({"repository", "p0", "comments"}).size(), 1);
        QVERIFY(parsed({"repository", "p0", "mergeCommit"}).isEmpty());
        QVERIFY(parsed({"repository", "p0"}).isEmpty());
        QVERIFY(parsed({}).isEmpty());
    }

    // The runs are read again whenever GitHub tells of a change in any of them.
    void unchangedRunsAreReadOnce() {
        auto pull = openOne(1);
        pull.runs = {fakeRun(5, 2, "completed", "failure", "2026-12-20T10:00:00Z")};
        github_->set(pull);
        WorkflowRunMemory memory;
        const auto reads = [&](WorkflowRunMemory& runs) {
            (void)github_->takeCalls();
            const auto fact = ask({pull}, scopes({pull}), &runs).value(pull.url());
            if (fact.workflowRuns.size() != pull.runs.size())
                return -1;
            for (qsizetype index = 0; index < pull.runs.size(); ++index) {
                const auto run = fact.workflowRuns.at(index).toObject();
                const auto now = pull.runs.at(index).toObject();
                if (run.value("attempt") != now.value("run_attempt") ||
                    run.value("status") != now.value("status") ||
                    run.value("conclusion").toString() != now.value("conclusion").toString())
                    return -1;
            }
            return github_->takeCalls().value("runs");
        };
        QCOMPARE(reads(memory), 1);
        QCOMPARE(reads(memory), 0);

        // Run again, with the same state when it was asked.
        pull.runs = {fakeRun(5, 3, "completed", "failure", "2026-12-20T11:00:00Z")};
        github_->set(pull);
        QCOMPARE(reads(memory), 1);
        QCOMPARE(reads(memory), 0);
        // One more run, one that moves on, and one that ends otherwise.
        pull.runs.append(fakeRun(6, 1, "queued", {}, "2026-12-20T11:00:00Z"));
        github_->set(pull);
        QCOMPARE(reads(memory), 1);
        pull.runs[1] = fakeRun(6, 1, "in_progress", {}, "2026-12-20T11:00:00Z");
        github_->set(pull);
        QCOMPARE(reads(memory), 1);
        pull.runs[1] = fakeRun(6, 1, "completed", "cancelled", "2026-12-20T11:00:00Z");
        github_->set(pull);
        QCOMPARE(reads(memory), 1);
        QCOMPARE(reads(memory), 0);
        // Another commit, another state and another base.
        pull.head = QString(40, u'b');
        github_->set(pull);
        QCOMPARE(reads(memory), 1);
        pull.state = "CLOSED";
        github_->set(pull);
        QCOMPARE(reads(memory), 1);
        pull.base = "main";
        github_->set(pull);
        QCOMPARE(reads(memory), 1);
        QCOMPARE(reads(memory), 0);
        // What is kept does not stay for good.
        WorkflowRunMemory brief(0);
        QCOMPARE(reads(brief), 1);
        QCOMPARE(reads(brief), 1);
        // Without a batch nothing says that the runs are the same.
        github_->mark("graphql-offline");
        QCOMPARE(reads(memory), 1);
    }

    // `actions/runs` can lag behind the batch: such an answer is not kept as the present one.
    void runsThatLagAreReadAgain() {
        const QString route = openOne(1).url();
        teams::PullRequestFact fact;
        fact.state = "open";
        fact.headCommit = QString(40, u'a');
        fact.runStates = QJsonArray{QJsonObject{{"run_id", "5"},
                                                {"status", "completed"},
                                                {"conclusion", "success"},
                                                {"updated_at", "2026-12-20T10:00:00.000Z"}}};
        auto run = fact.runStates->first().toObject();
        run.insert("attempt", 1);
        run.insert("status", "in_progress");
        run.insert("conclusion", "");
        fact.workflowRuns = {run};
        WorkflowRunMemory memory;
        memory.keep(route, fact);
        QVERIFY(!memory.find(route, fact));
        run.insert("status", "completed");
        run.insert("conclusion", "success");
        fact.workflowRuns = {run};
        memory.keep(route, fact);
        QCOMPARE(memory.find(route, fact), std::optional(fact.workflowRuns));
        // A read that failed gave no runs.
        fact.workflowRuns = {};
        memory.keep(route, fact);
        QVERIFY(!memory.find(route, fact));
        fact.runStates.reset();
        QVERIFY(!memory.find(route, fact));
    }

    // Finding the pull request of a branch: one question for the branches of a repository links
    // what a question for each links.
    void branchesAreLookedUpTogether() {
        QTemporaryDir places;
        const QString place = places.filePath("widgets");
        const QStringList branches{"feat/1", "feat/2", "feat/3", "feat/4", "feat/5", "feat/6"};
        QVERIFY(fixtures::fakeCheckout(place, "Octo/Widgets", branches));
        const QString head = fixtures::fakeGit(place, {"rev-parse", "HEAD"});
        const auto set = [&](const int number, const QString& branch,
                             const std::function<void(FakePullRequest&)>& change = {}) {
            auto pull = openOne(number);
            pull.branch = branch;
            pull.head = head;
            if (change)
                change(pull);
            github_->set(pull);
        };
        set(1, "feat/1");
        set(2, "feat/2", [](auto& pull) { pull.headOwner = "someone"; });
        set(3, "feat/3", [](auto& pull) { pull.base = "main"; });
        set(4, "feat/4", [](auto& pull) { pull.head = QString(40, u'e'); });
        set(5, "feat/5");
        set(6, "feat/5"); // two from one branch
        QList<team_pull_requests::Lookup> lookups;
        for (const auto& branch : branches)
            lookups.append({.taskId = "T-" + branch,
                            .directory = place,
                            .branch = branch,
                            .integration = "integration"});

        const auto batched = team_pull_requests::findLinks(lookups, github_->tool());
        auto calls = github_->takeCalls();
        QCOMPARE(calls.value("batched links"), 1);
        QCOMPARE(calls.value("links"), 0);
        github_->mark("graphql-offline");
        const auto single = team_pull_requests::findLinks(lookups, github_->tool());
        QCOMPARE(github_->takeCalls().value("links"), 6);
        github_->mark("graphql-offline", false);

        QCOMPARE(QSet<QString>(batched.keyBegin(), batched.keyEnd()),
                 QSet<QString>(single.keyBegin(), single.keyEnd()));
        for (auto it = single.cbegin(); it != single.cend(); ++it) {
            const auto found = batched.value(it.key());
            QCOMPARE(found.url, it->url);
            QCOMPARE(found.problem, it->problem);
            QCOMPARE(found.repository, it->repository);
            QCOMPARE(found.repositoryId, it->repositoryId);
            QCOMPARE(found.branch, it->branch);
            QCOMPARE(found.integration, it->integration);
            QCOMPARE(found.unanswered, it->unanswered);
            QCOMPARE(found.quiet, it->quiet);
        }
        QCOMPARE(batched.value("T-feat/1").url, openOne(1).url());
        QVERIFY(!batched.contains("T-feat/2")); // a fork's is not the task's
        QVERIFY(batched.value("T-feat/3").problem.contains("goes into main"));
        QVERIFY(batched.value("T-feat/4").problem.contains("git fetch"));
        QVERIFY(batched.value("T-feat/5").problem.contains("More than one"));
        QVERIFY(!batched.contains("T-feat/6"));

        // A branch with more than a page of them is asked by itself.
        github_->crowd("octo/widgets", "feat/1");
        const auto crowded = team_pull_requests::findLinks(lookups, github_->tool());
        calls = github_->takeCalls();
        QCOMPARE(calls.value("batched links"), 1);
        QCOMPARE(calls.value("links"), 1);
        QCOMPARE(crowded.value("T-feat/1").url, openOne(1).url());
        // One branch is one question either way.
        (void)team_pull_requests::findLinks({lookups.first()}, github_->tool());
        calls = github_->takeCalls();
        QCOMPARE(calls.value("batched links"), 0);
        QCOMPARE(calls.value("links"), 1);
    }
};

QTEST_GUILESS_MAIN(TeamPullRequestReadsTest)
#include "TeamPullRequestReadsTest.moc"
