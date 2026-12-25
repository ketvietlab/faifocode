// SPDX-License-Identifier: MPL-2.0
// ADR 0118: a task gets the pull request of its own branch and no other, and its merge is offered
// only while that pull request is at the accepted commit.
#include "TeamFakeHost.h"
#include "TestPaths.h"
#include "runtime/TeamPlanningPullRequest.h"
#include "runtime/TeamPullRequests.h"
#include "storage/LocalJournal.h"
#include "teams/TeamCompletionPolicy.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <memory>
#include <optional>

using namespace faifocode::daemon;
using namespace team_test;
using team_pull_requests::HeadPlace;

namespace {

const QString origin = QStringLiteral("https://github.com/shop/web");
const QString pullRequest = origin + QStringLiteral("/pull/7");
const QString otherCommit = QStringLiteral("0123456789abcdef0123456789abcdef01234567");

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

planning::PullRequest found(const int number, const QString& head = otherCommit,
                            const QString& base = QStringLiteral("integration"),
                            const QString& source = origin) {
    return {.url = QStringLiteral("%1/pull/%2").arg(origin).arg(number),
            .repositoryId = completion::repositoryId(origin),
            .headRepositoryId = completion::repositoryId(source),
            .baseBranch = base,
            .headBranch = QStringLiteral("feat/cart"),
            .head = head,
            .state = QStringLiteral("open")};
}

PullRequestLink pick(const QList<planning::PullRequest>& entries,
                     const HeadPlace place = HeadPlace::OnBranch) {
    return team_pull_requests::pickLink({.taskId = QStringLiteral("T-1"),
                                         .branch = QStringLiteral("feat/cart"),
                                         .integration = QStringLiteral("integration")},
                                        completion::repositoryId(origin), entries,
                                        [place](const QString&) { return place; });
}

// One entry of GitHub's REST answer.
QByteArray apiEntry(const int number, const QString& head, const QString& source = "shop/web",
                    const QString& base = "integration", const QString& branch = "feat/cart") {
    const auto side = [](const QString& repository, const QString& ref, const QString& sha) {
        return QJsonObject{
            {"repo", QJsonObject{{"full_name", repository}}}, {"ref", ref}, {"sha", sha}};
    };
    return QJsonDocument(
               QJsonObject{{"html_url", QStringLiteral("%1/pull/%2").arg(origin).arg(number)},
                           {"state", "open"},
                           {"head", side(source, branch, head)},
                           {"base", side("shop/web", base, otherCommit)}})
        .toJson(QJsonDocument::Compact);
}

} // namespace

class TeamPullRequestMatchTest final : public QObject {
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
    // The merge decision that waits for the user.
    QString openMerge() {
        for (const Decision& decision : team().decisions)
            if (decision.kind == "merge" && decision.state == "open")
                return decision.id;
        return {};
    }
    const Task& get(const QString& id) { return *team().task(id); }
    QString started() {
        QString id;
        (void)teams_->createTask(team_, {.title = "Cart", .lane = "Web"}, "lead", &id);
        (void)teams_->assignTask(team_, id, "dev1", "lead");
        (void)teams_->moveTask(team_, id, state::inProgress, "dev1");
        return id;
    }
    void record(const QString& id) {
        QVERIFY(teams_->updateTask(team_, id, {{"pull_request", pullRequest}}, "lead").ok());
    }
    void accept(const QString& id) {
        QVERIFY(teams_->moveTask(team_, id, state::inReview, "dev1").ok());
        finishReview(*teams_, "rev", "Verdict: no findings", true);
        QCOMPARE(get(id).state, state::ready);
    }
    QList<TeamUpdateRecord> updates(const QString& kind) {
        QList<TeamUpdateRecord> found;
        for (const TeamUpdateRecord& update : journal_->teamUpdates(team_, false, 300))
            if (update.kind == kind)
                found.append(update);
        return found;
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

    // The branch's own pull request, whatever forks or other base branches have beside it.
    void onlyTheBranchsOwnPullRequestIsPicked() {
        const QString fork = QStringLiteral("https://github.com/someone/web");
        const auto forked = [&fork](const int number) {
            return found(number, otherCommit, "integration", fork);
        };
        QCOMPARE(pick({found(7)}).url, pullRequest);
        QCOMPARE(pick({forked(9), found(7), forked(3)}).url, pullRequest);
        QCOMPARE(pick({found(8, otherCommit, "develop"), found(7)}).url, pullRequest);
        // A fork's alone is nobody's business: nothing is linked and nobody is told.
        QCOMPARE(pick({forked(9)}).url, QString{});
        QCOMPARE(pick({forked(9)}).problem, QString{});
        QCOMPARE(pick({}).problem, QString{});
        auto closed = found(7);
        closed.state = QStringLiteral("closed");
        QCOMPARE(pick({closed}).url, QString{});
        QCOMPARE(pick({closed}).problem, QString{});
        // Closed, and a new one opened from the same branch.
        QCOMPARE(pick({closed, found(12)}).url, origin + "/pull/12");
    }

    // One that may be the branch's too, because GitHub left something out, leaves none to take.
    void anIncompleteOneBesideTheRightOneLinksNothing_data() {
        QTest::addColumn<QString>("missing");
        for (const char* field :
             {"url", "repository", "source", "base", "branch", "state", "head", "answer"})
            QTest::newRow(field) << QString::fromLatin1(field);
    }
    void anIncompleteOneBesideTheRightOneLinksNothing() {
        QFETCH(QString, missing);
        auto other = found(9, QString(40, u'9'));
        if (missing == "url")
            other.url.clear();
        else if (missing == "repository")
            other.repositoryId.clear();
        else if (missing == "source")
            other.headRepositoryId.clear();
        else if (missing == "base")
            other.baseBranch.clear();
        else if (missing == "branch")
            other.headBranch.clear();
        else if (missing == "state")
            other.state.clear();
        else if (missing == "answer")
            other.error = QStringLiteral("unreadable");
        const auto link = team_pull_requests::pickLink(
            {.taskId = "T-1", .branch = "feat/cart", .integration = "integration"},
            completion::repositoryId(origin), {found(7), other}, [&](const QString& commit) {
                return missing == "head" && commit == other.head ? HeadPlace::Unknown
                                                                 : HeadPlace::OnBranch;
            });
        QCOMPARE(link.url, QString{});
        QVERIFY2(link.problem.contains(pullRequest), qPrintable(link.problem));
    }

    // One that is known to be from other work does not stand in the way.
    void oneOfOtherWorkBesideTheRightOneIsPassedOver() {
        const auto other = found(9, QString(40, u'9'));
        const auto link = team_pull_requests::pickLink(
            {.taskId = "T-1", .branch = "feat/cart", .integration = "integration"},
            completion::repositoryId(origin), {found(7), other}, [&](const QString& commit) {
                return commit == other.head ? HeadPlace::Elsewhere : HeadPlace::OnBranch;
            });
        QCOMPARE(link.url, pullRequest);
        QCOMPARE(link.repositoryId, completion::repositoryId(origin));
    }

    void whatCannotBeLinkedIsAProblemInWords_data() {
        QTest::addColumn<QList<planning::PullRequest>>("entries");
        QTest::addColumn<int>("place");
        QTest::addColumn<QString>("said");
        const int here = int(HeadPlace::OnBranch);
        auto unsourced = found(7);
        unsourced.headRepositoryId.clear();
        auto renamed = found(7);
        renamed.repositoryId = renamed.headRepositoryId = QStringLiteral("another");
        QTest::newRow("two match")
            << QList{found(8), found(7)} << here << "/pull/7, https://github.com/shop/web/pull/8";
        QTest::newRow("another base") << QList{found(7, otherCommit, "main")} << here
                                      << "goes into main, not into integration";
        QTest::newRow("no source repository")
            << QList{unsourced} << here << "without its repository";
        QTest::newRow("another repository") << QList{renamed} << here << "update the origin URL";
        QTest::newRow("commits of other work")
            << QList{found(7)} << int(HeadPlace::Elsewhere) << "Push the branch";
        QTest::newRow("a commit that is not here")
            << QList{found(7)} << int(HeadPlace::Unknown) << "git fetch";
    }
    void whatCannotBeLinkedIsAProblemInWords() {
        QFETCH(QList<planning::PullRequest>, entries);
        QFETCH(int, place);
        QFETCH(QString, said);
        const auto link = pick(entries, HeadPlace(place));
        QCOMPARE(link.url, QString{});
        QVERIFY2(link.problem.contains(said), qPrintable(link.problem));
    }

    // The whole lookup against a real repository and a stand-in for gh.
    void theLookupComparesGitHubWithTheBranchHere() {
        FAIFOCODE_SKIP_ON_WINDOWS("the fixture is a POSIX shell script (fake gh)");
        QTemporaryDir root;
        const QString repository = root.filePath("web");
        QVERIFY(QDir().mkpath(repository));
        git(repository, {"init", "-q", "-b", "integration"});
        git(repository, {"remote", "add", "origin", "git@github.com:Shop/Web.git"});
        git(repository, {"commit", "-q", "--allow-empty", "-m", "base"});
        git(repository, {"checkout", "-q", "-b", "other"});
        git(repository, {"commit", "-q", "--allow-empty", "-m", "other work"});
        const QString elsewhere = git(repository, {"rev-parse", "HEAD"});
        git(repository, {"checkout", "-q", "-b", "feat/cart", "integration"});
        git(repository, {"commit", "-q", "--allow-empty", "-m", "pushed"});
        const QString pushed = git(repository, {"rev-parse", "HEAD"});
        git(repository, {"commit", "-q", "--allow-empty", "-m", "not pushed yet"});
        const QString tip = git(repository, {"rev-parse", "HEAD"});
        git(repository, {"checkout", "-q", "-b", "ahead"});
        git(repository, {"commit", "-q", "--allow-empty", "-m", "brought up to date"});
        const QString ahead = git(repository, {"rev-parse", "HEAD"});
        QCOMPARE(ahead.size(), 40);

        const QString tool = root.filePath("gh");
        QFile script(tool);
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write("#!/bin/sh\n"
                     "cd \"$(dirname \"$0\")\" || exit 1\n"
                     "echo \"$*\" >> calls\n"
                     "test -f answer || exit 1\n"
                     "cat answer\n");
        script.close();
        QVERIFY(script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const team_pull_requests::Lookup lookup{.taskId = "T-1",
                                                .directory = repository,
                                                .branch = "feat/cart",
                                                .integration = "integration"};
        const auto ask = [&](const QList<QByteArray>& entries) {
            QFile answer(root.filePath("answer"));
            if (!answer.open(QIODevice::WriteOnly))
                return PullRequestLink{};
            answer.write("[" + entries.join(',') + "]");
            answer.close();
            return team_pull_requests::findLinks({lookup}, tool).value("T-1");
        };
        // The branch is pushed and has no pull request yet.
        QVERIFY(ask({}).url.isEmpty() && ask({}).problem.isEmpty() && !ask({}).unanswered);
        for (const QString& head : {tip, pushed, ahead})
            QCOMPARE(ask({apiEntry(7, head)}).url, pullRequest);
        QCOMPARE(ask({apiEntry(9, tip, "someone/web"), apiEntry(7, tip)}).url, pullRequest);
        QVERIFY(ask({apiEntry(9, tip, "someone/web")}).url.isEmpty());
        QVERIFY(ask({apiEntry(7, elsewhere)}).problem.contains("Push the branch"));
        QVERIFY(ask({apiEntry(7, otherCommit)}).problem.contains("git fetch"));
        QVERIFY(ask({apiEntry(7, {})}).problem.contains("git fetch"));
        QCOMPARE(ask({apiEntry(7, tip)}).branch, QStringLiteral("feat/cart"));
        QCOMPARE(ask({apiEntry(7, tip)}).integration, QStringLiteral("integration"));

        // GitHub is asked for the origin's repository and the branch of its owner.
        QFile calls(root.filePath("calls"));
        QVERIFY(calls.open(QIODevice::ReadOnly));
        QCOMPARE(calls.readLine().trimmed(),
                 QByteArray("api --hostname github.com repos/shop/web/pulls?state=open"
                            "&per_page=100&head=shop%3Afeat%2Fcart"));
        // A failure is not "there is none"; the tasks after it are still asked.
        QVERIFY(QFile::remove(root.filePath("answer")));
        auto second = lookup;
        second.taskId = QStringLiteral("T-2");
        const auto failed = team_pull_requests::findLinks({lookup, second}, tool);
        QVERIFY(failed.value("T-1").unanswered && failed.value("T-2").unanswered);
        QCOMPARE(failed.value("T-1").repository, repository);
        auto branchless = lookup;
        branchless.branch.clear();
        QVERIFY(team_pull_requests::findLinks({branchless}, tool).isEmpty());
        // Without the tool, or an origin on a host, the reason is told.
        const auto only = [&](const QString& program) {
            return team_pull_requests::findLinks({lookup}, program).value("T-1");
        };
        const auto noTool = only(root.filePath("no-gh"));
        QVERIFY2(noTool.problem.contains("Install it") && !noTool.quiet,
                 qPrintable(noTool.problem));
        for (const QString& address :
             {root.filePath("bare.git"), QStringLiteral("work-alias:shop/web.git")}) {
            git(repository, {"remote", "set-url", "origin", address});
            const auto unusable = only(tool);
            QVERIFY2(unusable.problem.contains("SSH alias") && !unusable.quiet,
                     qPrintable(unusable.problem));
        }
        // A repository without an origin is meant to be so.
        git(repository, {"remote", "remove", "origin"});
        const auto local = only(tool);
        QVERIFY(local.quiet && local.problem.contains("no remote called origin"));
        // Git that cannot read the repository says nothing about its origin.
        QVERIFY(QDir(repository).rename(".git", "moved"));
        QVERIFY(only(tool).unanswered);
    }

    void theProbeTellsAForkApart() {
        const QByteArray body = R"({"state":"OPEN","headRefOid":"%1","isCrossRepository":%2})";
        const auto fork = [&body](const QByteArray& value) {
            return team_pull_requests::parse(QByteArray(body).replace("%2", value)).fromFork;
        };
        QCOMPARE(fork("true"), std::optional(true));
        QCOMPARE(fork("false"), std::optional(false));
        QCOMPARE(team_pull_requests::parse(R"({"state":"OPEN"})").fromFork, std::nullopt);
    }

    // The leader hears once what is wrong; the right pull request is linked when it is there.
    void aProblemWakesTheLeaderOnceAndTheTaskIsLinkedLater() {
        const QString id = started();
        const QString branch = get(id).branch;
        host_.linkProblems.insert(branch, "unanswered");
        teams_->checkPullRequests(team_);
        QCOMPARE(updates("pull_request_unchecked").size(), 1);
        QVERIFY(!updates("pull_request_unchecked").first().actionable);
        host_.linkProblems.insert(branch, "Two are open.");
        teams_->checkPullRequests(team_);
        teams_->checkPullRequests(team_);
        host_.linkProblems.insert(branch, "unanswered");
        teams_->checkPullRequests(team_);
        host_.linkProblems.insert(branch, "Two are open.");
        teams_->checkPullRequests(team_);
        const auto told = updates("pull_request_unchecked");
        QCOMPARE(told.size(), 2);
        QCOMPARE(std::count_if(told.cbegin(), told.cend(),
                               [](const auto& update) {
                                   return update.actionable &&
                                          update.text.contains("Two are open.") &&
                                          update.text.contains("team_task_update");
                               }),
                 1);
        QVERIFY(get(id).pullRequest.isEmpty());
        host_.linkProblems.clear();
        host_.branchPullRequests.insert(branch, pullRequest);
        teams_->checkPullRequests(team_);
        QCOMPARE(get(id).pullRequest, pullRequest);
    }

    // A reason that is the same for every task wakes the leader once; one that is how the
    // repository is meant to be wakes nobody.
    void aReasonOfTheRepositoryIsToldOnce() {
        const QString first = started();
        QString second;
        (void)teams_->createTask(team_, {.title = "List", .lane = "Api"}, "lead", &second);
        (void)teams_->assignTask(team_, second, "dev2", "lead");
        (void)teams_->moveTask(team_, second, state::inProgress, "dev2");
        const auto say = [&](const QString& problem) {
            for (const QString& id : {first, second})
                host_.linkProblems.insert(get(id).branch, problem);
            teams_->checkPullRequests(team_);
            teams_->checkPullRequests(team_);
            const auto told = updates("pull_request_unchecked");
            return std::pair(told.size(), std::count_if(told.cbegin(), told.cend(),
                                                        [](auto& one) { return one.actionable; }));
        };
        QCOMPARE(say("quiet: no origin."), std::pair(qsizetype(2), qsizetype(0)));
        QCOMPARE(say("gh is not installed."), std::pair(qsizetype(4), qsizetype(1)));
    }

    // An answer for another repository, origin or integration branch than now links nothing.
    void anAnswerForWhatWasBeforeIsDropped_data() {
        QTest::addColumn<QString>("changed");
        QTest::newRow("integration branch") << "branch";
        QTest::newRow("origin") << "origin";
        QTest::newRow("origin that git does not tell") << "unanswered";
        QTest::newRow("nothing") << "";
    }
    void anAnswerForWhatWasBeforeIsDropped() {
        QFETCH(QString, changed);
        const QString id = started();
        host_.branchPullRequests.insert(get(id).branch, pullRequest);
        host_.holdLinks = true;
        teams_->checkPullRequests(team_);
        if (changed == "branch")
            QVERIFY(teams_->update(team_, {{"integration_branch", "next"}}, "user").ok());
        else if (changed == "origin")
            host_.movedOrigin = QStringLiteral("another");
        else if (changed == "unanswered")
            host_.unansweredOrigin = true;
        host_.holdLinks = false;
        host_.answer();
        QCOMPARE(get(id).pullRequest, changed.isEmpty() ? pullRequest : QString{});
        // The next check asks again, for what there is now.
        host_.unansweredOrigin = false;
        teams_->checkPullRequests(team_);
        QCOMPARE(get(id).pullRequest, pullRequest);
    }

    // The merge is offered from an answer read after the acceptance, with the commit pinned.
    void theMergeIsOfferedOnceThePullRequestWasRead() {
        const QString id = started();
        record(id);
        host_.pullRequestAsks.clear();
        accept(id);
        QVERIFY(updates("merge_ready").isEmpty());
        QTRY_COMPARE(updates("merge_ready").size(), 1);
        QVERIFY(!host_.pullRequestAsks.isEmpty());
        QVERIFY(get(id).mergeOffered);
        const QString text = updates("merge_ready").first().text;
        QVERIFY2(text.contains(QStringLiteral("gh pr merge %1 --match-head-commit %2")
                                   .arg(pullRequest, get(id).headCommit)),
                 qPrintable(text));
        teams_->checkPullRequests(team_);
        QCOMPARE(updates("merge_ready").size(), 1);
    }

    void aPullRequestWithoutTheAcceptedWorkIsNotOffered_data() {
        QTest::addColumn<QString>("what");
        QTest::addColumn<QString>("said");
        QTest::newRow("another commit") << "head" << "was accepted at";
        QTest::newRow("a fork") << "fork" << "comes from a fork";
        QTest::newRow("another base") << "base" << "goes into main";
        QTest::newRow("another branch") << "branch" << "is not from branch";
        QTest::newRow("another repository") << "repository" << "is not from branch";
        QTest::newRow("no repository") << "no repository" << "could not be read";
        QTest::newRow("no branch") << "no branch" << "could not be read";
        QTest::newRow("an error") << "error" << "could not be read";
        QTest::newRow("no commit") << "no head" << "could not be read";
        QTest::newRow("no source") << "no source" << "could not be read";
    }
    void aPullRequestWithoutTheAcceptedWorkIsNotOffered() {
        QFETCH(QString, what);
        QFETCH(QString, said);
        const QString id = started();
        record(id);
        PullRequestFact fact = host_.openPullRequest(team(), get(id));
        if (what == "head")
            fact.headCommit = otherCommit;
        else if (what == "fork")
            fact.fromFork = true;
        else if (what == "base")
            fact.baseBranch = QStringLiteral("main");
        else if (what == "branch")
            fact.headBranch = QStringLiteral("feat/other");
        else if (what == "repository")
            fact.repositoryId = QStringLiteral("another");
        else if (what == "no repository")
            fact.repositoryId.clear();
        else if (what == "no branch")
            fact.headBranch.clear();
        else if (what == "error")
            fact = {.error = QStringLiteral("gh did not answer in time.")};
        else if (what == "no head")
            fact.headCommit.clear();
        else
            fact.fromFork.reset();
        host_.pullRequests.insert(pullRequest, fact);
        accept(id);
        const auto told = [&] {
            QStringList texts;
            for (const auto& update : updates("pull_request_unchecked"))
                if (update.actionable)
                    texts.append(update.text);
            return texts;
        };
        QTRY_COMPARE(told().size(), 1);
        QVERIFY2(told().first().contains(said), qPrintable(told().first()));
        teams_->checkPullRequests(team_);
        teams_->checkPullRequests(team_);
        QCOMPARE(told().size(), 1);
        QVERIFY(updates("merge_ready").isEmpty());
        QVERIFY(!get(id).mergeOffered);
        QCOMPARE(get(id).state, state::ready);
        // Once it is right, the next check offers it.
        host_.pullRequests.remove(pullRequest);
        teams_->checkPullRequests(team_);
        QCOMPARE(updates("merge_ready").size(), 1);
    }

    // More commits after the pull request was linked: the offer follows the reviewed ones.
    void commitsAddedAfterTheLinkAreOfferedOnceThePullRequestHasThem() {
        const QString id = started();
        host_.branchPullRequests.insert(get(id).branch, pullRequest);
        teams_->checkPullRequests(team_);
        QCOMPARE(get(id).pullRequest, pullRequest);
        PullRequestFact before = host_.openPullRequest(team(), get(id));
        host_.pullRequests.insert(pullRequest, before);
        host_.heads.insert(get(id).branch, otherCommit);
        accept(id);
        QCOMPARE(get(id).headCommit, otherCommit);
        QTRY_COMPARE(updates("pull_request_unchecked").size(), 1);
        QVERIFY(updates("merge_ready").isEmpty());
        before.headCommit = otherCommit;
        host_.pullRequests.insert(pullRequest, before);
        teams_->checkPullRequests(team_);
        QCOMPARE(updates("merge_ready").size(), 1);
    }

    // Closed without merging: open again it is offered, and so is a new one that was recorded.
    void aReopenedOrReplacedPullRequestIsOffered_data() {
        QTest::addColumn<bool>("replaced");
        QTest::newRow("reopened") << false;
        QTest::newRow("a new one from the same branch") << true;
    }
    void aReopenedOrReplacedPullRequestIsOffered() {
        QFETCH(bool, replaced);
        const QString id = started();
        record(id);
        PullRequestFact closed = host_.openPullRequest(team(), get(id));
        closed.state = QStringLiteral("closed");
        host_.pullRequests.insert(pullRequest, closed);
        teams_->checkPullRequests(team_);
        accept(id);
        teams_->checkPullRequests(team_);
        QVERIFY(updates("merge_ready").isEmpty());
        if (replaced) {
            const QString next = origin + QStringLiteral("/pull/12");
            QVERIFY(teams_->updateTask(team_, id, {{"pull_request", next}}, "lead").ok());
        } else {
            host_.pullRequests.remove(pullRequest);
        }
        teams_->checkPullRequests(team_);
        QTRY_COMPARE(updates("merge_ready").size(), 1);
        QVERIFY(updates("merge_ready").first().text.contains(get(id).pullRequest));
    }

    // A push after the offer takes it back, and an answer that failed does not.
    void anOfferIsWithdrawnWhenThePullRequestMoves() {
        const QString id = started();
        record(id);
        accept(id);
        QTRY_VERIFY(get(id).mergeOffered);
        host_.pullRequests.insert(pullRequest, {.error = QStringLiteral("offline")});
        teams_->checkPullRequests(team_);
        QVERIFY(get(id).mergeOffered);
        host_.pullRequests.remove(pullRequest);
        PullRequestFact moved = host_.openPullRequest(team(), get(id));
        moved.headCommit = otherCommit;
        host_.pullRequests.insert(pullRequest, moved);
        teams_->checkPullRequests(team_);
        QVERIFY(!get(id).mergeOffered);
        const auto told = updates("pull_request_unchecked");
        QVERIFY(std::any_of(told.cbegin(), told.cend(), [](const auto& update) {
            return update.actionable && update.text.contains("was accepted at");
        }));
    }

    // An offered pull request that is closed takes its offer along, whoever merges.
    void aClosedPullRequestTakesItsOfferAlong_data() {
        QTest::addColumn<QString>("policy");
        QTest::addColumn<bool>("replaced");
        for (const char* policy : {"leader", "user"}) {
            QTest::addRow("%s, reopened", policy) << QString(policy) << false;
            QTest::addRow("%s, a new one", policy) << QString(policy) << true;
        }
    }
    void aClosedPullRequestTakesItsOfferAlong() {
        QFETCH(QString, policy);
        QFETCH(bool, replaced);
        QVERIFY(teams_->update(team_, {{"merge_policy", policy}}, "user").ok());
        const QString id = started();
        record(id);
        accept(id);
        QTRY_VERIFY(get(id).mergeOffered);
        if (policy == "user") {
            QVERIFY(teams_->answerDecision(team_, openMerge(), leaderMergesChoice, "user").ok());
            QTRY_VERIFY(get(id).leaderMayMerge);
        }
        const auto offers = updates("merge_ready").size();
        PullRequestFact closed = host_.openPullRequest(team(), get(id));
        closed.state = QStringLiteral("closed");
        host_.pullRequests.insert(pullRequest, closed);
        teams_->checkPullRequests(team_);
        QVERIFY(!get(id).mergeOffered && !get(id).leaderMayMerge);
        QCOMPARE(get(id).state, state::ready);
        const QString next = origin + QStringLiteral("/pull/12");
        if (replaced)
            QVERIFY(teams_->updateTask(team_, id, {{"pull_request", next}}, "lead").ok());
        else
            host_.pullRequests.remove(pullRequest);
        teams_->checkPullRequests(team_);
        QTRY_VERIFY(get(id).mergeOffered);
        QVERIFY(!get(id).leaderMayMerge);
        if (policy == "user") {
            QVERIFY(!openMerge().isEmpty());
        } else {
            QCOMPARE(updates("merge_ready").size(), offers + 1);
            QVERIFY(updates("merge_ready").constLast().text.contains(get(id).pullRequest) ||
                    updates("merge_ready").constFirst().text.contains(get(id).pullRequest));
        }
    }

    // Another pull request recorded over an offered one is read before it is offered.
    void anotherPullRequestRecordedAfterTheOfferIsReadFirst() {
        const QString id = started();
        record(id);
        accept(id);
        QTRY_VERIFY(get(id).mergeOffered);
        const QString next = origin + QStringLiteral("/pull/12");
        PullRequestFact other = host_.openPullRequest(team(), get(id));
        other.url = next;
        other.headBranch = QStringLiteral("feat/other");
        host_.pullRequests.insert(next, other);
        QVERIFY(teams_->updateTask(team_, id, {{"pull_request", next}}, "dev1").ok());
        QVERIFY(!get(id).mergeOffered);
        QTRY_COMPARE(updates("pull_request_unchecked").size(), 1);
        QVERIFY(!get(id).mergeOffered);
        QCOMPARE(updates("merge_ready").size(), 1);
    }

    // The user's permission takes effect, with the command, only when the pull request read
    // after their answer has the accepted work.
    void theUsersMergeDecisionIsCheckedToo_data() {
        QTest::addColumn<QString>("found");
        for (const char* found : {"right", "moved", "closed", "unreadable"})
            QTest::newRow(found) << QString::fromLatin1(found);
    }
    void theUsersMergeDecisionIsCheckedToo() {
        QFETCH(QString, found);
        QVERIFY(teams_->update(team_, {{"merge_policy", "user"}}, "user").ok());
        const QString id = started();
        record(id);
        accept(id);
        QVERIFY(openMerge().isEmpty());
        QTRY_VERIFY(!openMerge().isEmpty());
        const QString question = openMerge();
        const QString choice = team().decision(question)->choices.at(1);
        PullRequestFact fact = host_.openPullRequest(team(), get(id));
        if (found == "moved")
            fact.headCommit = otherCommit;
        else if (found == "closed")
            fact.state = QStringLiteral("closed");
        else if (found == "unreadable")
            fact = {.error = QStringLiteral("offline")};
        host_.pullRequests.insert(pullRequest, fact);
        host_.messages.clear();
        host_.pullRequestAsks.clear();
        QVERIFY(teams_->answerDecision(team_, question, choice, "user").ok());
        // The answer alone gives neither the permission nor the command.
        QVERIFY(!get(id).leaderMayMerge);
        QCOMPARE(host_.of("decision").size(), 1);
        const QString body = host_.of("decision").first().body;
        QVERIFY2(body.contains("Do not merge") && !body.contains("--match-head-commit") &&
                     !body.contains("can go on"),
                 qPrintable(body));
        QTRY_VERIFY(!host_.pullRequestAsks.isEmpty());
        const QString command = QStringLiteral("--match-head-commit ") + get(id).headCommit;
        if (found == "right") {
            QTRY_VERIFY(get(id).leaderMayMerge);
        } else {
            QTRY_VERIFY(!host_.pullRequestAsks.isEmpty());
            QVERIFY(!get(id).leaderMayMerge);
            QVERIFY(updates("merge_ready").isEmpty());
        }
        if (found == "unreadable") {
            // It waits, also over a restart, and is said once.
            QVERIFY(get(id).mergeOffered);
            teams_->checkPullRequests(team_);
            const auto told = updates("pull_request_unchecked");
            QCOMPARE(told.size(), 1);
            QVERIFY2(told.first().actionable && !told.first().text.contains("merge it only"),
                     qPrintable(told.first().text));
            open();
            QVERIFY(!get(id).leaderMayMerge);
            host_.pullRequests.remove(pullRequest);
            teams_->checkPullRequests(team_);
            QVERIFY(get(id).leaderMayMerge);
        }
        if (found == "right" || found == "unreadable") {
            QCOMPARE(updates("merge_ready").size(), 1);
            QVERIFY(updates("merge_ready").first().actionable);
            QVERIFY(updates("merge_ready").first().text.contains(command));
            teams_->checkPullRequests(team_);
            QCOMPARE(updates("merge_ready").size(), 1);
            QCOMPARE(openMerge(), QString{});
            return;
        }
        // The old answer is for the old offer: once it is right again, the user is asked again.
        QVERIFY(!get(id).mergeOffered);
        host_.pullRequests.remove(pullRequest);
        teams_->checkPullRequests(team_);
        QVERIFY(!openMerge().isEmpty() && openMerge() != question);
        QVERIFY(!get(id).leaderMayMerge);
    }

    // The pull request opened after the user let the leader merge a task that had none.
    void aPermissionWaitsForThePullRequestFoundLater() {
        QVERIFY(teams_->update(team_, {{"merge_policy", "user"}}, "user").ok());
        const QString id = started();
        accept(id);
        QVERIFY(teams_->answerDecision(team_, openMerge(), leaderMergesChoice, "user").ok());
        QVERIFY(get(id).leaderMayMerge);
        host_.branchPullRequests.insert(get(id).branch, pullRequest);
        host_.holdAnswers = true;
        teams_->checkPullRequests(team_);
        QCOMPARE(get(id).pullRequest, pullRequest);
        QVERIFY(!get(id).leaderMayMerge);
        host_.holdAnswers = false;
        host_.answer();
        QTRY_VERIFY(get(id).leaderMayMerge);
        QCOMPARE(openMerge(), QString{});
    }
};

QTEST_GUILESS_MAIN(TeamPullRequestMatchTest)
#include "TeamPullRequestMatchTest.moc"
