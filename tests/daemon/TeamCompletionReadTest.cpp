// ADR 0134: a git that does not answer is not a git that answers something else. A Ready task
// whose origin, head or checkout cannot be read stays Ready, is not finished and is asked about
// again; only an answer that differs withdraws its acceptance. Fake runtime, and real git for the
// origin itself. No provider quota.
#include "TeamFakeHost.h"
#include "runtime/TeamGit.h"
#include "storage/LocalJournal.h"
#include "teams/TeamCompletionPolicy.h"

#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace faifocode::daemon;
using namespace team_test;

namespace {
const QString pullRequest = QStringLiteral("https://github.com/example/shop/pull/7");

QString git(const QString& directory, const QStringList& arguments) {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start("git",
                  QStringList{"-c", "user.email=t@example.com", "-c", "user.name=T"} + arguments);
    if (!process.waitForFinished(15000) || process.exitCode() != 0)
        return QStringLiteral("<failed>");
    return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
}

// The fake runtime, which asks real git about a task's branch and checkout when `real` is set.
class GitHost final : public FakeHost {
  public:
    bool real{false};
    // Only the read of the branch's commit fails; git answers everything else.
    bool failedCommitRead{false};
    std::optional<TaskWorktree> createTaskWorktree(const Team& team, const Task& task,
                                                   QString* error) override {
        auto made = FakeHost::createTaskWorktree(team, task, error);
        if (!real || !made)
            return made;
        made->worktree = team.repository + "-" + task.id;
        made->baseCommit = git(team.repository, {"rev-parse", "integration"});
        if (git(team.repository, {"worktree", "add", "-q", "-b", made->branch, made->worktree,
                                  "integration"}) == "<failed>") {
            *error = "git worktree add failed";
            return std::nullopt;
        }
        return made;
    }
    QString taskCommit(const Team& team, const Task& task) const override {
        if (failedCommitRead)
            return {};
        return real ? team_git::taskCommit(team, task) : FakeHost::taskCommit(team, task);
    }
    std::optional<bool> branchExists(const Team& team, const Task& task) const override {
        return real ? team_git::branchExists(team, task) : FakeHost::branchExists(team, task);
    }
    std::optional<QString> ownHead(const Team& team, const Task& task) const override {
        return real ? team_git::ownHead(team, task) : FakeHost::ownHead(team, task);
    }
    std::optional<bool> isMerged(const Team& team, const Task& task) const override {
        return real ? team_git::isMerged(team, task) : FakeHost::isMerged(team, task);
    }
    std::optional<bool> hasUncommittedWork(const QString& worktree) const override {
        return real ? team_git::hasUncommittedWork(worktree)
                    : FakeHost::hasUncommittedWork(worktree);
    }
};
} // namespace

class TeamCompletionReadTest final : public QObject {
    Q_OBJECT

  private:
    std::unique_ptr<QTemporaryDir> directory_;
    GitHost host_;
    std::unique_ptr<LocalJournal> journal_;
    std::unique_ptr<TeamCoordinator> teams_;
    qint64 team_{0};
    QString id_;

    const Team& team() const { return *teams_->team(team_); }
    const Task& get() const { return *team().task(id_); }

    // A reviewed task whose work is merged, by git or by its pull request.
    void mergedAfterReview(const bool byPullRequest) {
        QVERIFY(teams_->createTask(team_, {.title = "Cart", .lane = "Web"}, "lead", &id_).ok());
        QVERIFY(teams_->assignTask(team_, id_, "dev1", "lead").ok());
        QVERIFY(teams_->moveTask(team_, id_, state::inProgress, "dev1").ok());
        if (host_.real)
            QVERIFY(git(get().worktree, {"commit", "-q", "--allow-empty", "-m", "Cart"}) !=
                    "<failed>");
        QVERIFY(teams_->moveTask(team_, id_, state::inReview, "dev1").ok());
        finishReview(*teams_, "rev", "Verdict: no findings", true);
        QCOMPARE(get().state, state::ready);
        if (host_.real)
            QVERIFY(git(team().repository,
                        {"merge", "-q", "--no-ff", "-m", "Merge", get().branch}) != "<failed>");
        if (!byPullRequest) {
            host_.merged.insert(id_);
            return;
        }
        QVERIFY(teams_->updateTask(team_, id_, {{"pull_request", pullRequest}}, "dev1").ok());
        QCOMPARE(get().state, state::ready);
        host_.pullRequests.insert(pullRequest,
                                  {.state = "merged",
                                   .mergeCommit = QString(40, 'e'),
                                   .error = {},
                                   .headCommit = get().headCommit,
                                   .headBranch = get().branch,
                                   .baseBranch = taskScope(team(), get()).integrationBranch,
                                   .url = pullRequest,
                                   .repositoryId = get().acceptance->repositoryId});
    }
    int updates() const {
        return static_cast<int>(journal_->teamUpdates(team_, false, 300).size());
    }
    QStringList openDecisions() const {
        QStringList kinds;
        for (const Decision& decision : team().decisions)
            if (decision.state == "open" && decision.taskId == id_)
                kinds.append(decision.kind);
        return kinds;
    }
    void checkLost(const bool byPullRequest) {
        QCOMPARE(get().state, state::blocked);
        QCOMPARE(get().reviewBlock, QStringLiteral("acceptance_stale"));
        QVERIFY(!get().acceptance);
        QCOMPARE(openDecisions().contains("merged_unverified"), byPullRequest);
    }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void init() {
        teams_.reset();
        journal_.reset();
        directory_ = std::make_unique<QTemporaryDir>();
        QVERIFY(directory_->isValid());
        host_ = {};
        for (const QString& id : {"lead", "dev1", "dev2"})
            host_.add(id);
        host_.add("rev", "claude");
        journal_ = std::make_unique<LocalJournal>(directory_->filePath("journal.sqlite3"));
        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), &host_);
        teams_->setQuietPeriod(60 * 60 * 1000);
        teams_->setPullRequestPeriod(60 * 60 * 1000, 0);
        teams_->load();
        team_ = teams_->create(standardTeam(), "user").teamId;
        QVERIFY(team_ > 0);
    }

    void gitThatDoesNotAnswerKeepsTheTaskReadyUntilItDoes_data() {
        QTest::addColumn<bool>("byPullRequest");
        QTest::addColumn<QString>("unanswered");
        for (const bool byPullRequest : {false, true})
            for (const char* unanswered : {"origin", "head", "checkout", "everything"})
                QTest::addRow("%s, %s", byPullRequest ? "pull request" : "git", unanswered)
                    << byPullRequest << unanswered;
    }
    void gitThatDoesNotAnswerKeepsTheTaskReadyUntilItDoes() {
        QFETCH(bool, byPullRequest);
        QFETCH(QString, unanswered);
        mergedAfterReview(byPullRequest);
        const bool everything = unanswered == "everything";
        host_.unansweredOrigin = everything || unanswered == "origin";
        host_.unansweredHead = everything || unanswered == "head";
        host_.unansweredStatus = everything || unanswered == "checkout";
        // Its disk is away: the folder is not there either, which is not a removed checkout.
        if (everything)
            host_.goneWorktrees.insert(get().worktree);
        const QString accepted = get().acceptance->context;
        const auto history = get().history.size();
        const auto told = updates();
        const QStringList asked = openDecisions();
        for (int check = 0; check < 2; ++check) {
            teams_->checkMerged(team_);
            QCOMPARE(get().state, state::ready);
            QVERIFY(get().acceptance);
            QCOMPARE(get().acceptance->context, accepted);
            QVERIFY(completion::valid(team(), get()));
            QCOMPARE(get().history.size(), history);
            QCOMPARE(updates(), told);
            QCOMPARE(openDecisions(), asked);
        }
        host_.unansweredOrigin = host_.unansweredHead = host_.unansweredStatus = false;
        host_.goneWorktrees.clear();
        teams_->checkMerged(team_);
        QCOMPARE(get().state, state::done);
    }

    void anAnswerThatDiffersWithdrawsTheAcceptance_data() {
        QTest::addColumn<bool>("byPullRequest");
        QTest::addColumn<QString>("answer");
        for (const bool byPullRequest : {false, true})
            for (const char* answer :
                 {"no origin", "another origin", "changes that are not committed", "another head",
                  "the branch is deleted", "the checkout is removed",
                  "another head, the origin does not answer",
                  "changes that are not committed, the head does not answer"})
                QTest::addRow("%s, %s", byPullRequest ? "pull request" : "git", answer)
                    << byPullRequest << answer;
    }
    void anAnswerThatDiffersWithdrawsTheAcceptance() {
        QFETCH(bool, byPullRequest);
        QFETCH(QString, answer);
        mergedAfterReview(byPullRequest);
        host_.completionOriginKnown = answer != "no origin";
        if (answer == "another origin")
            host_.movedOrigin = completion::repositoryId("https://github.com/example/fork");
        if (answer.startsWith("changes"))
            host_.dirty.insert(get().worktree);
        if (answer.startsWith("another head"))
            host_.heads.insert(get().branch, QString(40, 'f'));
        if (answer == "the branch is deleted")
            host_.goneBranches.insert(get().branch);
        if (answer == "the checkout is removed")
            host_.goneWorktrees.insert(get().worktree);
        host_.unansweredOrigin = answer.endsWith("the origin does not answer");
        host_.unansweredHead = answer.endsWith("the head does not answer");
        teams_->checkMerged(team_);
        checkLost(byPullRequest);
    }

    // Real git: once the integration branch has the commit, the branch has no work of its own to
    // hand in any more. One read of the commit that fails then does not mean the branch is gone.
    void aFailedReadOfAMergedCommitIsNotADeletedBranch_data() {
        QTest::addColumn<bool>("byPullRequest");
        QTest::addColumn<bool>("deleted");
        QTest::newRow("git") << false << false;
        QTest::newRow("pull request") << true << false;
        QTest::newRow("git, the branch is deleted") << false << true;
        QTest::newRow("pull request, the branch is deleted") << true << true;
    }
    void aFailedReadOfAMergedCommitIsNotADeletedBranch() {
        QFETCH(bool, byPullRequest);
        QFETCH(bool, deleted);
        const QString repository = directory_->filePath("shop");
        QVERIFY(git(directory_->path(), {"init", "-q", "-b", "integration", repository}) !=
                "<failed>");
        QVERIFY(git(repository, {"commit", "-q", "--allow-empty", "-m", "start"}) != "<failed>");
        QVERIFY(!teams_->remove(team_));
        host_.real = true;
        host_.repository = repository;
        Team shop = standardTeam();
        shop.repository = repository;
        const TeamResult created = teams_->create(shop, "user");
        QVERIFY2(created.ok(), created.error ? qPrintable(created.error->message) : "");
        team_ = created.teamId;
        mergedAfterReview(byPullRequest);
        if (QTest::currentTestFailed())
            return;
        const QString head = get().headCommit;
        QCOMPARE(git(repository, {"rev-parse", get().branch}), head);
        QCOMPARE(team_git::ownHead(team(), get()), std::optional(QString{}));
        if (deleted) {
            QVERIFY(git(get().worktree, {"checkout", "-q", "--detach"}) != "<failed>");
            QVERIFY(git(repository, {"branch", "-D", get().branch}) != "<failed>");
            teams_->checkMerged(team_);
            // Git cannot say that a branch it does not have was merged, so without a pull
            // request the merge is not seen: the task waits for the user.
            if (byPullRequest)
                checkLost(byPullRequest);
            else
                QCOMPARE(get().state, state::ready);
            return;
        }
        const QString accepted = get().acceptance->context;
        const auto history = get().history.size();
        host_.failedCommitRead = true;
        for (int check = 0; check < 2; ++check) {
            teams_->checkMerged(team_);
            QCOMPARE(get().state, state::ready);
            QVERIFY(get().acceptance);
            QCOMPARE(get().acceptance->context, accepted);
            QVERIFY(completion::valid(team(), get()));
            QCOMPARE(get().history.size(), history);
        }
        host_.failedCommitRead = false;
        teams_->checkMerged(team_);
        QCOMPARE(get().state, state::done);
        QCOMPARE(get().headCommit, head);
    }

    // The pull request itself says it is not the accepted work: that is told as before, and what
    // git did not say withdraws nothing.
    void aPullRequestThatDoesNotMatchIsToldWhileGitDoesNotAnswer() {
        mergedAfterReview(true);
        host_.pullRequests[pullRequest].baseBranch = "somewhere-else";
        host_.unansweredOrigin = true;
        teams_->checkMerged(team_);
        QCOMPARE(get().state, state::ready);
        QVERIFY(completion::valid(team(), get()));
        QCOMPARE(openDecisions().count("merged_unverified"), 1);
    }

    void aCloseIsRefusedWhileGitDoesNotAnswer() {
        mergedAfterReview(false);
        host_.unansweredOrigin = true;
        const auto refused =
            teams_->closeTask(team_, id_, get().headCommit, "It is merged.", "lead");
        QVERIFY(refused.error);
        QCOMPARE(refused.error->code, QStringLiteral("stale_revision"));
        QCOMPARE(get().state, state::ready);
        QVERIFY(get().acceptance);
        host_.unansweredOrigin = false;
        QVERIFY(teams_->closeTask(team_, id_, get().headCommit, "It is merged.", "lead").ok());
        QTRY_COMPARE(get().state, state::done);
    }

    void theOriginIsReadApartFromAGitThatFails() {
        const QString repository = directory_->filePath("shop");
        const auto git = [](const QStringList& arguments) {
            QProcess process;
            process.start("git", arguments);
            return process.waitForFinished(15000) && process.exitCode() == 0;
        };
        QVERIFY(git({"init", "-q", repository}));
        QCOMPARE(team_git::completionOrigin(repository), std::optional(QString{}));
        const QString url = "https://github.com/example/shop.git";
        QVERIFY(git({"-C", repository, "remote", "add", "origin", url}));
        QCOMPARE(team_git::completionOrigin(repository),
                 std::optional(completion::repositoryId(url)));
        QVERIFY(risk::evidenceId(*team_git::completionOrigin(repository)));
        // The disk is away, or the folder holds no repository any more.
        QCOMPARE(team_git::completionOrigin(directory_->filePath("away")), std::nullopt);
        QVERIFY(QFile::rename(repository + "/.git", repository + "/git-away"));
        QCOMPARE(team_git::completionOrigin(repository), std::nullopt);
    }
};

QTEST_GUILESS_MAIN(TeamCompletionReadTest)
#include "TeamCompletionReadTest.moc"
