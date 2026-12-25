// ADR 0114 §1: the git a task command asks for is read before the command runs. The
// coordinator cases use a fake runtime that answers when the test says so; the end-to-end case
// a temporary Git repository, a git that is slow on purpose and the scripted fake providers.
// No real provider is started.
#include "AgentTestFixture.h"
#include "ScriptFixture.h"
#include "TeamFakeHost.h"
#include "TestPaths.h"
#include "WorktreeSetupFixture.h"
#include "cloud/WorktreeBranches.h"
#include "runtime/ManagedTaskWorktree.h"
#include "runtime/TeamGit.h"
#include "runtime/TeamWorktreeRemoval.h"
#include "runtime/WorktreeAddition.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>
#include <QTimer>

#include <chrono>
#include <future>
#include <optional>
#include <thread>
#include <vector>

using namespace faifocode::daemon;
using namespace team_test;

namespace {

using Request = TeamCoordinator::TaskRequest;

void git(const QString& directory, const QStringList& arguments) {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start("git", arguments);
    QVERIFY(process.waitForFinished(15000));
    QVERIFY2(process.exitCode() == 0, process.readAllStandardError().constData());
}

// Puts a `git` first on PATH that waits before it runs the real one, until it is destroyed.
// With a log, it writes the arguments of each call there.
struct SlowGit final {
    QByteArray path = qgetenv("PATH");
    QString releasePath;
    bool installed = false;

    explicit SlowGit(const QString& directory, const QString& log = {}, const QString& gate = {})
        : releasePath(gate) {
        const QString real = QStandardPaths::findExecutable(QStringLiteral("git"));
        QFile script(directory + QStringLiteral("/git"));
        if (real.isEmpty() || !QDir().mkpath(directory) || !script.open(QIODevice::WriteOnly))
            return;
        script.write("#!/bin/sh\n");
        if (!log.isEmpty())
            script.write("printf '%s\\n' \"$*\" >> '" + log.toUtf8() + "'\n");
        if (releasePath.isEmpty())
            script.write("sleep 0.3\n");
        else
            script.write("while [ ! -f '" + releasePath.toUtf8().replace("'", "'\\''") +
                         "' ]; do sleep 0.01; done\n");
        script.write("exec '" + real.toUtf8() + "' \"$@\"\n");
        script.close();
        installed = script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        qputenv("PATH", directory.toUtf8() + ':' + path);
    }
    bool release() const {
        if (releasePath.isEmpty())
            return true;
        QFile gate(releasePath);
        return gate.open(QIODevice::WriteOnly);
    }
    ~SlowGit() {
        // An assertion failure must also release the worker before the fixture joins it.
        (void)release();
        qputenv("PATH", path);
    }
    SlowGit(const SlowGit&) = delete;
    SlowGit& operator=(const SlowGit&) = delete;
};

// Puts a `git` first on PATH whose `worktree add` waits up to a second for another one to run
// beside it, and writes down whether it met any. A script fixture, so Windows runs it too.
struct MeetingGit final {
    QByteArray path = qgetenv("PATH");
    QString notes;
    bool installed = false;

    // `fetches`: a fetch counts as well as an added worktree.
    MeetingGit(const QString& directory, const QString& running, const bool fetches = false)
        : notes(directory) {
        const QString real = QStandardPaths::findExecutable(QStringLiteral("git"));
        QFile script(directory + u'/' + fixtureName(QStringLiteral("git")));
        if (real.isEmpty() || !QDir().mkpath(directory) || !script.open(QIODevice::WriteOnly))
            return;
        script.write(
            "#!/usr/bin/env python3\nimport os,subprocess,sys,time\nreal,notes,running,also=");
        script.write(
            QJsonDocument(QJsonArray{real, directory, running, fetches ? "fetch" : "worktree add"})
                .toJson());
        script.write(R"PY(
def git():
    return subprocess.call([real] + sys.argv[1:])
def note(name, line):
    with open(os.path.join(notes, name), 'a') as log:
        log.write(line + '\n')
if ('worktree', 'add') not in zip(sys.argv[1:], sys.argv[2:]) and also not in sys.argv[1:]:
    sys.exit(git())
note('added', 'add')
mine = os.path.join(running, str(os.getpid()))
open(mine, 'w').close()
for turn in range(50):
    if len(os.listdir(running)) > 1:
        note('met', 'met')
        break
    time.sleep(0.02)
status = git()
os.remove(mine)
sys.exit(status)
)PY");
        installed = finalizeScriptFixture(script);
        qputenv("PATH", QDir::toNativeSeparators(directory).toLocal8Bit() +
                            QDir::listSeparator().toLatin1() + path);
    }
    qsizetype lines(const QString& name) const {
        QFile file(notes + u'/' + name);
        return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
    }
    ~MeetingGit() { qputenv("PATH", path); }
    MeetingGit(const MeetingGit&) = delete;
    MeetingGit& operator=(const MeetingGit&) = delete;
};

} // namespace

class TeamTaskGitTest final : public QObject {
    Q_OBJECT

  private:
    QTemporaryDir directory_;
    FakeHost host_;
    std::unique_ptr<LocalJournal> journal_;
    std::unique_ptr<TeamCoordinator> teams_;
    qint64 team_{0};
    QString task_;

    const Task& task() { return *teams_->team(team_)->task(task_); }
    Request assignment(const QString& owner, const QString& actor = QStringLiteral("lead")) {
        return {.kind = Request::Kind::Assign,
                .teamId = team_,
                .taskId = task_,
                .actor = actor,
                .owner = owner};
    }
    Request move(const QString& to, const QString& actor) {
        return {.kind = Request::Kind::Move,
                .teamId = team_,
                .taskId = task_,
                .actor = actor,
                .to = to};
    }
    // Prepares the assignment and runs it when it may, as the session runtime does.
    void assignPrepared(const QString& owner, std::optional<TeamResult>& result) {
        teams_->prepare(assignment(owner), [this, owner, &result] {
            result = teams_->assignTask(team_, task_, owner, "lead");
        });
    }

  private slots:
    void createsBesideTheCanonicalRepositoryAndRefusesCollisions() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString repository = directory.filePath("repo with ' and $");
        QVERIFY(QDir().mkpath(repository));
        git(repository, {"init", "-b", "main"});
        git(repository, {"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid",
                         "-c", "commit.gpgsign=false", "commit", "--allow-empty", "-m", "initial"});
        Team team = standardTeam();
        team.repository = repository;
        team.integrationBranch = "main";
        Task task;
        task.id = "T-7";
        task.branchType = "fix";
        task.branchSlug = "checkout";
        const auto made = team_git::createWorktree(team, task);
        QVERIFY2(made.worktree.has_value(), qPrintable(made.error));
        QCOMPARE(made.worktree->branch, QStringLiteral("fix/checkout-t7"));
        QCOMPARE(QFileInfo(made.worktree->worktree).fileName(),
                 QStringLiteral("repo with ' and $-fix-checkout-t7"));
        QVERIFY(team_git::createWorktree(team, task).error.contains("path"));

        task.id = "T-8";
        git(repository, {"branch", "fix/checkout-t8"});
        QVERIFY(team_git::createWorktree(team, task).error.contains("branch"));

#ifndef Q_OS_WIN
        task.id = "T-9";
        const auto dangling = directory.filePath("repo with ' and $-fix-checkout-t9");
        QVERIFY(QFile::link(directory.filePath("missing"), dangling));
        QVERIFY(team_git::createWorktree(team, task).error.contains("already exists"));
        QVERIFY(QFileInfo(dangling).isSymLink());
#endif
        team.repository = "relative";
        QVERIFY(!team_git::createWorktree(team, task).worktree.has_value());
    }

    // The leaders' checkouts, the background fetches and the team's other git run on different
    // threads. A fetch and a worktree each hold the repository; another repository does not wait.
    void gitWritesToARepositoryOneAtATime() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString repository = directory.filePath("repo");
        QVERIFY(QDir().mkpath(repository));
        git(repository, {"init", "-b", "main"});
        git(repository, {"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid",
                         "-c", "commit.gpgsign=false", "commit", "--allow-empty", "-m", "initial"});
        const QString origin = directory.filePath("origin.git");
        git(repository, {"init", "--bare", origin});
        git(repository, {"remote", "add", "origin", origin});
        git(repository, {"push", "origin", "main"});
        const QString other = directory.filePath("other");
        QVERIFY(QDir().mkpath(other));
        git(other, {"init", "-b", "main"});
        Team team = standardTeam();
        team.repository = repository;
        team.integrationBranch = "main";
        Task task;
        task.id = "T-7";
        task.branchType = "fix";
        task.branchSlug = "checkout";

        const QString running = directory.filePath("running");
        QVERIFY(QDir().mkpath(running));
        const MeetingGit meeting(directory.filePath("bin"), running, /*fetches=*/true);
        QVERIFY(meeting.installed);
        teams::WorktreeAnswer forTask;
        team_git::LeaderCheckout forLeader;
        auto fetched = team_git::IntegrationFetch::failed;
        std::vector<std::thread> threads;
        threads.emplace_back([&] { forTask = team_git::createWorktree(team, task); });
        threads.emplace_back([&] { forLeader = team_git::prepareLeaderCheckout(team, {}); });
        threads.emplace_back([&] { fetched = team_git::fetchIntegration(team); });
        for (auto& thread : threads)
            thread.join();
        QVERIFY2(forTask.worktree.has_value(), qPrintable(forTask.error));
        QVERIFY2(forLeader.error.isEmpty(), qPrintable(forLeader.error));
        QCOMPARE(fetched, team_git::IntegrationFetch::fetched);
        QCOMPARE(meeting.lines("added"), 4);
        QCOMPARE(meeting.lines("met"), 0);

        // A branch's upstream and a task's base are both written to the repository's config.
        {
            const std::vector<QStringList> writes{
                {"config", "--local", "branch.main.faifocode-base", "refs/heads/main"},
                {"branch", "--set-upstream-to=origin/main", "main"}};
            std::vector<std::future<std::optional<QString>>> waiting;
            {
                const RepositoryWrite busy(repository);
                for (const auto& arguments : writes)
                    waiting.push_back(std::async(std::launch::async, [&repository, &arguments] {
                        return team_git::output(repository, arguments);
                    }));
                for (const auto& write : waiting)
                    QCOMPARE(write.wait_for(std::chrono::milliseconds(300)),
                             std::future_status::timeout);
            }
            for (auto& write : waiting)
                QVERIFY(write.get().has_value());
        }

        // So are the worktrees that go, the registrations of missing ones and a phone's worktree.
        {
            const QString cleaned = directory.filePath("cleaned");
            const QString missing = directory.filePath("missing");
            const QString reviewed = directory.filePath("reviewed");
            for (const QString& path : {cleaned, missing, reviewed})
                git(repository, {"worktree", "add", "-b", QFileInfo(path).fileName(), path});
            const QString identity = faifocode::git::linkedWorktreeIdentity(missing);
            const QString gone = QFileInfo(missing).canonicalFilePath();
            QVERIFY(QDir(missing).removeRecursively());
            QString error;
            team_git::Checkout chosen;
            for (const auto& checkout :
                 team_git::repositoryCheckouts(QFileInfo(repository).canonicalFilePath(), &error))
                if (QFileInfo(checkout.path).fileName() == "reviewed")
                    chosen = checkout;
            QVERIFY2(error.isEmpty(), qPrintable(error));
            const QString head =
                team_git::output(repository, {"rev-parse", "HEAD"}).value_or(QString{}).trimmed();
            QCOMPARE(chosen.head, head);

            QThreadPool pool;
            pool.setMaxThreadCount(2);
            QObject receiver;
            QHash<QString, QString> removed;
            const auto registered = [&] {
                return team_git::output(repository, {"worktree", "list"}).value_or(QString{});
            };
            std::vector<std::future<QString>> waiting;
            {
                const RepositoryWrite busy(repository);
                team_git::removeInBackground(
                    pool, &receiver, repository, QFileInfo(cleaned).canonicalFilePath(),
                    [&](const QString& refusal) { removed.insert("cleaned", refusal); });
                team_git::removeInBackground(
                    pool, &receiver, repository, gone,
                    [&](const QString& refusal) { removed.insert("missing", refusal); }, identity,
                    {"missing", head}, /*reconcileMissing=*/true);
                waiting.push_back(std::async(std::launch::async, [&] {
                    return team_git::removeCheckedWorktree(
                        QFileInfo(repository).canonicalFilePath(), chosen);
                }));
                waiting.push_back(std::async(std::launch::async,
                                             [&] { return team_git::pruneWorktrees(repository); }));
                waiting.push_back(std::async(std::launch::async, [&] {
                    return addWorktree(repository, "feat/phone", "main").message;
                }));
                QTest::qWait(500);
                for (const auto& write : waiting)
                    QCOMPARE(write.wait_for(std::chrono::milliseconds(0)),
                             std::future_status::timeout);
                QVERIFY(removed.isEmpty());
                QVERIFY(QFileInfo::exists(cleaned) && QFileInfo::exists(reviewed));
                QVERIFY(registered().contains("missing"));
                QVERIFY(!registered().contains("feat/phone"));
            }
            for (auto& write : waiting)
                QCOMPARE(write.get(), QString{});
            QTRY_COMPARE(removed.size(), 2);
            QCOMPARE(removed.value("cleaned"), QString{});
            QVERIFY(!QFileInfo::exists(cleaned) && !QFileInfo::exists(reviewed));
            QVERIFY(!registered().contains("missing"));
            QVERIFY(registered().contains("feat/phone"));
        }

        const RepositoryWrite held(repository);
        const RepositoryWrite again(repository, 0);
        QVERIFY(again.held());
        bool inWorktree = true;
        bool inOther = false;
        std::thread([&] {
            inWorktree = RepositoryWrite(forLeader.worktree, 0).held();
            inOther = RepositoryWrite(other, 0).held();
        }).join();
        QVERIFY(!inWorktree);
        QVERIFY(inOther);
    }

    // Git reads every registered worktree while it adds one, and fails on an entry another add
    // has half written. Tasks, the leader's checkout, agent jobs and a phone's request add on
    // different threads.
    void oneWorktreeIsAddedToARepositoryAtATime() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString repository = directory.filePath("repo");
        QVERIFY(QDir().mkpath(repository));
        git(repository, {"init", "-b", "main"});
        git(repository, {"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid",
                         "-c", "commit.gpgsign=false", "commit", "--allow-empty", "-m", "initial"});
        Team team = standardTeam();
        team.repository = repository;
        team.integrationBranch = "main";
        Task task;
        task.id = "T-7";
        task.branchType = "fix";
        task.branchSlug = "checkout";

        const QString running = directory.filePath("running");
        QVERIFY(QDir().mkpath(running));
        const MeetingGit meeting(directory.filePath("bin"), running);
        QVERIFY(meeting.installed);
        teams::WorktreeAnswer forTask;
        team_git::LeaderCheckout forLeader;
        agent_worktree::Created forJob;
        AddedWorktree forPhone;
        std::vector<std::thread> threads;
        threads.emplace_back([&] { forTask = team_git::createWorktree(team, task); });
        threads.emplace_back([&] { forLeader = team_git::prepareLeaderCheckout(team, {}); });
        threads.emplace_back(
            [&] { forJob = agent_worktree::create(repository, "Build", "0123456789"); });
        threads.emplace_back([&] { forPhone = addWorktree(repository, "feat/phone", "main"); });
        for (auto& thread : threads)
            thread.join();

        QVERIFY2(forTask.worktree.has_value(), qPrintable(forTask.error));
        QVERIFY2(forLeader.error.isEmpty(), qPrintable(forLeader.error));
        QVERIFY2(forJob.error.isEmpty(), qPrintable(forJob.error));
        QVERIFY2(forPhone.errorCode.isEmpty(), qPrintable(forPhone.message));
        QCOMPARE(meeting.lines("added"), 4);
        QCOMPARE(meeting.lines("met"), 0);
    }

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
        teams_->setQuietPeriod(60 * 60 * 1000);
        teams_->load();
        team_ = teams_->create(standardTeam(), "user").teamId;
        QVERIFY(team_ > 0);
        QVERIFY(teams_->createTask(team_, {.title = "Cart", .lane = "Web"}, "lead", &task_).ok());
        host_.asked = 0;
    }

    void anAssignmentWaitsForItsWorktreeAndDoesNotAskForItAgain() {
        host_.holdAnswers = true;
        std::optional<TeamResult> result;
        assignPrepared("dev1", result);
        // Git has the question; the command has not run and the team is as it was.
        QVERIFY(!result);
        QCOMPARE(host_.held.size(), 1);
        QVERIFY(teams_->checksOpen());
        QVERIFY(task().owner.isEmpty());
        // The team answers other commands meanwhile.
        QString other;
        QVERIFY(teams_->createTask(team_, {.title = "Api", .lane = "Api"}, "lead", &other).ok());
        host_.answer();
        QVERIFY(result && result->ok());
        QCOMPARE(task().owner, QStringLiteral("dev1"));
        QCOMPARE(task().worktree, QStringLiteral("/wt/") + task_);
        QCOMPARE(task().baseCommit, QStringLiteral("base"));
        QCOMPARE(host_.made, 1);
        QVERIFY(!teams_->checksOpen());
    }

    void commandsThatWaitForOneWorktreeShareTheQuestion() {
        host_.holdAnswers = true;
        std::optional<TeamResult> first;
        std::optional<TeamResult> second;
        assignPrepared("dev1", first);
        assignPrepared("dev2", second);
        QCOMPARE(host_.held.size(), 1);
        host_.answer();
        QVERIFY(first && first->ok());
        // The second runs after the first and is refused by what the first did.
        QVERIFY(second && !second->ok());
        QCOMPARE(second->error->code, QStringLiteral("invalid_transition"));
        QCOMPARE(task().owner, QStringLiteral("dev1"));
        QCOMPARE(host_.made, 1);
    }

    void aWorktreeGitCouldNotMakeRefusesEveryCommandThatWaited() {
        host_.holdAnswers = true;
        host_.worktreeError = QStringLiteral("git could not create the worktree.");
        std::optional<TeamResult> first;
        std::optional<TeamResult> second;
        assignPrepared("dev1", first);
        assignPrepared("dev2", second);
        host_.answer();
        for (const auto& result : {first, second}) {
            QVERIFY(result && !result->ok());
            QCOMPARE(result->error->code, QStringLiteral("worktree_unavailable"));
            QCOMPARE(result->error->message, host_.worktreeError);
        }
        // Neither asked again on its own.
        QCOMPARE(host_.made, 1);
        QVERIFY(task().owner.isEmpty());
        QVERIFY(task().branch.isEmpty());
        // The answer was theirs alone: the next assignment asks git again.
        host_.holdAnswers = false;
        host_.worktreeError.clear();
        QVERIFY(teams_->assignTask(team_, task_, "dev1", "lead").ok());
        QCOMPARE(host_.made, 2);
    }

    void aWorktreeMadeForACommandRefusedMeanwhileStaysWithTheTask() {
        host_.holdAnswers = true;
        std::optional<TeamResult> result;
        assignPrepared("dev1", result);
        // While git works, the leader blocks the task: it is no longer assigned.
        QVERIFY(
            teams_->moveTask(team_, task_, state::blocked, "lead", "The API is not ready").ok());
        host_.answer();
        QVERIFY(result && !result->ok());
        QCOMPARE(result->error->code, QStringLiteral("invalid_transition"));
        QVERIFY(task().owner.isEmpty());
        // The path and the branch are taken, so the task keeps them and says why.
        QCOMPARE(task().worktree, QStringLiteral("/wt/") + task_);
        QCOMPARE(task().branch, QStringLiteral("team/%1/%2").arg(team_).arg(task_));
        QCOMPARE(task().history.constLast().kind, QStringLiteral("worktree"));
        // Its next assignment uses them instead of asking git for what is there.
        host_.holdAnswers = false;
        QVERIFY(teams_->moveTask(team_, task_, state::todo, "lead").ok());
        const int askedBefore = host_.asked;
        std::optional<TeamResult> again;
        assignPrepared("dev1", again);
        QVERIFY(again && again->ok());
        QCOMPARE(host_.asked, askedBefore);
        QCOMPARE(host_.made, 1);
    }

    void aCommandThatWouldBeRefusedOrAsksNothingRunsAtOnce() {
        host_.holdAnswers = true;
        int ran = 0;
        // Not a developer, not the leader, no such task, no such team.
        teams_->prepare(assignment("rev"), [&] { ++ran; });
        teams_->prepare(assignment("dev1", "dev2"), [&] { ++ran; });
        Request missing = assignment("dev1");
        missing.taskId = QStringLiteral("T-99");
        teams_->prepare(missing, [&] { ++ran; });
        missing = assignment("dev1");
        missing.teamId = team_ + 100;
        teams_->prepare(missing, [&] { ++ran; });
        // A handover without a reason.
        Request handover = assignment("dev1");
        handover.kind = Request::Kind::Handover;
        teams_->prepare(handover, [&] { ++ran; });
        // A move that reads nothing, and a hand to review that is not the owner's.
        teams_->prepare(move(state::blocked, "lead"), [&] { ++ran; });
        teams_->prepare(move(state::inReview, "lead"), [&] { ++ran; });
        QCOMPARE(ran, 7);
        QCOMPARE(host_.asked, 0);
        QCOMPARE(host_.made, 0);
        QVERIFY(!teams_->checksOpen());
    }

    void aHandoverMakesTheWorktreeOfATaskThatHasNone() {
        host_.holdAnswers = true;
        Request handover = assignment("dev2");
        handover.kind = Request::Kind::Handover;
        handover.reason = QStringLiteral("Dev 2 knows the cart");
        std::optional<TeamResult> result;
        teams_->prepare(handover, [&] {
            result = teams_->handoverTask(team_, task_, "dev2", handover.reason, "lead");
        });
        QVERIFY(!result);
        host_.answer();
        QVERIFY(result && result->ok());
        QCOMPARE(task().owner, QStringLiteral("dev2"));
        QCOMPARE(task().worktree, QStringLiteral("/wt/") + task_);
        QCOMPARE(host_.made, 1);
    }

    void aHandToReviewReadsTheWorktreeBeforeItRuns() {
        QVERIFY(teams_->assignTask(team_, task_, "dev1", "lead").ok());
        QVERIFY(teams_->moveTask(team_, task_, state::inProgress, "dev1").ok());
        host_.heads.insert(task().branch, QStringLiteral("c0ffee"));
        host_.holdAnswers = true;
        const int readsBefore = host_.statusReads;
        std::optional<TeamResult> result;
        teams_->prepare(move(state::inReview, "dev1"),
                        [&] { result = teams_->moveTask(team_, task_, state::inReview, "dev1"); });
        QVERIFY(!result);
        QVERIFY(teams_->checksOpen());
        QCOMPARE(task().state, state::inProgress);
        // Only the hand to review is answered; the review's diff, asked next, stays held.
        const auto answer = host_.held.takeFirst();
        answer();
        QVERIFY(result && result->ok());
        QCOMPARE(task().state, state::inReview);
        QCOMPARE(task().headCommit, QStringLiteral("c0ffee"));
        // The worktree was read once, for the question, and not again by the command.
        QCOMPARE(host_.statusReads, readsBefore + 1);
    }

    void uncommittedWorkReadBeforehandRefusesTheHandToReview() {
        QVERIFY(teams_->assignTask(team_, task_, "dev1", "lead").ok());
        QVERIFY(teams_->moveTask(team_, task_, state::inProgress, "dev1").ok());
        host_.dirty.insert(task().worktree);
        host_.holdAnswers = true;
        std::optional<TeamResult> result;
        teams_->prepare(move(state::inReview, "dev1"), [&] {
            // Committed since the question was asked: the command goes by what was read.
            host_.dirty.clear();
            result = teams_->moveTask(team_, task_, state::inReview, "dev1");
        });
        host_.answer();
        QVERIFY(result && !result->ok());
        QCOMPARE(result->error->code, QStringLiteral("uncommitted_work"));
        QCOMPARE(task().state, state::inProgress);
        // The answer is gone with its command: the next one reads the worktree itself.
        host_.holdAnswers = false;
        QVERIFY(teams_->moveTask(team_, task_, state::inReview, "dev1").ok());
    }
};

// The session runtime with a real repository and a git that takes its time: the commands
// answer later and the event loop runs while git works.
class TeamTaskGitProtocolTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void theEventLoopRunsWhileGitWorksForATaskCommand() {
        FAIFOCODE_SKIP_ON_WINDOWS(
            "the fixture is a POSIX shell script (fake git/gh) that Windows cannot run");
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const QString repository = fixture.directory.filePath("shop");
        QVERIFY(QDir().mkpath(repository));
        git(repository, {"init", "-q", "-b", "integration"});
        git(repository, {"-c", "user.email=t@example.com", "-c", "user.name=T", "commit", "-q",
                         "--allow-empty", "-m", "start"});
        const auto command = [&](const QString& type, const QJsonObject& payload) {
            return fixture.host->handleCommand(agent_test::request(type, payload), "desktop-test");
        };
        const QJsonObject created = command(
            "team.create",
            {{"repository", repository},
             {"name", "Shop"},
             {"integration_branch", "integration"},
             {"plan", QJsonObject{{"leader", QJsonObject{{"provider", "codex"}}},
                                  {"developers", QJsonObject{{"count", 1}, {"provider", "codex"}}},
                                  {"reviewer", QJsonObject{{"provider", "claude"}}}}}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        const QJsonObject team = created.value("team").toObject();
        const QString teamId = team.value("id").toString();
        const QJsonArray members = team.value("members").toArray();
        const QString leader = members.at(0).toObject().value("session_id").toString();
        const QString developer = members.at(1).toObject().value("session_id").toString();
        for (const QString& title : {"Cart", "Checkout"})
            QVERIFY(command("team.task.create", {{"team_id", teamId}, {"title", title}})
                        .value("ok")
                        .toBool());

        // The loop's pulse: a timer that only fires while the event loop runs.
        int ticks = 0;
        QTimer pulse;
        connect(&pulse, &QTimer::timeout, &pulse, [&ticks] { ++ticks; });
        pulse.start(10);
        const SlowGit slow(fixture.directory.filePath("bin"));
        QVERIFY(slow.installed);

        // The user assigns: the worktree is two slow git calls.
        QJsonObject reply;
        int ticksAtReply = 0;
        fixture.host->handleCommandDeferred(
            agent_test::request("team.task.assign",
                                {{"team_id", teamId}, {"task_id", "T-1"}, {"owner", developer}}),
            "desktop-test", [&](const QJsonObject& result) {
                reply = result;
                ticksAtReply = ticks;
            });
        QVERIFY(reply.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(!reply.isEmpty(), 30000);
        QVERIFY2(reply.value("ok").toBool(), qPrintable(agent_test::text(reply)));
        QVERIFY2(ticksAtReply >= 10, qPrintable(QString::number(ticksAtReply)));
        const QString worktree = reply.value("task").toObject().value("worktree").toString();
        QVERIFY(QFileInfo(worktree).isDir());
        // T-93: named from its title.
        QVERIFY(worktree.endsWith(QStringLiteral("shop-feat-cart-t1")));

        // The leader's tool assigns the other task the same way.
        reply = {};
        ticks = 0;
        fixture.host->handleAgentCommandDeferred(
            fixture.host->agentToken(leader), "agents.team_task_assign",
            {{"task_id", "T-2"}, {"owner", fixture.number(developer)}},
            [&](const QJsonObject& result) {
                reply = result;
                ticksAtReply = ticks;
            });
        QVERIFY(reply.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(!reply.isEmpty(), 30000);
        QVERIFY2(reply.value("ok").toBool(), qPrintable(agent_test::text(reply)));
        QVERIFY2(ticksAtReply >= 10, qPrintable(QString::number(ticksAtReply)));
        QVERIFY(QFileInfo(reply.value("task").toObject().value("worktree").toString()).isDir());

        // The developer's tool hands its task to review: the worktree's status and the
        // branch's commit are two more. T-38: a hand to review needs a commit of its own.
        git(worktree, {"-c", "user.email=t@example.com", "-c", "user.name=T", "commit", "-q",
                       "--allow-empty", "-m", "Cart"});
        QVERIFY(fixture
                    .agents(developer, "agents.team_task_update",
                            {{"task_id", "T-1"}, {"state", "in_progress"}})
                    .value("ok")
                    .toBool());
        reply = {};
        ticks = 0;
        fixture.host->handleAgentCommandDeferred(
            fixture.host->agentToken(developer), "agents.team_task_update",
            {{"task_id", "T-1"}, {"state", "in_review"}}, [&](const QJsonObject& result) {
                reply = result;
                ticksAtReply = ticks;
            });
        QVERIFY(reply.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(!reply.isEmpty(), 30000);
        QVERIFY2(reply.value("ok").toBool(), qPrintable(agent_test::text(reply)));
        QVERIFY2(ticksAtReply >= 10, qPrintable(QString::number(ticksAtReply)));
        QCOMPARE(reply.value("task").toObject().value("state").toString(),
                 QStringLiteral("in_review"));

        // A tool that asks git nothing, and a caller the broker refuses, answer at once.
        reply = {};
        fixture.host->handleAgentCommandDeferred(
            fixture.host->agentToken(developer), "agents.team_tasks", {},
            [&](const QJsonObject& result) { reply = result; });
        QVERIFY(reply.value("ok").toBool());
        reply = {};
        fixture.host->handleAgentCommandDeferred(
            "forged", "agents.team_task_assign", {{"task_id", "T-2"}},
            [&](const QJsonObject& result) { reply = result; });
        QCOMPARE(reply.value("error_code").toString(), QStringLiteral("authentication_failed"));
        // Git is left to finish what the review asked before the runtime goes.
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.host->teamChecksPending(), 30000);
    }

    // A team works on a branch that is not the repository's default, and the two disagree about
    // the setup: the worktree of a task starts from the team's branch, so that one counts.
    void aTeamTaskIsSetUpFromTheTeamsIntegrationBranch() {
        FAIFOCODE_SKIP_ON_WINDOWS("a worktree is not set up on Windows");
        using worktree_setup_test::git;
        const auto configured = [](const QByteArray& branch) {
            return "version: 1\nsetup:\n  steps:\n    - run: echo " + branch + " >> runs.txt\n";
        };
        const worktree_setup_test::Fixture f(configured("main"));
        const QString origin = f.root + "/origin.git";
        QVERIFY(git(f.repository, {"init", "-q", "--bare", origin}));
        QVERIFY(git(f.repository, {"remote", "add", "origin", origin}));
        QVERIFY(git(f.repository, {"switch", "-q", "-c", "release/team"}));
        QVERIFY(f.configure(configured("team")));
        QVERIFY(git(f.repository, {"push", "-q", "origin", "main", "release/team"}));
        QVERIFY(git(f.repository, {"switch", "-q", "main"}));
        QVERIFY(git(f.repository, {"branch", "-q", "-D", "release/team"}));
        QVERIFY(git(f.repository, {"remote", "set-head", "origin", "main"}));

        agent_test::Fixture daemon;
        QVERIFY(daemon.open());
        const auto run = [&](const QString& type, const QJsonObject& payload,
                             const QString& session = {}) {
            const auto result = std::make_shared<QJsonObject>();
            daemon.host->handleCommandDeferred(
                agent_test::request(type, payload, session, session.isEmpty() ? -1 : 1),
                "desktop-test", [result](const QJsonObject& reply) { *result = reply; });
            (void)QTest::qWaitFor([result] { return !result->isEmpty(); }, 15000);
            return *result;
        };
        const QJsonObject codex{{"provider", "codex"}};
        const auto created =
            run("team.create",
                {{"repository", f.repository},
                 {"name", "Shop"},
                 {"integration_branch", "release/team"},
                 {"plan", QJsonObject{{"leader", codex},
                                      {"developers", codex},
                                      {"reviewer", QJsonObject{{"provider", "claude"}}}}}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        const auto team = created.value("team").toObject();
        const auto teamId = team.value("id").toString();
        const auto developer =
            team.value("members").toArray().at(1).toObject().value("session_id").toString();
        QVERIFY(
            run("team.task.create", {{"team_id", teamId}, {"title", "Cart"}}).value("ok").toBool());
        const auto assigned = run("team.task.assign",
                                  {{"team_id", teamId}, {"task_id", "T-1"}, {"owner", developer}});
        QVERIFY2(assigned.value("ok").toBool(), qPrintable(agent_test::text(assigned)));
        const auto task = assigned.value("task").toObject();

        QJsonObject preview;
        QTRY_VERIFY_WITH_TIMEOUT(
            (preview = run("session.setup.preview", {}, developer)).value("worktree_path") ==
                task.value("worktree"),
            15000);
        const auto base = preview.value("config").toObject().value("base").toObject();
        QCOMPARE(base.value("ref").toString(), QStringLiteral("refs/remotes/origin/release/team"));
        QCOMPARE(base.value("reason").toString(), QStringLiteral("recorded"));
        QCOMPARE(base.value("commit"), task.value("base_commit"));
        QCOMPARE(preview.value("steps").toArray().first().toObject().value("command").toString(),
                 QStringLiteral("echo team >> runs.txt"));
        QTRY_VERIFY_WITH_TIMEOUT(!daemon.host->teamChecksPending(), 30000);
    }

    // A repository the daemon has not seen is asked about off the event loop before the
    // command that names it runs; a known one is answered inside the call.
    void aFirstSeenRepositoryIsLearnedBeforeTheCommandRuns() {
        FAIFOCODE_SKIP_ON_WINDOWS(
            "the fixture is a POSIX shell script (fake git/gh) that Windows cannot run");
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const QString repository = fixture.directory.filePath("shop");
        QVERIFY(QDir().mkpath(repository));
        git(repository, {"init", "-q", "-b", "integration"});
        git(repository, {"-c", "user.email=t@example.com", "-c", "user.name=T", "commit", "-q",
                         "--allow-empty", "-m", "start"});
        QTimer eventLoopProbe;
        const QString log = fixture.directory.filePath("git-calls");
        const SlowGit slow(fixture.directory.filePath("bin"), log,
                           fixture.directory.filePath("release-git"));
        QVERIFY(slow.installed);
        const auto lookups = [&log] {
            QFile file(log);
            return file.open(QIODevice::ReadOnly) ? file.readAll().count("--git-common-dir") : 0;
        };

        QJsonObject reply;
        const auto list = [&] {
            reply = {};
            fixture.host->handleCommandDeferred(
                agent_test::request("team.list", {{"repository", repository}}), "desktop-test",
                [&](const QJsonObject& result) { reply = result; });
        };
        list();
        QVERIFY(reply.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(lookups(), 1, 30000);
        bool eventLoopRan = false;
        QTimer::singleShot(0, &eventLoopProbe, [&] { eventLoopRan = true; });
        QTRY_VERIFY(eventLoopRan);
        QVERIFY(reply.isEmpty()); // Git is still held, yet the daemon's loop ran.
        QVERIFY(slow.release());
        QTRY_VERIFY_WITH_TIMEOUT(!reply.isEmpty(), 30000);
        QVERIFY2(reply.value("ok").toBool(), qPrintable(agent_test::text(reply)));
        QCOMPARE(lookups(), 1);
        // Known now: the next command that names it does not wait.
        list();
        QVERIFY(reply.value("ok").toBool());

        // A team is created there without another question about the path.
        reply = {};
        fixture.host->handleCommandDeferred(
            agent_test::request(
                "team.create",
                {{"repository", repository},
                 {"name", "Shop"},
                 {"integration_branch", "integration"},
                 {"plan",
                  QJsonObject{{"leader", QJsonObject{{"provider", "codex"}}},
                              {"developers", QJsonObject{{"count", 1}, {"provider", "codex"}}},
                              {"reviewer", QJsonObject{{"provider", "claude"}}}}}}),
            "desktop-test", [&](const QJsonObject& result) { reply = result; });
        QVERIFY2(reply.value("ok").toBool(), qPrintable(agent_test::text(reply)));
        QCOMPARE(QFileInfo(reply.value("team").toObject().value("repository").toString())
                     .canonicalFilePath(),
                 QFileInfo(repository).canonicalFilePath());
        // Its members start in the repository and are read with the team: one question in all.
        QVERIFY(fixture.host
                    ->handleCommand(
                        agent_test::request(
                            "team.get", {{"team_id", reply.value("team").toObject().value("id")}}),
                        "desktop-test")
                    .value("ok")
                    .toBool());
        QCOMPARE(lookups(), 1);

        // A client that is not the local one is refused inside the call, with nothing asked.
        reply = {};
        fixture.host->handleCommandDeferred(
            agent_test::request("team.list", {{"repository", fixture.directory.filePath("other")}}),
            "cloud-control-v2", [&](const QJsonObject& result) { reply = result; });
        QCOMPARE(reply.value("error_code").toString(), QStringLiteral("forbidden"));
    }
};

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    int status = 0;
    {
        TeamTaskGitTest test;
        status |= QTest::qExec(&test, argc, argv);
    }
    {
        TeamTaskGitProtocolTest test;
        status |= QTest::qExec(&test, argc, argv);
    }
    return status;
}

#include "TeamTaskGitTest.moc"
