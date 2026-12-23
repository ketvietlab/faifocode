// ADR 0118: a task is done when its pull request is merged on the remote, or when the leader
// closes it by hand. The coordinator cases use a fake runtime and a fake remote; the probe and
// the git cases a temporary repository and a stand-in for the GitHub tool. No network.
#include "AgentTestFixture.h"
#include "TeamFakeHost.h"
#include "TestPaths.h"
#include "runtime/TeamGit.h"
#include "runtime/TeamPullRequestBatch.h"
#include "runtime/TeamPullRequestStreams.h"
#include "runtime/TeamPullRequests.h"
#include "runtime/WorkspacePullRequests.h"
#include "storage/LocalJournal.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <atomic>
#include <memory>

using namespace faifocode::daemon;
using namespace team_test;

namespace {

const QString pullRequest = QStringLiteral("https://example.invalid/shop/pull/7");
const QString mergeCommit = QStringLiteral("0123456789abcdef0123456789abcdef01234567");

QString git(const QString& directory, const QStringList& arguments) {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start("git",
                  QStringList{"-c", "user.email=t@example.com", "-c", "user.name=T"} + arguments);
    if (!process.waitForFinished(15000) || process.exitCode() != 0) {
        qWarning("%s", process.readAllStandardError().constData());
        return QStringLiteral("<failed>");
    }
    return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
}

} // namespace

class TeamDoneTest final : public QObject {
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
    QString task(const QString& title, const QStringList& depends = {}) {
        QString id;
        (void)teams_->createTask(team_, {.title = title, .lane = "Web", .dependsOn = depends},
                                 "lead", &id);
        return id;
    }
    void recordPullRequest(const QString& id, const QString& url = pullRequest) {
        QVERIFY(teams_->updateTask(team_, id, {{"pull_request", url}}, "lead").ok());
    }
    // Brings a new task to `to`, with dev1 as its owner from In progress on.
    void bringTo(const QString& id, const QString& to) {
        if (to == state::todo)
            return;
        QVERIFY(teams_->assignTask(team_, id, "dev1", "lead").ok());
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        if (to == state::blocked)
            QVERIFY(teams_->moveTask(team_, id, state::blocked, "dev1", "Which colour?").ok());
        if (to == state::inReview || to == state::ready)
            QVERIFY(teams_->moveTask(team_, id, state::inReview, "dev1").ok());
        if (to == state::ready)
            finishReview(*teams_, "rev", "Verdict: no findings", true);
        QCOMPARE(get(id).state, to);
    }
    void merge(const QString& url = pullRequest) {
        for (const Task& task : team().tasks)
            if (task.pullRequest == url) {
                host_.pullRequests.insert(
                    url,
                    {.state = QStringLiteral("merged"),
                     .mergeCommit = mergeCommit,
                     .error = {},
                     .headCommit = task.headCommit,
                     .headBranch = task.branch,
                     .baseBranch = taskScope(team(), task).integrationBranch,
                     .url = url,
                     .repositoryId = host_.completionRepository(team(), task).value_or(QString{})});
                return;
            }
    }
    const Team& team() { return *teams_->team(team_); }
    const Task& get(const QString& id) { return *team().task(id); }
    QList<HistoryEntry> history(const QString& id, const QString& kind) {
        QList<HistoryEntry> entries;
        for (const HistoryEntry& entry : get(id).history)
            if (entry.kind == kind)
                entries.append(entry);
        return entries;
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
        team_ = teams_->create(standardTeam(), "user").teamId;
        QVERIFY(team_ > 0);
    }

    // Criteria 1 and 2: from every state that is not done, with the pull request and the merge
    // commit in the history, and nothing left waiting for the task.
    void aMergedPullRequestCompletesOnlyAcceptedReadyWork() {
        const QStringList states{state::todo, state::inProgress, state::inReview, state::ready,
                                 state::blocked};
        for (const QString& from : states) {
            init();
            QVERIFY(teams_->update(team_, {{"merge_policy", "user"}}, "user").ok());
            const QString id = task("Cart");
            recordPullRequest(id);
            bringTo(id, from);
            teams_->checkPullRequests(team_);
            QVERIFY2(get(id).state == from, qPrintable(from));
            merge();
            teams_->checkPullRequests(team_);
            if (from != state::ready) {
                QCOMPARE(get(id).state, from);
                QVERIFY(history(id, "merged").isEmpty());
                continue;
            }
            QCOMPARE(get(id).state, state::done);
            const QList<HistoryEntry> merged = history(id, "merged");
            QCOMPARE(merged.size(), 1);
            QVERIFY(merged.first().text.contains(pullRequest));
            QVERIFY(merged.first().text.contains(mergeCommit.left(12)));
            QCOMPARE(merged.first().data.value("pull_request").toString(), pullRequest);
            QCOMPARE(merged.first().data.value("merge_commit").toString(), mergeCommit);
            QVERIFY(!firstReviews(team()).queue.contains(id));
            QVERIFY(firstReviews(team()).reviewing != id);
            QCOMPARE(team().openDecisions(), 0);
            QCOMPARE(updates("goal_reached"), 1);
        }
    }

    void aMergedPullRequestCannotDiscardAnInFlightReview() {
        const QString id = task("Cart");
        recordPullRequest(id);
        bringTo(id, state::inReview);
        QCOMPARE(firstReviews(team()).reviewing, id);
        const QString request = firstReviews(team()).message;
        merge();
        teams_->checkPullRequests(team_);
        QCOMPARE(get(id).state, state::inReview);
        QCOMPARE(firstReviews(team()).message, request);
        teams_->reviewFinished("rev", request, "Verdict: findings\n- a bug", false);
        QVERIFY(get(id).state != state::done);
    }

    void aMergeDecisionOfAMergedReadyTaskIsWithdrawn() {
        QVERIFY(teams_->update(team_, {{"merge_policy", "user"}}, "user").ok());
        const QString id = task("Cart");
        recordPullRequest(id);
        bringTo(id, state::ready);
        QCOMPARE(team().openDecisions(), 1);
        merge();
        teams_->checkPullRequests(team_);
        QCOMPARE(get(id).state, state::done);
        QCOMPARE(team().openDecisions(), 0);
    }

    void workMergedWhileTheDaemonWasStoppedIsReconciledAtLoad() {
        const QString id = task("Cart");
        recordPullRequest(id);
        bringTo(id, state::ready);
        merge();
        teams_.reset();
        open();
        QCOMPARE(get(id).state, state::done);
    }

    // Criterion 3: a branch with no commit of its own says nothing about the work.
    void anOpenPullRequestWithAnUnchangedTeamBranchStaysReady() {
        const QString id = task("Cart");
        recordPullRequest(id);
        // The work is in another repository: the team branch keeps pointing at the commit it
        // was cut from, which the integration branch contains.
        host_.heads.insert(QStringLiteral("team/%1/%2").arg(team_).arg(id), QStringLiteral("base"));
        bringTo(id, state::inReview);
        finishReview(*teams_, "rev", "Verdict: no findings", true);
        // An unreadable/unattributed source cannot mint exact-head acceptance.
        QVERIFY(get(id).headCommit.isEmpty());
        host_.merged.insert(id);
        teams_->checkMerged(team_);
        QCOMPARE(get(id).state, state::blocked);
        QVERIFY(history(id, "merged").isEmpty());
    }

    // A branch that took in the integration branch is contained in it with commits that are
    // not its own; with a pull request recorded, only the pull request decides.
    void anOpenPullRequestStaysReadyWhenGitSaysTheBranchIsContained() {
        const QString id = task("Cart");
        recordPullRequest(id);
        bringTo(id, state::ready);
        QVERIFY(get(id).headCommit != get(id).baseCommit);
        host_.merged.insert(id);
        teams_->checkMerged(team_);
        QCOMPARE(get(id).state, state::ready);
        merge();
        teams_->checkMerged(team_);
        QCOMPARE(get(id).state, state::done);
        QVERIFY(!history(id, "merged").first().text.contains("contains it"));
    }

    void aTaskWithoutAPullRequestIsStillDoneWhenItsOwnCommitsAreMerged() {
        const QString id = task("Cart");
        bringTo(id, state::ready);
        host_.merged.insert(id);
        teams_->checkMerged(team_);
        QCOMPARE(get(id).state, state::done);
        const QList<HistoryEntry> merged = history(id, "merged");
        QCOMPARE(merged.size(), 1);
        QVERIFY(merged.first().text.contains("integration contains it"));
    }

    // The owner reports the pull request after the review accepted the head: a report, not
    // a change of the work, so the task stays ready and its merge finishes it.
    void aPullRequestReportedAfterAcceptanceKeepsTheTaskReady() {
        const QString id = task("Cart");
        bringTo(id, state::ready);
        QVERIFY(teams_
                    ->updateTask(team_, id,
                                 {{"pull_request", pullRequest},
                                  {"note", "PR opened at the reviewed head."}},
                                 "dev1")
                    .ok());
        QCOMPARE(get(id).state, state::ready);
        QVERIFY(get(id).reviewBlock.isEmpty());
        merge();
        teams_->checkPullRequests(team_);
        QCOMPARE(get(id).state, state::done);
        QCOMPARE(history(id, "merged").size(), 1);
    }

    // A merged pull request the daemon cannot take as the completion asks the user once,
    // instead of leaving the team to wait for a close no member can make.
    void aMergeThatCannotBeVerifiedAsksTheUserOnceAndTheirAnswerClosesTheTask() {
        const QString id = task("Cart");
        recordPullRequest(id);
        bringTo(id, state::ready);
        merge();
        host_.pullRequests[pullRequest].headCommit = QStringLiteral("f").repeated(40);
        teams_->checkPullRequests(team_);
        teams_->checkPullRequests(team_);
        QVERIFY(get(id).state != state::done);
        QStringList asked;
        for (const Decision& decision : team().decisions)
            if (decision.kind == decision_kind::mergedUnverified && decision.taskId == id)
                asked.append(decision.id);
        QCOMPARE(asked.size(), 1);
        const Decision* decision = team().decision(asked.first());
        QCOMPARE(decision->state, QStringLiteral("open"));
        QVERIFY(
            teams_->answerDecision(team_, asked.first(), decision->choices.first(), "user").ok());
        QCOMPARE(get(id).state, state::done);
        QCOMPARE(history(id, "user_completion_override").size(), 1);
    }

    // The dependent keeps its review, so nothing else would offer its merge afterwards.
    void aReadyDependentIsOfferedWhenTheUserClosesWhatItWaitedFor() {
        const QString first = task("Api");
        const QString second = task("Cart");
        recordPullRequest(first);
        bringTo(first, state::ready);
        bringTo(second, state::inProgress);
        QVERIFY(
            teams_->updateTask(team_, second, {{"depends_on", QJsonArray{first}}}, "lead").ok());
        QVERIFY(teams_->moveTask(team_, second, state::inReview, "dev1").ok());
        finishReview(*teams_, "rev", "Verdict: no findings", true);
        QCOMPARE(get(second).state, state::ready);
        QVERIFY(!get(second).mergeOffered);
        merge();
        host_.pullRequests[pullRequest].headCommit = QStringLiteral("f").repeated(40);
        teams_->checkPullRequests(team_);
        QString asked;
        for (const Decision& decision : team().decisions)
            if (decision.kind == decision_kind::mergedUnverified)
                asked = decision.id;
        QVERIFY(!asked.isEmpty());
        QVERIFY(!get(second).mergeOffered);
        QVERIFY(
            teams_->answerDecision(team_, asked, team().decision(asked)->choices.first(), "user")
                .ok());
        QCOMPARE(get(first).state, state::done);
        QCOMPARE(get(second).state, state::ready);
        QVERIFY(get(second).mergeOffered);
    }

    void keepingAnUnverifiedMergeOpenIsNotAskedAgain() {
        const QString id = task("Cart");
        recordPullRequest(id);
        bringTo(id, state::ready);
        merge();
        host_.pullRequests[pullRequest].headCommit = QStringLiteral("f").repeated(40);
        teams_->checkPullRequests(team_);
        QString asked;
        for (const Decision& decision : team().decisions)
            if (decision.kind == decision_kind::mergedUnverified)
                asked = decision.id;
        QVERIFY(!asked.isEmpty());
        QVERIFY(teams_->answerDecision(team_, asked, team().decision(asked)->choices.at(1), "user")
                    .ok());
        QVERIFY(get(id).state != state::done);
        teams_->checkPullRequests(team_);
        int count = 0;
        for (const Decision& decision : team().decisions)
            count += decision.kind == decision_kind::mergedUnverified ? 1 : 0;
        QCOMPARE(count, 1);
    }

    // Criterion 5.
    void aDependentStartsOnceItsDependencyIsMergedWithoutTheLeader() {
        const QString first = task("Api");
        const QString second = task("Cart", {first});
        recordPullRequest(first);
        bringTo(first, state::ready);
        QVERIFY(teams_->assignTask(team_, second, "dev2", "lead").ok());
        const TeamResult refused = teams_->moveTask(team_, second, state::inProgress, "dev2");
        QVERIFY(!refused.ok());
        QCOMPARE(refused.error->code, QStringLiteral("dependencies_open"));
        merge();
        teams_->checkPullRequests(team_);
        QCOMPARE(get(first).state, state::done);
        QVERIFY(teams_->moveTask(team_, second, state::inProgress, "dev2").ok());
    }

    // Criterion 7: an error keeps the state and is said once, until the reason changes.
    void anErrorKeepsTheStateAndIsShownOnce() {
        const QString id = task("Cart");
        recordPullRequest(id);
        bringTo(id, state::inReview);
        host_.pullRequests.insert(pullRequest,
                                  {.state = {}, .mergeCommit = {}, .error = "offline"});
        for (int i = 0; i < 3; ++i)
            teams_->checkPullRequests(team_);
        QCOMPARE(host_.pullRequestAsks.size(), 3);
        QCOMPARE(get(id).state, state::inReview);
        QCOMPARE(history(id, "pull_request").size(), 1);
        QVERIFY(history(id, "pull_request").first().text.contains("offline"));
        QCOMPARE(updates("pull_request_unchecked"), 1);
        host_.pullRequests.insert(pullRequest,
                                  {.state = {}, .mergeCommit = {}, .error = "not signed in"});
        teams_->checkPullRequests(team_);
        QCOMPARE(history(id, "pull_request").size(), 2);
        QCOMPARE(get(id).state, state::inReview);
    }

    void withoutAWayToAskTheRemoteNothingIsDone() {
        struct Plain final : TeamHostPort {
            std::optional<TeamConversation> teamConversation(const QString&) const override {
                return std::nullopt;
            }
            QString conversationRepository(const QString&) const override { return {}; }
        } plain;
        const QString id = task("Cart");
        recordPullRequest(id);
        teams_.reset();
        TeamCoordinator teams(journal_.get(), &plain);
        teams.setPullRequestPeriod(60 * 60 * 1000, 0);
        teams.load();
        teams.checkPullRequests(team_);
        const Task* now = teams.team(team_)->task(id);
        QCOMPARE(now->state, state::todo);
        QCOMPARE(now->history.last().kind, QStringLiteral("pull_request"));
    }

    void requestsToTheRemoteAreBounded() {
        teams_->setPullRequestPeriod(60 * 60 * 1000, 60 * 1000);
        const int count = TeamCoordinator::maxPullRequestsPerCheck + 5;
        for (int i = 0; i < count; ++i) {
            const QString id = task(QStringLiteral("Task %1").arg(i));
            recordPullRequest(id, QStringLiteral("https://example.invalid/shop/pull/%1").arg(i));
        }
        // Two tasks of one pull request are one request.
        recordPullRequest(task("Same"), QStringLiteral("https://example.invalid/shop/pull/0"));
        teams_->checkPullRequests(team_);
        teams_->checkPullRequests(team_);
        teams_->checkMerged(team_);
        QCOMPARE(host_.pullRequestAsks.size(), 1);
        QCOMPARE(host_.pullRequestAsks.first().size(), TeamCoordinator::maxPullRequestsPerCheck);
        teams_->setPullRequestPeriod(60 * 60 * 1000, 0);
        teams_->checkPullRequests(team_);
        QCOMPARE(host_.pullRequestAsks.size(), 2);
        QSet<QString> asked;
        for (const QStringList& urls : host_.pullRequestAsks)
            for (const QString& url : urls)
                asked.insert(url);
        QCOMPARE(asked.size(), count);
    }

    // A pull request that never answers ends its batch every time. It sorts first here, so a
    // check that always started at the beginning would never ask the others; the next check
    // starts after it, and every other task is done within one check per page.
    void aPullRequestThatNeverAnswersStarvesNoOther_data() {
        QTest::addColumn<int>("count");
        QTest::newRow("2") << 2;
        QTest::newRow("a page") << TeamCoordinator::maxPullRequestsPerCheck;
        QTest::newRow("two pages") << 2 * TeamCoordinator::maxPullRequestsPerCheck;
    }
    void aPullRequestThatNeverAnswersStarvesNoOther() {
        QFETCH(int, count);
        const auto url = [](int i) {
            return QStringLiteral("https://example.invalid/shop/pull/%1").arg(i, 3, 10, QChar('0'));
        };
        QStringList ids;
        for (int i = 0; i < count; ++i) {
            ids << task(QStringLiteral("Task %1").arg(i));
            recordPullRequest(ids.last(), url(i));
            if (i > 0)
                merge(url(i));
        }
        host_.hangingPullRequests.insert(url(0));
        const int pages = (count + TeamCoordinator::maxPullRequestsPerCheck - 1) /
                          TeamCoordinator::maxPullRequestsPerCheck;
        // The first check asks the hanging one and stops; then one check per page.
        for (int check = 0; check < pages + 1; ++check)
            teams_->checkPullRequests(team_);
        QCOMPARE(host_.pullRequestAsks.size(), pages + 1);
        // The page it was given starts with the hanging one, which ends the batch at once.
        QCOMPARE(host_.pullRequestAsks.first().first(), url(0));
        QCOMPARE(host_.pullRequestAsks.at(1).first(), url(1));
        for (const QStringList& asked : host_.pullRequestAsks)
            QVERIFY(asked.size() <= TeamCoordinator::maxPullRequestsPerCheck);
        for (int i = 1; i < count; ++i) {
            // Fair probing is not authorization: these To do tasks have no
            // accepted head and must stay unfinished despite remote merge facts.
            QVERIFY(get(ids.at(i)).state != state::done);
            QVERIFY(!history(ids.at(i), "pull_request").isEmpty());
        }
        QVERIFY(get(ids.first()).state != state::done);
        QCOMPARE(history(ids.first(), "pull_request").size(), 1);
    }

    // Criterion 6.
    void theLeaderCannotReplaceReviewAndMergeProofWithAHash() {
        const QString id = task("Cart");
        bringTo(id, state::inProgress);
        for (const QString& actor : {"dev1", "rev", "user"}) {
            const TeamResult refused = teams_->closeTask(team_, id, mergeCommit, "In", actor);
            QVERIFY2(!refused.ok(), qPrintable(actor));
            QCOMPARE(refused.error->code, QStringLiteral("role_forbidden"));
        }
        QCOMPARE(teams_->closeTask(team_, id, "soon", "In", "lead").error->code,
                 QStringLiteral("invalid_payload"));
        QCOMPARE(teams_->closeTask(team_, id, mergeCommit, " ", "lead").error->code,
                 QStringLiteral("invalid_payload"));
        QCOMPARE(get(id).state, state::inProgress);
        QCOMPARE(teams_->closeTask(team_, id, mergeCommit, "Claimed merge", "lead").error->code,
                 QStringLiteral("review_required"));
        QVERIFY(teams_->moveTask(team_, id, state::done, "user", "Intentional override", {}, true)
                    .ok());
        QCOMPARE(get(id).state, state::done);
        const QList<HistoryEntry> closed = history(id, "user_completion_override");
        QCOMPARE(closed.size(), 1);
        QCOMPARE(closed.first().actor, QStringLiteral("user"));
        QCOMPARE(closed.first().data.value("authority").toString(),
                 QStringLiteral("authenticated_user"));
        QCOMPARE(closed.first().data.value("verified_merge").toBool(true), false);
        QCOMPARE(teams_->closeTask(team_, id, pullRequest, "Again", "lead").error->code,
                 QStringLiteral("invalid_transition"));
    }

    // The probe reads the tool's answer; a squash merge is a merged pull request too.
    void theProbeReadsTheToolsAnswer() {
        const auto merged = team_pull_requests::parse(
            R"({"state":"MERGED","mergeCommit":{"oid":"0123456789abcdef0123456789abcdef01234567"}})");
        QCOMPARE(merged.state, QStringLiteral("merged"));
        QCOMPARE(merged.mergeCommit, mergeCommit);
        const auto open = team_pull_requests::parse(
            R"({"state":"OPEN","mergeCommit":null,"title":"Draft docs","isDraft":true})");
        QCOMPARE(open.title, QStringLiteral("Draft docs"));
        QVERIFY(open.draft);
        QCOMPARE(open.state, QStringLiteral("open"));
        QVERIFY(open.mergeCommit.isEmpty());
        QCOMPARE(team_pull_requests::parse(R"({"state":"CLOSED"})").state,
                 QStringLiteral("closed"));
        const auto garbage = team_pull_requests::parse("not json");
        QVERIFY(garbage.state.isEmpty());
        QVERIFY(!garbage.error.isEmpty());
    }

    void workspaceProjectionRequiresCommitAndRepositoryIdentity() {
#ifdef Q_OS_WIN
        QSKIP("The GitHub fixture is a POSIX shell script.");
#else
        QTemporaryDir checkout;
        QVERIFY(checkout.isValid());
        QCOMPARE(git(checkout.path(), {"init", "-q", "-b", "draft-docs"}), QString{});
        QCOMPARE(git(checkout.path(), {"commit", "-q", "--allow-empty", "-m", "Docs"}), QString{});
        QCOMPARE(git(checkout.path(), {"remote", "add", "origin",
                                       "https://github.com/cinder-labs/cinder-trail.git"}),
                 QString{});
        const auto head = git(checkout.path(), {"rev-parse", "HEAD"});
        const QString route =
            QStringLiteral("https://github.com/cinder-labs/cinder-trail/pull/418");
        const QString foreign = QStringLiteral("https://github.com/another/cinder-trail/pull/418");
        const QString other =
            QStringLiteral("https://github.com/cinder-labs/cinder-trail/pull/419");
        QFile gh(checkout.filePath("gh"));
        QVERIFY(gh.open(QIODevice::WriteOnly));
        const QByteArray script = QStringLiteral(R"(#!/bin/sh
case "$1 $2" in
  'pr list')
    printf '%s\n' '[{"url":"%1","headRefName":"draft-docs","headRefOid":"%3","baseRefName":"integration","isCrossRepository":false},{"url":"%2","headRefName":"draft-docs","headRefOid":"%3","baseRefName":"integration","isCrossRepository":false}]'
    ;;
  'pr view')
    case "$3" in
      '%1') base=integration ;;
      '%4') base=develop ;;
      *) exit 1 ;;
    esac
    printf '%s\n' '{"url":"'"$3"'","headRefName":"draft-docs","headRefOid":"%3","baseRefName":"'"$base"'","state":"OPEN","title":"Draft docs","isDraft":true,"statusCheckRollup":[{"status":"COMPLETED","conclusion":"SUCCESS"}]}'
    ;;
  *) exec cat "$(dirname "$0")/runs.json" ;;
esac
)")
                                      .arg(route, foreign, head, other)
                                      .toUtf8();
        QCOMPARE(gh.write(script), script.size());
        gh.close();
        QVERIFY(gh.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                  QFileDevice::ExeOwner));

        const auto writeRun = [&](const QString& status, const QString& conclusion) {
            const QJsonObject run{
                {"id", 74},
                {"run_attempt", 2},
                {"head_sha", head},
                {"status", status},
                {"conclusion", conclusion},
                {"pull_requests", QJsonArray{QJsonObject{{"number", 418}}}},
                {"repository", QJsonObject{{"full_name", "cinder-labs/cinder-trail"}}},
                {"updated_at", "2026-12-12T07:10:45Z"}};
            auto unassociated = run;
            unassociated.insert("id", 75);
            unassociated.insert("pull_requests", QJsonArray{});
            unassociated.insert("status", "completed");
            unassociated.insert("conclusion", "failure");
            const auto body =
                QJsonDocument(QJsonObject{{"workflow_runs", QJsonArray{run, unassociated}}})
                    .toJson();
            QFile file(checkout.filePath("runs.json"));
            return file.open(QIODevice::WriteOnly) && file.write(body) == body.size();
        };
        QVERIFY(writeRun("in_progress", {}));

        using workspace_pull_requests::Link;
        const QList<Link> links{{route, checkout.path(), "draft-docs", "integration", "T-1", {}},
                                {route, checkout.path(), "draft-docs", "integration", "T-2", {}},
                                {foreign, checkout.path(), "draft-docs", "integration", "T-3", {}},
                                {other, checkout.path(), "draft-docs", "develop", "T-4", {}}};
        // The rows without when they were read, which differs between two reads.
        const auto undated = [](const QJsonObject& snapshot) {
            QJsonArray rows;
            for (const auto& value : snapshot.value("rows").toArray()) {
                auto row = value.toObject();
                row.remove("read_at");
                rows.append(row);
            }
            return rows;
        };
        const auto teamRows = [&] {
            return undated(workspace_pull_requests::read({}, links, nullptr, gh.fileName()));
        };
        const auto rows = teamRows();
        QCOMPARE(rows.size(), 2);
        const auto row = rows.first().toObject();
        QCOMPARE(row.value("tasks").toArray(), (QJsonArray{"T-1", "T-2"}));
        QCOMPARE(row.value("head_commit").toString(), head);
        QCOMPARE(row.value("ci").toString(), QStringLiteral("running"));
        QVERIFY(row.value("draft").toBool());
        const auto otherRow = rows.last().toObject();
        QCOMPARE(otherRow.value("number").toInt(), 419);
        QCOMPARE(otherRow.value("head_commit").toString(), head);
        QCOMPARE(otherRow.value("ci").toString(), QStringLiteral("passed"));

        const auto conversation =
            workspace_pull_requests::read(checkout.path(), {}, nullptr, gh.fileName());
        const auto direct = undated(conversation);
        QCOMPARE(direct.size(), 1);
        QVERIFY(direct.first().toObject().value("tasks").toArray().isEmpty());

        // Exercise the authenticated desktop read model through the real SessionHost.
        const QByteArray path = qgetenv("PATH");
        qputenv("PATH", checkout.path().toUtf8() + ':' + path);
        const auto restore = qScopeGuard([&] { qputenv("PATH", path); });
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        QVERIFY(fixture.journal->upsertSession(
            {"draft-session", checkout.path(), "codex", {}, {}, "ready"}));
        QVERIFY(fixture.journal->upsertSession(
            {"other-session", directory_.path(), "codex", {}, {}, "ready"}));
        fixture.restart();
        const auto readScope = [&](const QString& id, const QString& client = "desktop-test") {
            QJsonObject reply;
            fixture.host->handleCommandDeferred(
                agent_test::request("pull_requests.get", {{"scope", "conversation"}, {"id", id}}),
                client, [&](const auto& result) { reply = result; });
            return reply;
        };
        QSignalSpy notices(fixture.host.get(), &SessionHost::noticeReady);
        QCOMPARE(readScope("draft-session", "cloud-control-v2").value("error_code").toString(),
                 QStringLiteral("forbidden"));
        QCOMPARE(readScope("draft-session").value("freshness").toString(),
                 QStringLiteral("loading"));
        QTRY_VERIFY_WITH_TIMEOUT(std::any_of(notices.cbegin(), notices.cend(),
                                             [](const auto& args) {
                                                 return args.first().toString() ==
                                                            QStringLiteral(
                                                                "pull_requests.changed") &&
                                                        args.last().toJsonObject().value("id") ==
                                                            QStringLiteral("draft-session");
                                             }),
                                 12000);
        QCOMPARE(undated(readScope("draft-session")), direct);
        QVERIFY(readScope("other-session").value("rows").toArray().isEmpty());
        QVERIFY(writeRun("completed", "failure"));
        const auto completed =
            undated(workspace_pull_requests::read(checkout.path(), {}, nullptr, gh.fileName()));
        QCOMPARE(completed.size(), 1);
        auto failed = direct.first().toObject();
        failed.insert("ci", "failed");
        QCOMPARE(completed.first().toObject(), failed);
        auto failedTeamRow = row;
        failedTeamRow.insert("ci", "failed");
        QCOMPARE(teamRows(), (QJsonArray{failedTeamRow, otherRow}));

        QCOMPARE(git(checkout.path(), {"commit", "-q", "--allow-empty", "-m", "Later"}), QString{});
        const auto obsolete =
            workspace_pull_requests::read(checkout.path(), {}, nullptr, gh.fileName());
        QVERIFY(obsolete.value("rows").toArray().isEmpty());
#endif
    }

    // A team's pull requests are read with one GraphQL request per repository; only what
    // that answer leaves out is asked one by one.
    void teamPullRequestsAreReadInOneRequestPerRepository() {
#ifdef Q_OS_WIN
        QSKIP("The GitHub fixture is a POSIX shell script.");
#else
        const QString query = team_pull_requests::batchQuery({418, 419});
        QVERIFY(query.contains("p0:pullRequest(number:418)"));
        QVERIFY(query.contains("p1:pullRequest(number:419)"));

        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString head = QString(40, u'a');
        const QString first = "https://github.com/cinder-labs/cinder-trail/pull/418";
        const QString second = "https://github.com/cinder-labs/cinder-trail/pull/419";
        const QString missing = "https://github.com/cinder-labs/cinder-trail/pull/420";
        const auto node = [&head](const QString& url, const QString& state,
                                  const QJsonArray& checks) {
            return QJsonObject{
                {"url", url},
                {"state", state},
                {"title", "Docs"},
                {"isDraft", false},
                {"headRefOid", head},
                {"headRefName", "draft-docs"},
                {"baseRefName", "integration"},
                {"mergeCommit", QJsonValue::Null},
                {"commits",
                 QJsonObject{
                     {"nodes",
                      QJsonArray{QJsonObject{
                          {"commit",
                           QJsonObject{
                               {"statusCheckRollup",
                                QJsonObject{{"contexts", QJsonObject{{"nodes", checks}}}}}}}}}}}}};
        };
        const QJsonArray passed{QJsonObject{
            {"__typename", "CheckRun"}, {"status", "COMPLETED"}, {"conclusion", "SUCCESS"}}};
        const QJsonArray running{
            QJsonObject{{"__typename", "CheckRun"}, {"status", "IN_PROGRESS"}, {"conclusion", ""}}};
        const auto answer =
            QJsonDocument(
                QJsonObject{
                    {"data",
                     QJsonObject{{"repository", QJsonObject{{"p0", node(first, "OPEN", passed)},
                                                            {"p1", node(second, "MERGED", running)},
                                                            {"p2", QJsonValue::Null}}}}}})
                .toJson(QJsonDocument::Compact);
        const auto parsed = team_pull_requests::parseBatch(answer, {first, second, missing});
        QCOMPARE(parsed.size(), 2);
        QCOMPARE(parsed.value(first).state, QStringLiteral("open"));
        QCOMPARE(parsed.value(first).checkRollup.value("succeeded").toInt(), 1);
        QCOMPARE(parsed.value(second).state, QStringLiteral("merged"));
        QCOMPARE(parsed.value(second).checkRollup.value("pending").toInt(), 1);
        QVERIFY(!parsed.contains(missing));

        // The fixture answers GraphQL and counts every `gh pr view`; a pull request the
        // GraphQL answer leaves out is still read one by one.
        QFile answerFile(directory.filePath("graphql.json"));
        QVERIFY(answerFile.open(QIODevice::WriteOnly));
        answerFile.write(answer);
        answerFile.close();
        QFile gh(directory.filePath("gh"));
        QVERIFY(gh.open(QIODevice::WriteOnly));
        const QByteArray script = QStringLiteral(R"sh(#!/bin/sh
dir="$(dirname "$0")"
case "$1 $2" in
  'api graphql') echo graphql >> "$dir/calls"; cat "$dir/graphql.json" ;;
  'pr view')
    echo "view $3" >> "$dir/calls"
    printf '%s\n' '{"url":"'"$3"'","headRefName":"draft-docs","headRefOid":"%1","baseRefName":"integration","state":"CLOSED","title":"Late","isDraft":false,"statusCheckRollup":[]}'
    ;;
  *) printf '%s\n' '{"workflow_runs":[]}' ;;
esac
)sh")
                                      .arg(head)
                                      .toUtf8();
        QCOMPARE(gh.write(script), script.size());
        gh.close();
        QVERIFY(gh.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                  QFileDevice::ExeOwner));
        // Each link is tethered to a checkout whose origin is the pull requests' repository.
        const QString repository = directory.filePath("repo");
        QVERIFY(QDir().mkpath(repository));
        QCOMPARE(git(repository, {"init", "-q", "-b", "integration"}), QString{});
        QCOMPARE(git(repository, {"remote", "add", "origin",
                                  "https://github.com/cinder-labs/cinder-trail.git"}),
                 QString{});
        using workspace_pull_requests::Link;
        const QList<Link> links{{first, repository, "draft-docs", "integration", "T-1", {}},
                                {second, repository, "draft-docs", "integration", "T-2", {}},
                                {missing, repository, "draft-docs", "integration", "T-3", {}}};
        const auto result = workspace_pull_requests::read({}, links, nullptr, gh.fileName());
        const auto rows = result.value("rows").toArray();
        QCOMPARE(rows.size(), 3);
        // The one read by itself comes without its review and comments.
        QCOMPARE(result.value("freshness").toString(), QStringLiteral("stale"));
        QCOMPARE(rows.at(0).toObject().value("ci").toString(), QStringLiteral("passed"));
        QCOMPARE(rows.at(1).toObject().value("state").toString(), QStringLiteral("merged"));
        QCOMPARE(rows.at(1).toObject().value("ci").toString(), QStringLiteral("running"));
        QCOMPARE(rows.at(2).toObject().value("state").toString(), QStringLiteral("closed"));
        QFile calls(directory.filePath("calls"));
        QVERIFY(calls.open(QIODevice::ReadOnly));
        const auto asked = calls.readAll().trimmed().split('\n');
        QCOMPARE(asked.count("graphql"), 1);
        QCOMPARE(asked.first(), QByteArray("graphql"));
        for (const auto& call : asked.mid(1))
            QCOMPARE(call, "view " + missing.toUtf8());
#endif
    }

    void partialMonitorUpdatesKeepUnverifiedTeamRowsStale() {
        using namespace workspace_pull_requests;
        const QString firstUrl = "https://github.com/octo/widgets/pull/4";
        const QString secondUrl = "https://github.com/octo/widgets/pull/5";
        const QList<Link> links{{.url = firstUrl}, {.url = secondUrl}};
        // A `current` snapshot has every review, conflict and comment.
        const QJsonObject first{{"repository", "octo/widgets"},
                                {"number", 4},
                                {"state", "open"},
                                {"conflict", false},
                                {"comment_times", QJsonArray{}}};
        auto second = first;
        second.insert("number", 5);
        const QJsonObject initial{{"freshness", "current"}, {"rows", QJsonArray{first, second}}};
        auto merged = first;
        merged.insert("state", "merged");

        const auto failed = mergeTeamMonitor(initial, links, {firstUrl, secondUrl}, {merged});
        QCOMPARE(failed.value("freshness").toString(), QStringLiteral("stale"));
        QCOMPARE(failed.value("rows").toArray(), (QJsonArray{merged, second}));
        QCOMPARE(mergeTeamMonitor(failed, links, {firstUrl}, {merged}), failed);
        QCOMPARE(mergeTeamMonitor(failed, links, {firstUrl, secondUrl}, {merged, second})
                     .value("freshness")
                     .toString(),
                 QStringLiteral("current"));
    }

    // T-3: a pull request a workflow opened from the task's branch is recorded on that task
    // (and no other), once, and wakes the leader. A person's own record is never replaced.
    void aPullRequestOpenedFromATasksBranchIsLinkedToThatTask() {
        const QString id = task("Cart");
        const QString other = task("Checkout");
        bringTo(id, state::inProgress);
        QVERIFY(teams_->assignTask(team_, other, "dev2", "lead").ok());
        QVERIFY(teams_->moveTask(team_, other, state::inProgress, "dev2").ok());
        QVERIFY(!get(id).branch.isEmpty());
        QVERIFY(get(id).branch != get(other).branch);
        host_.branchPullRequests.insert(get(id).branch, pullRequest);
        teams_->checkPullRequests(team_);
        QCOMPARE(get(id).pullRequest, pullRequest);
        QVERIFY(get(other).pullRequest.isEmpty());
        QCOMPARE(history(id, "pull_request").size(), 1);
        QCOMPARE(updates("pull_request_linked"), 1);
        bool woke = false;
        for (const TeamUpdateRecord& update : journal_->teamUpdates(team_, false, 300))
            woke = woke || (update.kind == "pull_request_linked" && update.actionable);
        QVERIFY(woke);
        // Linked: it is checked like any recorded pull request, and not looked for again.
        host_.linkAsks.clear();
        teams_->checkPullRequests(team_);
        QVERIFY(!host_.linkAsks.contains(id));
        QCOMPARE(updates("pull_request_linked"), 1);
        // Its merge finishes the task once the reviewer accepted it (ADR 0134).
        QVERIFY(teams_->moveTask(team_, id, state::inReview, "dev1").ok());
        finishReview(*teams_, "rev", "Verdict: no findings", true);
        QCOMPARE(get(id).state, state::ready);
        merge();
        teams_->checkPullRequests(team_);
        QCOMPARE(get(id).state, state::done);
    }

    void aRecordedPullRequestIsNotReplacedByTheOneFoundForTheBranch() {
        const QString id = task("Cart");
        recordPullRequest(id);
        bringTo(id, state::inProgress);
        host_.branchPullRequests.insert(get(id).branch,
                                        QStringLiteral("https://example.invalid/shop/pull/99"));
        teams_->checkPullRequests(team_);
        QCOMPARE(get(id).pullRequest, pullRequest);
        QVERIFY(!host_.linkAsks.contains(id));
    }

    // T-3: a pull request closed and then open again changes state: the leader is woken.
    void aReopenedPullRequestWakesTheLeader() {
        const QString id = task("Cart");
        recordPullRequest(id);
        bringTo(id, state::inReview);
        host_.pullRequests.insert(pullRequest, {.state = "closed", .mergeCommit = {}, .error = {}});
        teams_->checkPullRequests(team_);
        QCOMPARE(updates("pull_request_changed"), 0);
        host_.pullRequests.insert(pullRequest, {.state = "open", .mergeCommit = {}, .error = {}});
        teams_->checkPullRequests(team_);
        QCOMPARE(updates("pull_request_changed"), 1);
        bool woke = false;
        for (const TeamUpdateRecord& update : journal_->teamUpdates(team_, false, 300))
            woke = woke || (update.kind == "pull_request_changed" && update.actionable);
        QVERIFY(woke);
        teams_->checkPullRequests(team_);
        QCOMPARE(updates("pull_request_changed"), 1);
        QCOMPARE(get(id).state, state::inReview);
    }

    void theProbeReadsThePullRequestOfABranch() {
        QCOMPARE(team_pull_requests::parseLink("[]"), QString{});
        QCOMPARE(team_pull_requests::parseLink("nonsense"), QString{});
        const QByteArray closed =
            R"({"url":"https://h/p/1","state":"CLOSED","createdAt":"2026-01-02"})";
        const QByteArray open =
            R"({"url":"https://h/p/2","state":"OPEN","createdAt":"2026-01-01"})";
        const QByteArray merged =
            R"({"url":"https://h/p/3","state":"MERGED","createdAt":"2026-01-03"})";
        QCOMPARE(team_pull_requests::parseLink("[" + closed + "," + open + "," + merged + "]"),
                 QStringLiteral("https://h/p/2"));
        // Closed or merged ones alone link nothing.
        QCOMPARE(team_pull_requests::parseLink("[" + closed + "," + merged + "]"), QString{});
    }

    // T-3: a branch whose only pull request is closed (an earlier use of the name) links nothing.
    void aClosedPullRequestOfTheBranchIsNotLinked() {
        const QString id = task("Cart");
        bringTo(id, state::inProgress);
        host_.branchPullRequests.insert(get(id).branch, QString{});
        teams_->checkPullRequests(team_);
        QVERIFY(get(id).pullRequest.isEmpty());
        QCOMPARE(updates("pull_request_linked"), 0);
    }

    void findLinksAsksTheToolPerBranchAndSkipsWhatItCannotLink() {
        FAIFOCODE_SKIP_ON_WINDOWS("the fixture is a POSIX shell script (fake gh)");
        QTemporaryDir bin;
        const QString tool = bin.filePath("gh");
        QFile script(tool);
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write("#!/bin/sh\n"
                     "echo \"$4\" >> \"$(dirname \"$0\")/calls\"\n"
                     "case \"$4\" in\n"
                     "  feat/a) echo '[{\"url\":\"https://h/p/1\",\"state\":\"OPEN\","
                     "\"createdAt\":\"2026-01-01\"}]' ;;\n"
                     "  feat/old) echo '[{\"url\":\"https://h/p/2\",\"state\":\"CLOSED\","
                     "\"createdAt\":\"2026-01-01\"}]' ;;\n"
                     "  feat/none) echo '[]' ;;\n"
                     "  *) echo 'boom' >&2; exit 1 ;;\n"
                     "esac\n");
        script.close();
        QVERIFY(script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const auto links = team_pull_requests::findLinks({{"T-1", bin.path(), "feat/a"},
                                                          {"T-2", bin.path(), "feat/old"},
                                                          {"T-3", bin.path(), {}},
                                                          {"T-4", bin.path(), "feat/none"},
                                                          {"T-5", bin.path(), "feat/err"},
                                                          {"T-6", bin.path(), "feat/a"}},
                                                         tool);
        QCOMPARE(links.size(), 2);
        QCOMPARE(links.value("T-1"), QStringLiteral("https://h/p/1"));
        QCOMPARE(links.value("T-6"), QStringLiteral("https://h/p/1"));
        QFile calls(bin.filePath("calls"));
        QVERIFY(calls.open(QIODevice::ReadOnly));
        // The empty branch is skipped and the ones after it are still asked.
        QCOMPARE(calls.readAll().count('\n'), 5);
        QVERIFY(team_pull_requests::findLinks({{"T-1", bin.path(), "feat/a"}}, bin.filePath("none"))
                    .isEmpty());
    }

    void streamWakesPinnedPrAndReadsActionsOnReconnect() {
        FAIFOCODE_SKIP_ON_WINDOWS("The fake gh fixture uses a POSIX shell.");
        QTemporaryDir bin;
        const QString tool = bin.filePath("gh");
        QFile program(tool);
        QVERIFY(program.open(QIODevice::WriteOnly));
        program.write(
            "#!/bin/sh\n"
            "cd \"$(dirname \"$0\")\" || exit 1\n"
            "case \"$1\" in\n"
            "event)\n"
            "    printf '%s\\n' \"$4\" >> routes\n"
            "    echo 'Listening for events.' >&2\n"
            "    echo "
            "'{\"id\":\"one\",\"type\":\"com.github.pull_request.check_suite.status.changed.v1\","
            "\"data\":{\"api_url\":\"https://example.invalid/never\"}}'\n"
            "    echo "
            "'{\"id\":\"one\",\"type\":\"com.github.pull_request.check_suite.status.changed.v1\"}'"
            "\n"
            "    echo '{\"id\":\"two\",\"type\":\"com.github.pull_request.state.changed.v1\"}'\n"
            "    if test -f detached; then\n"
            "        echo 'Listening for events on a new subscription.' >&2\n"
            "        exec sleep 30\n"
            "    fi\n"
            "    touch detached\n"
            "    exit 1\n"
            "    ;;\n"
            "pr)\n"
            "    case \"$5\" in *statusCheckRollup*)\n"
            "        test ! -f checks-offline || exit 1\n"
            "        if test -f pr-new.json; then exec cat pr-new.json; fi\n"
            "    ;; esac\n"
            "    exec cat pr.json\n"
            "    ;;\n"
            "api)\n"
            "    test \"$4\" = "
            "'repos/octo/widgets/actions/"
            "runs?head_sha=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa&per_page=100' || exit 1\n"
            "    exec cat runs.json\n"
            "    ;;\n"
            "esac\n");
        program.close();
        QVERIFY(program.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const auto write = [&](const QString& name, const QByteArray& body) {
            QFile file(bin.filePath(name));
            return file.open(QIODevice::WriteOnly) && file.write(body) == body.size();
        };
        const QString url = QStringLiteral("https://github.com/octo/widgets/pull/4");
        QVERIFY(write("pr.json",
                      "{\"state\":\"CLOSED\",\"headRefName\":\"feat/"
                      "a\",\"baseRefName\":\"integration\",\"headRefOid\":"
                      "\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\",\"url\":\"https://github.com/"
                      "octo/widgets/pull/"
                      "4\",\"statusCheckRollup\":[{\"status\":\"IN_PROGRESS\"},{\"state\":"
                      "\"SUCCESS\"},{\"status\":\"COMPLETED\",\"conclusion\":\"FAILURE\"}]}"));
        QVERIFY(write("runs.json",
                      "{\"workflow_runs\":[\n            "
                      "{\"id\":111,\"run_attempt\":2,\"head_sha\":"
                      "\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\",\"status\":\"completed\","
                      "\"conclusion\":\"cancelled\",\"updated_at\":\"2026-01-01T00:00:00Z\","
                      "\"repository\":{\"full_name\":\"octo/widgets\"}},\n            "
                      "{\"id\":112,\"run_attempt\":1,\"head_sha\":"
                      "\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\",\"status\":\"queued\","
                      "\"updated_at\":\"2026-01-01T00:00:00Z\",\"repository\":{\"full_name\":"
                      "\"octo/widgets\"}},\n            "
                      "{\"id\":113,\"run_attempt\":1,\"head_sha\":"
                      "\"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\",\"status\":\"completed\","
                      "\"conclusion\":\"success\",\"updated_at\":\"2026-01-01T00:00:00Z\","
                      "\"repository\":{\"full_name\":\"octo/widgets\"}}\n        ]}"));
        QList<qint64> wakes;
        PullRequestFact result;
        TeamPullRequestStreams stream(
            [&](qint64 teamId, const QString& route) {
                QCOMPARE(route, url);
                wakes.append(teamId);
                if (teamId == 1)
                    result = team_pull_requests::ask(bin.path(), {route}, tool, {}, nullptr,
                                                     {{route, {"feat/a", "integration"}}})
                                 .value(route);
            },
            nullptr, tool);
        stream.watch(1, {url});
        stream.watch(2, {url});
        QTRY_VERIFY_WITH_TIMEOUT(wakes.count(1) >= 4, 5000); // Attach, two events, disconnect.
        QTRY_COMPARE_WITH_TIMEOUT(wakes.count(2), 6, 8000);  // Reattach and renewed subscription.
        QCOMPARE(wakes.count(1), 6);
        stream.watch(1, {});
        stream.watch(2, {});
        QFile calls(bin.filePath("routes"));
        QVERIFY(calls.open(QIODevice::ReadOnly));
        QCOMPARE(calls.readAll().count('\n'), 2); // One listener shared by the two teams.

        QCOMPARE(result.state, QStringLiteral("closed"));
        QCOMPARE(result.workflowRuns.size(), 2);
        QCOMPARE(result.workflowRuns.first().toObject().value("attempt").toInt(), 2);
        QCOMPARE(result.workflowRuns.first().toObject().value("conclusion").toString(),
                 QStringLiteral("cancelled"));
        QCOMPARE(result.checkRollup.value("pending").toInt(), 1);
        QCOMPARE(result.checkRollup.value("failed").toInt(), 1);
        const auto wrongBase = team_pull_requests::ask(bin.path(), {url}, tool, {}, nullptr,
                                                       {{url, {"feat/a", "other"}}});
        QVERIFY(wrongBase.value(url).workflowRuns.isEmpty());
        QVERIFY(wrongBase.value(url).checkRollup.isEmpty());
        QVERIFY(write("pr-new.json",
                      "{\"state\":\"OPEN\",\"headRefName\":\"feat/a\","
                      "\"baseRefName\":\"integration\",\"headRefOid\":"
                      "\"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\",\"url\":"
                      "\"https://github.com/octo/widgets/pull/4\",\"statusCheckRollup\":[]}"));
        const auto changedHead = team_pull_requests::ask(bin.path(), {url}, tool, {}, nullptr,
                                                         {{url, {"feat/a", "integration"}}})
                                     .value(url);
        QCOMPARE(changedHead.headCommit, QString(40, u'b'));
        QVERIFY(changedHead.workflowRuns.isEmpty());
        QVERIFY(write("checks-offline", {}));
        QVERIFY(write("pr.json", "{\"state\":\"MERGED\",\"headRefName\":\"feat/a\","
                                 "\"baseRefName\":\"integration\",\"headRefOid\":"
                                 "\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\",\"url\":"
                                 "\"https://github.com/octo/widgets/pull/4\",\"mergeCommit\":"
                                 "{\"oid\":\"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\"}}"));
        const auto merged = team_pull_requests::ask(bin.path(), {url}, tool, {}, nullptr,
                                                    {{url, {"feat/a", "integration"}}})
                                .value(url);
        QCOMPARE(merged.state, QStringLiteral("merged"));
        QCOMPARE(merged.mergeCommit, QString(40, u'b'));
        QVERIFY(merged.checkRollup.isEmpty());
    }

    void workflowObservationsRejectRegressionAndKeepReruns() {
        const QString id = task("Cart");
        recordPullRequest(id);
        bringTo(id, state::inProgress);
        auto& fact = host_.pullRequests[pullRequest];
        fact = {.state = "open",
                .headCommit = QString(40, u'a'),
                .headBranch = get(id).branch,
                .baseBranch = taskScope(team(), get(id)).integrationBranch,
                .url = pullRequest};
        const auto run = [](QString id, int attempt, QString status, QString conclusion,
                            QString at) {
            return QJsonObject{{"run_id", id},
                               {"attempt", attempt},
                               {"status", status},
                               {"conclusion", conclusion},
                               {"updated_at", at}};
        };
        const auto queued = run("100", 1, "queued", {}, "2026-01-01");
        const auto finished = run("100", 1, "completed", "failure", "2026-01-02");
        fact.workflowRuns = {queued, run("101", 1, "in_progress", {}, "2026-01-01")};
        teams_->checkPullRequests(team_);
        QCOMPARE(updates("workflow_run"), 2);
        fact.workflowRuns = {run("100", 1, "requested", {}, "2026-01-01"), queued};
        teams_->checkPullRequests(team_);
        QCOMPARE(updates("workflow_run"), 2);
        fact.workflowRuns = {run("100", 1, "pending", {}, "2026-01-01"), queued};
        teams_->checkPullRequests(team_);
        QCOMPARE(updates("workflow_run"), 3);
        fact.workflowRuns = {finished, queued};
        teams_->checkPullRequests(team_);
        QCOMPARE(updates("workflow_run"), 4);
        fact.workflowRuns = {run("100", 2, "queued", {}, "2026-01-03"), finished};
        teams_->checkPullRequests(team_);
        QCOMPARE(updates("workflow_run"), 5);
    }

    void theProbeRunsTheToolOncePerPullRequestAndReportsItsFailure() {
        FAIFOCODE_SKIP_ON_WINDOWS(
            "the fixture is a POSIX shell script (fake git/gh) that Windows cannot run");
        QTemporaryDir bin;
        const QString tool = bin.filePath("gh");
        QFile script(tool);
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write(
            "#!/bin/sh\n"
            "echo \"$3\" >> \"$(dirname \"$0\")/calls\"\n"
            "case \"$3\" in\n"
            "  */pull/1) echo '{\"state\":\"MERGED\",\"mergeCommit\":{\"oid\":\"abc1234\"}}' ;;\n"
            "  *) echo 'could not resolve to a PullRequest' >&2; exit 1 ;;\n"
            "esac\n");
        script.close();
        QVERIFY(script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const QString one = QStringLiteral("https://example.invalid/shop/pull/1");
        const QString two = QStringLiteral("https://example.invalid/shop/pull/2");
        const auto facts = team_pull_requests::ask(bin.path(), {one, two, one}, tool);
        QCOMPARE(facts.value(one).state, QStringLiteral("merged"));
        QCOMPARE(facts.value(one).mergeCommit, QStringLiteral("abc1234"));
        QVERIFY(facts.value(two).state.isEmpty());
        QCOMPARE(facts.value(two).error, QStringLiteral("gh could not read the pull request."));
        QFile calls(bin.filePath("calls"));
        QVERIFY(calls.open(QIODevice::ReadOnly));
        QCOMPARE(calls.readAll().count('\n'), 2);
        const auto missing = team_pull_requests::ask(bin.path(), {one}, bin.filePath("none"));
        QVERIFY(missing.value(one).state.isEmpty());
        QVERIFY(!missing.value(one).error.isEmpty());
    }

    // A request that does not answer ends the batch: the rest waits for the next check, and
    // a daemon that stops asks nothing more.
    void aSilentRemoteEndsTheBatchAndAStopAsksNothing() {
        FAIFOCODE_SKIP_ON_WINDOWS(
            "the fixture is a POSIX shell script (fake git/gh) that Windows cannot run");
        QTemporaryDir bin;
        const QString tool = bin.filePath("gh");
        QFile script(tool);
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write("#!/bin/sh\n"
                     "echo \"$3\" >> \"$(dirname \"$0\")/calls\"\n"
                     "case \"$3\" in\n"
                     "  */pull/2) exec sleep 30 ;;\n"
                     "  *) echo '{\"state\":\"OPEN\"}' ;;\n"
                     "esac\n");
        script.close();
        QVERIFY(script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const QStringList urls{QStringLiteral("https://example.invalid/shop/pull/1"),
                               QStringLiteral("https://example.invalid/shop/pull/2"),
                               QStringLiteral("https://example.invalid/shop/pull/3")};
        QElapsedTimer clock;
        clock.start();
        const auto facts =
            team_pull_requests::ask(bin.path(), urls, tool, {.requestMs = 3000, .batchMs = 20000});
        QVERIFY2(clock.elapsed() < 15000, "the silent request was not cut short");
        QCOMPARE(facts.value(urls[0]).state, QStringLiteral("open"));
        QVERIFY(facts.value(urls[1]).state.isEmpty());
        QVERIFY(facts.value(urls[1]).error.contains("in time"));
        // Not asked, so not an error to show: asked again by the next check.
        QVERIFY(!facts.contains(urls[2]));

        std::atomic_bool stopping{true};
        const auto none = team_pull_requests::ask(bin.path(), urls, tool, {}, &stopping);
        QVERIFY(none.isEmpty());
        QFile calls(bin.filePath("calls"));
        QVERIFY(calls.open(QIODevice::ReadOnly));
        QCOMPARE(calls.readAll().count('\n'), 2);
    }

    // Criterion 4: merged on the remote, with the local integration branch and the checkout
    // left as they are.
    void gitAcceptsTheRemoteIntegrationBranchAfterAFetch() {
        QTemporaryDir root;
        const QString remote = root.filePath("remote.git");
        const QString seed = root.filePath("seed");
        const QString repository = root.filePath("shop");
        QVERIFY(QDir().mkpath(seed));
        QCOMPARE(git(root.path(), {"init", "-q", "--bare", "-b", "integration", remote}),
                 QString{});
        QCOMPARE(git(seed, {"init", "-q", "-b", "integration"}), QString{});
        QCOMPARE(git(seed, {"commit", "-q", "--allow-empty", "-m", "start"}), QString{});
        QCOMPARE(git(seed, {"push", "-q", remote, "integration"}), QString{});
        QCOMPARE(git(root.path(), {"clone", "-q", remote, repository}), QString{});
        QCOMPARE(git(repository, {"checkout", "-q", "-b", "elsewhere"}), QString{});
        QCOMPARE(git(repository, {"branch", "-q", "team/1/t-1", "origin/integration"}), QString{});
        QCOMPARE(git(repository, {"worktree", "add", "-q", root.filePath("t-1"), "team/1/t-1"}),
                 QString{});
        QCOMPARE(git(root.filePath("t-1"), {"commit", "-q", "--allow-empty", "-m", "Cart"}),
                 QString{});
        const QString head = git(root.filePath("t-1"), {"rev-parse", "HEAD"});
        // The pull request is merged on the remote: the task's commit is in its integration.
        QCOMPARE(git(seed, {"fetch", "-q", repository, "team/1/t-1"}), QString{});
        QCOMPARE(git(seed, {"merge", "-q", "--no-ff", "-m", "Merge", "FETCH_HEAD"}), QString{});
        QCOMPARE(git(seed, {"push", "-q", remote, "integration"}), QString{});
        const QString localBefore = git(repository, {"rev-parse", "integration"});

        Team team;
        team.repository = repository;
        team.integrationBranch = QStringLiteral("integration");
        Task task;
        task.id = QStringLiteral("T-1");
        task.branch = QStringLiteral("team/1/t-1");
        const auto facts = team_git::facts(team, {task}, TaskQuestion::Merge);
        QCOMPARE(facts.value("T-1").head, head);
        QVERIFY(facts.value("T-1").merged.has_value());
        QVERIFY(*facts.value("T-1").merged);
        QCOMPARE(git(repository, {"rev-parse", "integration"}), localBefore);
        QCOMPARE(git(repository, {"branch", "--show-current"}), QStringLiteral("elsewhere"));
        QCOMPARE(git(repository, {"status", "--porcelain"}), QString{});
    }
};

QTEST_GUILESS_MAIN(TeamDoneTest)
#include "TeamDoneTest.moc"
