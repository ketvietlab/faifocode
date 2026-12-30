// ADR 0114 §10: the team page's disk warning and the removal of a done task's worktree. The
// coordinator cases use a fake runtime over real folders; the git cases a temporary repository
// with a bare remote; the refusal of agents the session runtime with the scripted fake
// providers. No network and no real provider.
#include "../ProcessCpuTime.h"
#include "AgentTestFixture.h"
#include "TeamFakeHost.h"
#include "TestPaths.h"
#include "TestSymlink.h"
#include "agents/AgentBroker.h"
#include "agents/AgentMcpServer.h"
#include "runtime/TeamWorktreeRemoval.h"
#include "storage/LocalJournal.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>
#include <QTimer>

#include <algorithm>
#include <memory>
#include <utility>

using namespace faifocode::daemon;
using namespace team_test;

namespace {

const QString evidence = QStringLiteral("0123456789abcdef0123456789abcdef01234567");

QString git(const QString& directory, const QStringList& arguments) {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start("git", QStringList{"-c", "user.email=t@example.com", "-c", "user.name=T", "-c",
                                     "init.defaultBranch=main"} +
                             arguments);
    if (!process.waitForFinished(15000) || process.exitCode() != 0) {
        qWarning("%s", process.readAllStandardError().constData());
        return QStringLiteral("<failed>");
    }
    return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
}

bool write(const QString& path, const QByteArray& text) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(text) == text.size();
}

} // namespace

class TeamStorageTest final : public QObject {
    Q_OBJECT

  private:
    QTemporaryDir directory_;
    FakeHost host_;
    std::unique_ptr<LocalJournal> journal_;
    std::unique_ptr<TeamCoordinator> teams_;
    qint64 team_{0};
    QString note_;

    // A task of dev1's with its worktree on disk, intentionally completed by the user unless `done`
    // is false.
    QString taskWithWorktree(const QString& title, const bool done = true) {
        QString id;
        (void)teams_->createTask(team_, {.title = title, .lane = "Web"}, "lead", &id);
        [&] {
            QVERIFY(teams_->assignTask(team_, id, "dev1", "lead").ok());
            QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
            QVERIFY(QDir().mkpath(get(id).worktree));
            QVERIFY(write(get(id).worktree + "/file.txt", QByteArray(8192, 'x')));
            if (done)
                QVERIFY(teams_
                            ->moveTask(team_, id, state::done, "user",
                                       "Intentional fixture completion", {}, true)
                            .ok());
        }();
        return id;
    }
    // The reviewer accepts dev1's task in review at its head (ADR 0134).
    void accept(const QString& id) {
        finishReview(*teams_, "rev", "Verdict: no findings", true);
        QCOMPARE(get(id).state, state::ready);
    }
    // The pull request `url` of the task is merged at the accepted head into integration.
    void merged(const QString& id, const QString& url) {
        const Task& task = get(id);
        host_.pullRequests.insert(
            url, {.state = QStringLiteral("merged"),
                  .mergeCommit = evidence,
                  .error = {},
                  .headCommit = task.headCommit,
                  .headBranch = task.branch,
                  .baseBranch = taskScope(team(), task).integrationBranch,
                  .url = url,
                  .repositoryId = host_.completionRepository(team(), task).value_or(QString{})});
    }
    // dev1's task, reviewed and merged at its accepted head; its worktree is still on disk.
    QString mergedTask(const QString& title, const int number) {
        const QString id = taskWithWorktree(title, false);
        const QString url = QStringLiteral("https://github.com/o/r/pull/%1").arg(number);
        [&] {
            QVERIFY(teams_->updateTask(team_, id, {{"pull_request", url}}, "lead").ok());
            QVERIFY(teams_->moveTask(team_, id, state::inReview, "dev1").ok());
            accept(id);
            merged(id, url);
            teams_->checkPullRequests(team_);
            QCOMPARE(get(id).state, state::done);
        }();
        return id;
    }
    // The leader's team_task_cleanup: its answer once it is there, or {error}.
    std::shared_ptr<QJsonObject> askCleanup(const QStringList& ids,
                                            const QString& actor = QStringLiteral("lead")) {
        auto answer = std::make_shared<QJsonObject>();
        teams_->cleanupMerged(
            team_, ids, ids.isEmpty(), actor,
            [answer](const std::optional<TeamError>& error, const QJsonObject& cleanup) {
                *answer = error ? QJsonObject{{"error", error->code}} : cleanup;
            });
        return answer;
    }
    QJsonObject cleanMerged(const QStringList& ids = {}) {
        const auto answer = askCleanup(ids);
        (void)QTest::qWaitFor([&] { return !answer->isEmpty(); }, 10000);
        return *answer;
    }
    static QString reasonFor(const QJsonObject& cleanup, const QString& list, const QString& id,
                             const QString& key = QStringLiteral("reason")) {
        for (const QJsonValue& row : cleanup.value(list).toArray())
            if (row.toObject().value("task_id").toString() == id)
                return row.toObject().value(key).toString();
        return {};
    }
    QString recordState(const QString& id) {
        return get(id).mergedWorktreeCleanup.value("state").toString();
    }
    void restart() {
        teams_.reset();
        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), &host_);
        teams_->setQuietPeriod(60 * 60 * 1000);
        teams_->setPullRequestPeriod(60 * 60 * 1000, 0);
        teams_->load();
        for (int pass = 0; pass < 5; ++pass)
            QCoreApplication::processEvents();
    }
    const Team& team() { return *teams_->team(team_); }
    const Task& get(const QString& id) { return *team().task(id); }
    QJsonObject storage() {
        QJsonObject answer;
        teams_->storage(team_, [&](const std::optional<TeamError>& error, const QJsonObject& s) {
            answer = error ? QJsonObject{{"error", error->code}} : s;
        });
        return answer;
    }
    TeamResult remove(const QString& id, const QString& actor = QStringLiteral("user")) {
        TeamResult result{.error = TeamError{"unanswered", {}}, .teamId = team_};
        teams_->removeWorktree(team_, id, actor, [&](const TeamResult& r, const QString& n) {
            result = r;
            note_ = n;
        });
        return result;
    }
    // T-23: the background cleanup's answer, or the refusal as {error, message}.
    QJsonObject cleanup(const QStringList& ids, const QString& actor = QStringLiteral("user")) {
        QJsonObject answer{{"error", "unanswered"}};
        teams_->cleanupWorktrees(
            team_, ids, actor, [&](const std::optional<TeamError>& error, const QJsonObject& c) {
                answer =
                    error ? QJsonObject{{"error", error->code}, {"message", error->message}} : c;
            });
        return answer;
    }
    static QStringList tasksOf(const QJsonArray& rows, const QString& key = "task_id") {
        QStringList ids;
        for (const QJsonValue& row : rows)
            ids.append(row.toObject().value(key).toString());
        return ids;
    }
    static QString stateOf(const QJsonObject& cleanup, const QString& id) {
        for (const QJsonValue& row : cleanup.value("active").toArray())
            if (row.toObject().value("task_id").toString() == id)
                return row.toObject().value("state").toString();
        return {};
    }
    int historyOf(const QString& id, const QString& kind) {
        int count = 0;
        for (const HistoryEntry& entry : get(id).history)
            count += entry.kind == kind ? 1 : 0;
        return count;
    }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void init() {
        teams_.reset();
        journal_.reset();
        QFile::remove(directory_.filePath("journal.sqlite3"));
        QDir(directory_.filePath("wt")).removeRecursively();
        host_ = {};
        host_.worktreeRoot = directory_.filePath("wt") + "/";
        host_.repository = directory_.filePath("repo");
        for (const QString& id : {"lead", "dev1", "dev2"})
            host_.add(id);
        host_.add("rev", "claude");
        journal_ = std::make_unique<LocalJournal>(directory_.filePath("journal.sqlite3"));
        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), &host_);
        teams_->setQuietPeriod(60 * 60 * 1000);
        teams_->setPullRequestPeriod(60 * 60 * 1000, 0);
        teams_->load();
        Team made = standardTeam();
        made.repository = host_.repository;
        QVERIFY(QDir().mkpath(made.repository));
        team_ = teams_->create(made, "user").teamId;
        QVERIFY(team_ > 0);
    }

    // Criterion 1: two levels, each below its constant; unknown space warns of nothing.
    void theLevelsAreBelowTheirThresholds() {
        using namespace storage;
        QCOMPARE(warnBytes, 20LL * 1000 * 1000 * 1000);
        QCOMPARE(stopBytes, 12LL * 1000 * 1000 * 1000);
        QCOMPARE(level(std::nullopt), QString());
        QCOMPARE(level(warnBytes), QString());
        QCOMPARE(level(warnBytes - 1), QStringLiteral("low"));
        QCOMPARE(level(stopBytes), QStringLiteral("low"));
        QCOMPARE(level(stopBytes - 1), QStringLiteral("stop"));
        QCOMPARE(level(0), QStringLiteral("stop"));
    }

    // Criteria 1 and 2: the volume of the repository is measured, with each done task's
    // worktree that is still on disk; nothing is paused or removed.
    void storageNamesTheFreeSpaceAndTheDoneWorktrees() {
        const QString done = taskWithWorktree("Cart");
        const QString gone = taskWithWorktree("Gone");
        const QString open = taskWithWorktree("Search", false);
        QVERIFY(QDir(get(gone).worktree).removeRecursively());
        host_.storageFacts = {.freeBytes = 9'600'000'000LL,
                              .sizes = {{get(done).worktree, 4'200'000'000LL}}};
        const QJsonObject answer = storage();
        QCOMPARE(host_.storageAsks.size(), 1);
        QCOMPARE(host_.storageAsks.first().first, team().repository);
        QCOMPARE(host_.storageAsks.first().second, QStringList{get(done).worktree});
        QCOMPARE(answer.value("free_bytes").toInteger(), 9'600'000'000LL);
        QCOMPARE(answer.value("level").toString(), QStringLiteral("stop"));
        QCOMPARE(answer.value("warn_bytes").toInteger(), storage::warnBytes);
        QCOMPARE(answer.value("stop_bytes").toInteger(), storage::stopBytes);
        const QJsonArray worktrees = answer.value("worktrees").toArray();
        QCOMPARE(worktrees.size(), 1);
        const QJsonObject entry = worktrees.first().toObject();
        QCOMPARE(entry.value("task_id").toString(), done);
        QCOMPARE(entry.value("title").toString(), QStringLiteral("Cart"));
        QCOMPARE(entry.value("path").toString(), get(done).worktree);
        QCOMPARE(entry.value("size_bytes").toInteger(), 4'200'000'000LL);
        QVERIFY(host_.removals.isEmpty());
        QVERIFY(QFileInfo(get(open).worktree).isDir());

        // Read again, the free space is asked and no worktree is walked: its size is kept.
        host_.storageFacts = {.freeBytes = 25'000'000'000LL, .sizes = {}};
        const QJsonObject again = storage();
        QCOMPARE(host_.storageAsks.size(), 2);
        QVERIFY(host_.storageAsks.last().second.isEmpty());
        QCOMPARE(again.value("free_bytes").toInteger(), 25'000'000'000LL);
        QCOMPARE(again.value("level").toString(), QString());
        QCOMPARE(
            again.value("worktrees").toArray().first().toObject().value("size_bytes").toInteger(),
            4'200'000'000LL);

        host_.storageFacts = {};
        QVERIFY(storage().value("free_bytes").isNull());
        QCOMPARE(storage().value("level").toString(), QString());
    }

    // Criterion 3: each refusal says why in words and changes nothing.
    void aRefusedRemovalChangesNothing() {
        const QString done = taskWithWorktree("Cart");
        const QString open = taskWithWorktree("Search", false);
        const QString path = get(done).worktree;
        const qint64 revision = team().revision;

        TeamResult refused = remove(open);
        QCOMPARE(refused.error->code, QStringLiteral("worktree_not_removed"));
        QVERIFY(refused.error->message.contains("not done"));

        host_.runningIn.insert(path, QStringLiteral("“Dev 1” waits for your approval"));
        refused = remove(done);
        QCOMPARE(refused.error->code, QStringLiteral("worktree_not_removed"));
        QVERIFY2(refused.error->message.startsWith("“Dev 1” waits for your approval in "),
                 qPrintable(refused.error->message));
        host_.runningIn.clear();

        QCOMPARE(remove("T-99").error->code, QStringLiteral("task_not_found"));
        QVERIFY(host_.removals.isEmpty());
        QCOMPARE(team().revision, revision);
        QCOMPARE(get(done).worktree, path);
        QVERIFY(QFileInfo(path).isDir());
        QCOMPARE(historyOf(done, "worktree_removed"), 0);
    }

    // Criterion 3: the main checkout is never offered nor removed, by whatever path it is named.
    void theMainCheckoutIsRefused() {
        FAIFOCODE_SKIP_ON_WINDOWS("the fixture links the worktree to the main checkout with "
                                  "QFile::link, which makes a .lnk "
                                  "shortcut on Windows, not a symbolic link");
        QString id;
        (void)teams_->createTask(team_, {.title = "Cart", .lane = "Web"}, "lead", &id);
        QVERIFY(teams_->assignTask(team_, id, "dev1", "lead").ok());
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        QVERIFY(QDir().mkpath(directory_.filePath("wt")));
        QVERIFY(QFile::link(team().repository, get(id).worktree));
        QVERIFY(teams_
                    ->moveTask(team_, id, state::done, "user", "Intentional fixture completion", {},
                               true)
                    .ok());
        QVERIFY(QFileInfo(get(id).worktree).isDir());
        QVERIFY(storage().value("worktrees").toArray().isEmpty());
        const TeamResult refused = remove(id);
        QCOMPARE(refused.error->code, QStringLiteral("worktree_not_removed"));
        QVERIFY(refused.error->message.contains("main checkout"));
        QVERIFY(host_.removals.isEmpty());
        QVERIFY(QFileInfo(team().repository).isDir());
    }

    // Criterion 5: an agent, even the leader, is refused by the coordinator as well.
    void anAgentActorIsRefused() {
        const QString done = taskWithWorktree("Cart");
        for (const QString& actor : {"lead", "dev1", "rev"}) {
            const TeamResult refused = remove(done, actor);
            QCOMPARE(refused.error->code, QStringLiteral("role_forbidden"));
        }
        QVERIFY(host_.removals.isEmpty());
        QVERIFY(QFileInfo(get(done).worktree).isDir());
    }

    // Criterion 4: a failure is shown in words and the task keeps its worktree entry.
    void aFailedRemovalKeepsTheWorktreeEntry() {
        const QString done = taskWithWorktree("Cart");
        const QString path = get(done).worktree;
        host_.removalError = QStringLiteral("git worktree remove failed: locked");
        const TeamResult failed = remove(done);
        QCOMPARE(failed.error->code, QStringLiteral("worktree_not_removed"));
        QCOMPARE(failed.error->message, host_.removalError);
        QCOMPARE(host_.removals.size(), 1);
        QCOMPARE(host_.removals.first(), std::pair(team().repository, path));
        QCOMPARE(get(done).worktree, path);
        QCOMPARE(historyOf(done, "worktree_removed"), 0);
    }

    // Criterion 4: a removal clears the entry, says so in the history and is not run twice.
    void aConfirmedRemovalClearsTheEntry() {
        const QString done = taskWithWorktree("Cart");
        const QString path = get(done).worktree;
        host_.holdAnswers = true;
        TeamResult first{.error = TeamError{"unanswered", {}}, .teamId = team_};
        teams_->removeWorktree(team_, done, "user",
                               [&](const TeamResult& r, const QString&) { first = r; });
        QCOMPARE(first.error->code, QStringLiteral("unanswered"));
        const TeamResult again = remove(done);
        QVERIFY2(again.error && again.error->message.contains("being removed"),
                 qPrintable(again.error ? again.error->message : QString()));
        host_.answer();
        QVERIFY(first.ok());
        QCOMPARE(host_.removals.size(), 1);
        QVERIFY(get(done).worktree.isEmpty());
        QCOMPARE(get(done).state, state::done);
        QCOMPARE(historyOf(done, "worktree_removed"), 1);
        QVERIFY(!QFileInfo(path).exists());
        QVERIFY(storage().value("worktrees").toArray().isEmpty());
        // Nobody was in the folder, so no conversation moved.
        QCOMPARE(host_.pointed.value("dev1"), path);
    }

    // Review finding: an idle conversation still in the folder, as the developer of the last
    // task is, goes on in the main checkout; one that cannot be moved is named in words, in the
    // answer and in the history, and never said to work in the main checkout.
    void conversationsInTheWorktreeAreMovedOrNamed() {
        const QString done = taskWithWorktree("Cart");
        const QString path = get(done).worktree;
        host_.inFolder.insert(path, {QStringLiteral("dev1"), QStringLiteral("dev2")});
        host_.pointErrors.insert("dev2", QStringLiteral("Wait for startup to finish."));
        QVERIFY(remove(done).ok());
        QVERIFY(get(done).worktree.isEmpty());
        QCOMPARE(host_.pointed.value("dev1"), team().repository);
        QVERIFY(host_.pointed.value("dev2") != team().repository);
        QVERIFY2(note_.startsWith("“dev2” (Wait for startup to finish.) could not be moved"),
                 qPrintable(note_));
        QString text;
        for (const HistoryEntry& entry : get(done).history)
            if (entry.kind == "worktree_removed")
                text = entry.text;
        QVERIFY2(text.contains("“dev1” now works in the main checkout."), qPrintable(text));
        QVERIFY(!text.contains("“dev2” now works"));
        QVERIFY(text.contains(note_));
    }

    // T-23 criterion 2: a cleanup answers at once, holds each worktree as queued or removing,
    // removes them one after another and ends with a summary that names what it freed.
    void aCleanupAnswersAtOnceAndRemovesOneAfterAnother() {
        const QString first = taskWithWorktree("Cart");
        const QString second = taskWithWorktree("Search");
        const QString third = taskWithWorktree("Pay");
        host_.storageFacts = {.freeBytes = 50'000'000'000LL,
                              .sizes = {{get(first).worktree, 3'000'000'000LL},
                                        {get(second).worktree, 2'000'000'000LL},
                                        {get(third).worktree, 1'000'000'000LL}}};
        (void)storage();
        QSignalSpy changed(teams_.get(), &TeamCoordinator::storageChanged);
        host_.holdAnswers = true;

        const QJsonObject started = cleanup({first, second, third});
        // Answered before any removal ended: the first is being removed, the rest wait.
        QVERIFY2(!started.contains("error"), qPrintable(started.value("error").toString()));
        QCOMPARE(stateOf(started, first), QStringLiteral("removing"));
        QCOMPARE(stateOf(started, second), QStringLiteral("queued"));
        QCOMPARE(stateOf(started, third), QStringLiteral("queued"));
        QVERIFY(started.value("last").isNull());
        QCOMPARE(host_.removals.size(), 1);
        QVERIFY(!changed.isEmpty());
        // The rows of the team page read it from storage.
        const QJsonObject held = storage();
        QCOMPARE(held.value("cleanup").toObject().value("run"), started.value("run"));
        QStringList marks;
        for (const QJsonValue& row : held.value("worktrees").toArray())
            marks.append(row.toObject().value("task_id").toString() + "=" +
                         row.toObject().value("removal").toString());
        QCOMPARE(marks, (QStringList{first + "=removing", second + "=queued", third + "=queued"}));

        // Asked again while it runs, a worktree already in it is not queued twice.
        const QJsonObject again = cleanup({second, third});
        QCOMPARE(again.value("run"), started.value("run"));
        QCOMPARE(again.value("active").toArray().size(), 3);

        QVERIFY(teams_->removalsOpen());
        host_.answer();
        QCOMPARE(host_.removals.size(), 2);
        QCOMPARE(host_.removals.last().second, get(second).worktree);
        QVERIFY(teams_->removalsOpen());
        QVERIFY(get(first).worktree.isEmpty());
        QCOMPARE(stateOf(teams_->cleanupJson(team_), second), QStringLiteral("removing"));
        host_.answer();
        host_.answer();
        QCOMPARE(host_.removals.size(), 3);
        QVERIFY(!teams_->removalsOpen());
        const QJsonObject done = teams_->cleanupJson(team_);
        QVERIFY(done.value("active").toArray().isEmpty());
        const QJsonObject last = done.value("last").toObject();
        QCOMPARE(last.value("run"), started.value("run"));
        QCOMPARE(tasksOf(last.value("removed").toArray()), (QStringList{first, second, third}));
        QVERIFY(last.value("kept").toArray().isEmpty());
        QCOMPARE(last.value("freed_bytes").toInteger(), 6'000'000'000LL);
        QVERIFY(last.value("freed_exact").toBool());
        QVERIFY(!last.value("finished_at").toString().isEmpty());
        for (const QString& id : {first, second, third})
            QVERIFY(get(id).worktree.isEmpty());
        QVERIFY(storage().value("worktrees").toArray().isEmpty());
        // A new run replaces the summary: nothing of the old one is in it.
        const QString next = taskWithWorktree("Docs");
        host_.holdAnswers = true;
        const QJsonObject second_run = cleanup({next});
        QVERIFY(second_run.value("run").toInteger() > started.value("run").toInteger());
        QVERIFY(second_run.value("last").isNull());
        host_.answer();
    }

    // T-23 criterion 1: a worktree a check refuses is kept with its reason, a conversation
    // that began in a queued one's folder is respected at its turn, and the others go on.
    void aCleanupKeepsTheWorktreesItMustNotRemove() {
        const QString removable = taskWithWorktree("Cart");
        const QString failing = taskWithWorktree("Search");
        const QString later = taskWithWorktree("Pay");
        const QString open = taskWithWorktree("Docs", false);
        host_.holdAnswers = true;
        const QJsonObject started = cleanup({removable, failing, later, open, "T-99"});
        QCOMPARE(stateOf(started, removable), QStringLiteral("removing"));
        QCOMPARE(stateOf(started, failing), QStringLiteral("queued"));
        // The open task and the unknown id are refused now, without waiting for a turn.
        QCOMPARE(stateOf(started, open), QString());
        QCOMPARE(host_.removals.size(), 1);
        // A conversation starts in the third folder, and git refuses the second (the host
        // reads its error when it is asked, which is when the first one ends).
        host_.runningIn.insert(get(later).worktree, QStringLiteral("“dev1” is running a turn"));
        host_.removalError =
            QStringLiteral("The worktree has uncommitted or untracked changes (2 files).");
        host_.answer();
        host_.answer();
        const QJsonObject last = teams_->cleanupJson(team_).value("last").toObject();
        QCOMPARE(tasksOf(last.value("removed").toArray()), QStringList{removable});
        QMap<QString, QString> kept;
        for (const QJsonValue& row : last.value("kept").toArray())
            kept.insert(row.toObject().value("task_id").toString(),
                        row.toObject().value("reason").toString());
        QStringList expected{failing, later, open, "T-99"};
        expected.sort();
        QCOMPARE(kept.keys(), expected);
        QVERIFY2(kept.value(failing).contains("uncommitted or untracked"),
                 qPrintable(kept.value(failing)));
        QVERIFY2(kept.value(later).contains("running a turn"), qPrintable(kept.value(later)));
        QVERIFY2(kept.value(open).contains("not done"), qPrintable(kept.value(open)));
        QVERIFY2(kept.value("T-99").contains("no task"), qPrintable(kept.value("T-99")));
        // Only the clean one was asked of the host, and never anything but a worktree.
        QCOMPARE(host_.removals.size(), 2);
        QVERIFY(QFileInfo(get(failing).worktree).isDir());
        QVERIFY(QFileInfo(get(later).worktree).isDir());
        QVERIFY(QFileInfo(get(open).worktree).isDir());
        QVERIFY(teams_->cleanupJson(team_).value("active").toArray().isEmpty());
    }

    // T-23: nothing to wait for when every one is refused; a bad request changes nothing.
    void aCleanupThatIsRefusedWhollyEndsAtOnce() {
        const QString open = taskWithWorktree("Docs", false);
        const QJsonObject answer = cleanup({open});
        QVERIFY(!answer.contains("error"));
        QVERIFY(answer.value("active").toArray().isEmpty());
        const QJsonObject last = answer.value("last").toObject();
        QVERIFY(last.value("removed").toArray().isEmpty());
        QCOMPARE(last.value("kept").toArray().size(), 1);
        QVERIFY(host_.removals.isEmpty());

        QCOMPARE(cleanup({}).value("error").toString(), QStringLiteral("invalid_payload"));
        QCOMPARE(cleanup({"", "  "}).value("error").toString(), QStringLiteral("invalid_payload"));
        QCOMPARE(cleanup({open}, "dev1").value("error").toString(),
                 QStringLiteral("role_forbidden"));
        QStringList many;
        for (int index = 0; index < 201; ++index)
            many.append(QStringLiteral("T-%1").arg(index));
        QCOMPARE(cleanup(many).value("error").toString(), QStringLiteral("invalid_payload"));
        QVERIFY(host_.removals.isEmpty());
        QJsonObject gone;
        teams_->cleanupWorktrees(999, {open}, "user",
                                 [&](const std::optional<TeamError>& error, const QJsonObject&) {
                                     gone = QJsonObject{{"error", error ? error->code : ""}};
                                 });
        QCOMPARE(gone.value("error").toString(), QStringLiteral("team_not_found"));
    }

    // T-23: the daemon keeps no state across a restart: a new coordinator has no run, and so no
    // row that stays "being removed".
    void aRestartedDaemonHasNoCleanupRunning() {
        const QString first = taskWithWorktree("Cart");
        const QString second = taskWithWorktree("Search");
        host_.holdAnswers = true;
        const QJsonObject started = cleanup({first, second});
        QVERIFY(!started.value("active").toArray().isEmpty());
        host_.held.clear();
        teams_.reset();
        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), &host_);
        teams_->setQuietPeriod(60 * 60 * 1000);
        teams_->setPullRequestPeriod(60 * 60 * 1000, 0);
        teams_->load();
        const QJsonObject after = teams_->cleanupJson(team_);
        QVERIFY(after.value("active").toArray().isEmpty());
        QVERIFY(after.value("last").isNull());
        QVERIFY(storage().value("worktrees").toArray().size() == 2);
        for (const QJsonValue& row : storage().value("worktrees").toArray())
            QVERIFY(!row.toObject().contains("removal"));
        // A run after the restart is numbered above the one before it, so a desktop that
        // dismissed the old summary still shows the new one. The manual cleanup counter
        // resets to the wall clock after restart, so allow the next millisecond to begin.
        QTRY_VERIFY(QDateTime::currentMSecsSinceEpoch() > started.value("run").toInteger());
        host_.holdAnswers = false;
        const QJsonObject next = cleanup({first});
        QVERIFY(next.value("run").toInteger() > started.value("run").toInteger());
    }

    // Review finding: a conversation that waits for an answer or an approval counts as running.
    void aWaitingConversationCountsAsRunning() {
        using storage::busy;
        QCOMPARE(busy("idle", true, false), QString());
        QCOMPARE(busy("running", false, false), QStringLiteral("is running a turn"));
        QCOMPARE(busy("waiting_for_input", false, false), QStringLiteral("waits for your answer"));
        QCOMPARE(busy("waiting_for_input", true, false), QStringLiteral("waits for your answer"));
        QCOMPARE(busy("idle", true, true), QStringLiteral("waits for your approval"));
        QCOMPARE(busy("running", false, true), QStringLiteral("waits for your approval"));
    }

    // Criteria 3 and 4 against git: the checks, then remove without force and prune.
    void gitRemovesOnlyACleanPushedWorktree() {
        QTemporaryDir root;
        const QString remote = root.filePath("remote.git");
        const QString main = root.filePath("main");
        const QString worktree = root.filePath("main-task");
        QVERIFY(git(root.path(), {"init", "--bare", remote}) != "<failed>");
        QVERIFY(git(root.path(), {"clone", remote, main}) != "<failed>");
        QVERIFY(write(main + "/a.txt", "a\n"));
        QVERIFY(write(main + "/.gitignore", "ignored.txt\n"));
        QVERIFY(git(main, {"add", "a.txt", ".gitignore"}) != "<failed>");
        QVERIFY(git(main, {"commit", "-m", "a"}) != "<failed>");
        QVERIFY(git(main, {"push", "origin", "HEAD:main"}) != "<failed>");
        QVERIFY(git(main, {"worktree", "add", "-b", "team/1/T-1", worktree}) != "<failed>");

        QVERIFY(team_git::removeWorktree(main, main).contains("main checkout"));

        QVERIFY(write(worktree + "/a.txt", "dirty\n"));
        QVERIFY(team_git::removeWorktree(main, worktree).contains("uncommitted"));
        QVERIFY(git(worktree, {"restore", "a.txt"}) != "<failed>");

        // Repository removal keeps a checkout with ignored files; the team's own cleanup
        // removes them with it (checked at the end).
        QVERIFY(write(worktree + "/ignored.txt", "build output\n"));
        const QString checkout = QFileInfo(worktree).canonicalFilePath();
        const auto refusals = [&] {
            // One with a reason already keeps it; the others are checked together.
            QList<team_git::Checkout> checkouts{
                {main, {}, "Main checkout."}, {checkout, {}, {}}, {checkout + "-missing", {}, {}}};
            team_git::checkWorktreeRemovals(checkouts);
            QStringList reasons;
            for (const auto& each : checkouts)
                reasons.append(each.keepReason);
            return reasons;
        };
        auto reasons = refusals();
        QCOMPARE(reasons.at(0), QString("Main checkout."));
        QVERIFY2(reasons.at(1).contains("ignored files"), qPrintable(reasons.at(1)));
        QVERIFY2(reasons.at(2).contains("missing"), qPrintable(reasons.at(2)));

        QVERIFY(git(worktree, {"update-index", "--assume-unchanged", "a.txt"}) != "<failed>");
        QVERIFY(write(worktree + "/a.txt", "keep despite the index flag\n"));
        QVERIFY(team_git::removeWorktree(main, worktree).contains("excludes files"));
        QVERIFY(git(worktree, {"update-index", "--no-assume-unchanged", "a.txt"}) != "<failed>");
        QVERIFY(git(worktree, {"restore", "a.txt"}) != "<failed>");

        QVERIFY(write(worktree + "/new.txt", "untracked\n"));
        QString refused = team_git::removeWorktree(main, worktree);
        QVERIFY2(refused.contains("uncommitted or untracked changes (1 file)"),
                 qPrintable(refused));
        QVERIFY(QFileInfo(worktree + "/new.txt").exists());

        QVERIFY(git(worktree, {"add", "new.txt"}) != "<failed>");
        QVERIFY(git(worktree, {"commit", "-m", "new"}) != "<failed>");
        refused = team_git::removeWorktree(main, worktree);
        QVERIFY2(refused.contains("1 commit on no remote branch"), qPrintable(refused));
        QVERIFY(QFileInfo(worktree).isDir());

        QVERIFY(git(worktree, {"push", "origin", "team/1/T-1"}) != "<failed>");
#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
        const QString nested = QDir(worktree).filePath("nested");
        QVERIFY(QDir().mkpath(nested));
        QProcess active;
        active.setWorkingDirectory(nested);
        active.start("sleep", {"30"});
        QVERIFY(active.waitForStarted());
        const qint64 holderPid = active.processId();
        refused = team_git::removeWorktree(main, worktree);
        QVERIFY(QFile::remove(worktree + "/ignored.txt"));
        reasons = refusals();
        QVERIFY(write(worktree + "/ignored.txt", "build output\n"));
        active.kill();
        QVERIFY(active.waitForFinished());
        QVERIFY2(refused.contains("working directory"), qPrintable(refused));
        QVERIFY2(reasons.at(1).contains("working directory"), qPrintable(reasons.at(1)));
        const QString holder = QString("sleep (PID %1)").arg(holderPid);
        QVERIFY2(refused.contains(holder), qPrintable(refused));
        QVERIFY2(reasons.at(1).contains(holder), qPrintable(reasons.at(1)));
        QVERIFY(QDir(nested).exists());
#endif
        QVERIFY(git(main, {"worktree", "lock", worktree}) != "<failed>");
        refused = team_git::removeWorktree(main, worktree);
        QVERIFY2(refused.startsWith("git worktree remove failed"), qPrintable(refused));
        QVERIFY(QFileInfo(worktree).isDir());

        QVERIFY(git(main, {"worktree", "unlock", worktree}) != "<failed>");
        QVERIFY(team_git::sizeOnDisk(worktree) > 0);
        QCOMPARE(team_git::removeWorktree(main, worktree), QString());
        QVERIFY(!QFileInfo(worktree).exists());
        QVERIFY(!git(main, {"worktree", "list"}).contains("main-task"));
        // The branch and its commits stay.
        QVERIFY(git(main, {"rev-parse", "--verify", "team/1/T-1"}) != "<failed>");
    }

    void aVerifiedSquashKeepsTheSourceRefAndRejectsAnAdvancedHead() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString remote = root.filePath("remote.git");
        const QString main = root.filePath("main");
        const QString worktree = root.filePath("squashed");
        QVERIFY(git(root.path(), {"init", "--bare", remote}) != "<failed>");
        QVERIFY(git(root.path(), {"clone", remote, main}) != "<failed>");
        QVERIFY(git(main, {"commit", "--allow-empty", "-m", "base"}) != "<failed>");
        QVERIFY(git(main, {"push", "origin", "HEAD:main"}) != "<failed>");
        QVERIFY(git(main, {"worktree", "add", "-b", "topic", worktree}) != "<failed>");
        QVERIFY(write(worktree + "/source.txt", "merged content\n"));
        QVERIFY(git(worktree, {"add", "source.txt"}) != "<failed>");
        QVERIFY(git(worktree, {"commit", "-m", "source"}) != "<failed>");
        const auto head = git(worktree, {"rev-parse", "HEAD"});
        const auto identity = faifocode::git::linkedWorktreeIdentity(worktree);
        QVERIFY(!identity.isEmpty());
        QVERIFY(git(worktree, {"push", "origin", "topic"}) != "<failed>");
        QVERIFY(git(main, {"merge", "--squash", "topic"}) != "<failed>");
        QVERIFY(git(main, {"commit", "-m", "squash topic"}) != "<failed>");
        QVERIFY(git(main, {"push", "origin", "main"}) != "<failed>");
        QVERIFY(git(main, {"push", "origin", "--delete", "topic"}) != "<failed>");
        QVERIFY(git(main, {"fetch", "--prune", "origin"}) != "<failed>");
        QVERIFY(team_git::removeWorktree(main, worktree).contains("no remote branch"));

        QVERIFY(git(worktree, {"commit", "--allow-empty", "-m", "later commit"}) != "<failed>");
        const auto later = git(worktree, {"rev-parse", "HEAD"});
        QVERIFY(team_git::removeWorktree(main, worktree, identity, {"topic", head})
                    .contains("verified merged source head"));
        QCOMPARE(git(worktree, {"rev-parse", "HEAD"}), later);
        QVERIFY(git(worktree, {"reset", "--hard", head}) != "<failed>");
        QCOMPARE(team_git::removeWorktree(main, worktree, identity, {"topic", head}), QString{});
        QVERIFY(!QFileInfo(worktree).exists());
        QCOMPARE(git(main, {"rev-parse", "refs/heads/topic"}), head);
    }

    void verifiedRemovalRechecksBeforeGitDispatch_data() {
        QTest::addColumn<QString>("event");
        QTest::newRow("late-process") << "process";
        QTest::newRow("late-origin") << "origin";
        QTest::newRow("late-detached-head") << "head";
        QTest::newRow("origin-after-registration-read") << "registration-origin";
        QTest::newRow("empty-include-origin-after-registration-read") << "registration-include";
        QTest::newRow("stable-empty-include-origin") << "stable-include";
        QTest::newRow("unverified-conditional-include") << "conditional-include";
        QTest::newRow("detached-head-after-registration-read") << "registration-head";
        QTest::newRow("late-branch-head") << "branch-head";
        QTest::newRow("origin-timeout") << "origin-timeout";
        QTest::newRow("branch-timeout") << "timeout";
        QTest::newRow("legacy-git-missing-system-config") << "legacy-clean";
        QTest::newRow("legacy-git-present-system-config") << "legacy-present-system";
        QTest::newRow("legacy-git-unverifiable-system-config") << "legacy-empty-system";
        QTest::newRow("legacy-git-empty-include-origin-after-registration-read")
            << "legacy-registration-include";
        QTest::newRow("legacy-git-system-origin-after-registration-read")
            << "legacy-registration-system";
        QTest::newRow("legacy-git-xdg-origin-after-registration-read") << "legacy-registration-xdg";
    }

    void verifiedRemovalRechecksBeforeGitDispatch() {
        QFETCH(QString, event);
        FAIFOCODE_SKIP_ON_WINDOWS("The Git fixture uses a POSIX shell.");
        const bool legacyGit = event.startsWith("legacy-");
        if (legacyGit)
            event.remove(0, 7);
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto main = root.filePath("repo");
        const auto checkout = root.filePath("worktree");
        QVERIFY(git(root.path(), {"init", main}) != "<failed>");
        QVERIFY(git(main, {"commit", "--allow-empty", "-m", "base"}) != "<failed>");
        QVERIFY(git(main, {"remote", "add", "origin", "https://github.com/o/r.git"}) != "<failed>");
        const auto includeFile = QDir(main).filePath(".git/late-origin.inc");
        const auto systemConfig = root.filePath("system/gitconfig");
        const auto xdgConfig = root.filePath("xdg/git/config");
        QVERIFY(QDir().mkpath(QFileInfo(systemConfig).absolutePath()));
        QVERIFY(QDir().mkpath(QFileInfo(xdgConfig).absolutePath()));
        if (event == "empty-system")
            QVERIFY(write(systemConfig, ""));
        if (event == "present-system")
            QVERIFY(write(systemConfig, "[user]\n\tname = Test\n"));
        if (event.endsWith("-include")) {
            QVERIFY(write(includeFile, ""));
            const QString key = event == "conditional-include"
                                    ? QStringLiteral("includeIf.onbranch:main.path")
                                    : QStringLiteral("include.path");
            QVERIFY(git(main, {"config", "--add", key, "late-origin.inc"}) != "<failed>");
            QCOMPARE(git(main, {"remote", "get-url", "origin"}), "https://github.com/o/r.git");
        }
        QVERIFY(git(main, {"worktree", "add", "-b", "topic", checkout}) != "<failed>");
        const auto head = git(checkout, {"rev-parse", "HEAD"});
        const auto unpublished =
            git(main, {"commit-tree", "HEAD^{tree}", "-p", head, "-m", "unpublished"});
        QVERIFY(unpublished != head && unpublished != "<failed>");
        const auto identity = faifocode::git::linkedWorktreeIdentity(checkout);
        QVERIFY(!identity.isEmpty());
        const auto realGit = QStandardPaths::findExecutable("git");
        QVERIFY(!realGit.isEmpty());
        const auto wrapper = root.filePath("git");
        QVERIFY(write(wrapper, R"SH(#!/bin/sh
if test -n "$FAIFO_TEST_LEGACY_GIT"; then
  export GIT_CONFIG_SYSTEM="$FAIFO_TEST_SYSTEM_CONFIG"
  case " $* " in
    *" var GIT_CONFIG_SYSTEM "*|*" var GIT_CONFIG_GLOBAL "*) exit 129 ;;
  esac
fi
case " $* " in
  *" remote get-url origin "*)
    case "$FAIFO_TEST_GIT_EVENT" in
      head) "$FAIFO_TEST_REAL_GIT" -C "$FAIFO_TEST_CHECKOUT" checkout -q --detach "$FAIFO_TEST_HEAD" || exit 1 ;;
      origin-timeout) exec sleep 30 ;;
    esac
    ;;
  *" symbolic-ref HEAD "*)
    case "$FAIFO_TEST_GIT_EVENT" in
      process)
        touch "$FAIFO_TEST_GIT_GATE"
        while test ! -f "$FAIFO_TEST_GIT_GATE.ready"; do sleep .02; done
        ;;
      origin) "$FAIFO_TEST_REAL_GIT" remote set-url origin https://github.com/o/other.git || exit 1 ;;
      timeout) exec sleep 30 ;;
      branch-head)
        "$FAIFO_TEST_REAL_GIT" "$@" || exit 1
        exec "$FAIFO_TEST_REAL_GIT" update-ref refs/heads/topic "$FAIFO_TEST_HEAD"
        ;;
      registration-*) touch "$FAIFO_TEST_GIT_GATE" || exit 1 ;;
    esac
    ;;
  *" worktree list --porcelain -z "*)
    if test -f "$FAIFO_TEST_GIT_GATE"; then
      "$FAIFO_TEST_REAL_GIT" "$@" || exit 1
      case "$FAIFO_TEST_GIT_EVENT" in
        registration-origin)
          exec "$FAIFO_TEST_REAL_GIT" remote set-url origin https://github.com/o/other.git
          ;;
        registration-include)
          exec "$FAIFO_TEST_REAL_GIT" config --file "$FAIFO_TEST_INCLUDE" \
            url.https://github.com/o/other.git.insteadOf https://github.com/o/r.git
          ;;
        registration-system|registration-xdg)
          config="$FAIFO_TEST_SYSTEM_CONFIG"
          if test "$FAIFO_TEST_GIT_EVENT" = registration-xdg; then
            config="$XDG_CONFIG_HOME/git/config"
          fi
          exec "$FAIFO_TEST_REAL_GIT" config --file "$config" \
            url.https://github.com/o/other.git.insteadOf https://github.com/o/r.git
          ;;
        registration-head)
          exec "$FAIFO_TEST_REAL_GIT" -C "$FAIFO_TEST_CHECKOUT" checkout -q --detach "$FAIFO_TEST_HEAD"
          ;;
      esac
    fi
    ;;
esac
exec "$FAIFO_TEST_REAL_GIT" "$@"
)SH"));
        QVERIFY(QFile::setPermissions(wrapper, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                                   QFileDevice::ExeOwner));
        const auto gate = root.filePath("gate");
        QProcess worker;
        if (event == "process") {
            worker.start("/bin/sh", {"-c", R"SH(
while test ! -f "$1"; do sleep .02; done
cd "$2" || exit 1
touch "$1.ready"
exec sleep 60
)SH",
                                     "worker", gate, checkout});
            QVERIFY(worker.waitForStarted());
        }
        const auto stopWorker = qScopeGuard([&worker] {
            if (worker.state() != QProcess::NotRunning) {
                worker.kill();
                worker.waitForFinished();
            }
        });
        const auto path = qgetenv("PATH");
        const auto xdg = qgetenv("XDG_CONFIG_HOME");
        const auto resetEnv = qScopeGuard([&] {
            qputenv("PATH", path);
            if (xdg.isNull())
                qunsetenv("XDG_CONFIG_HOME");
            else
                qputenv("XDG_CONFIG_HOME", xdg);
            qunsetenv("FAIFO_TEST_LEGACY_GIT");
            qunsetenv("FAIFO_TEST_SYSTEM_CONFIG");
            qunsetenv("FAIFO_TEST_GIT_EVENT");
            qunsetenv("FAIFO_TEST_REAL_GIT");
            qunsetenv("FAIFO_TEST_GIT_GATE");
            qunsetenv("FAIFO_TEST_CHECKOUT");
            qunsetenv("FAIFO_TEST_HEAD");
            qunsetenv("FAIFO_TEST_INCLUDE");
        });
        qputenv("PATH", QFile::encodeName(root.path()) + ':' + path);
        if (legacyGit) {
            qputenv("FAIFO_TEST_LEGACY_GIT", "1");
            qputenv("FAIFO_TEST_SYSTEM_CONFIG", QFile::encodeName(systemConfig));
            qputenv("XDG_CONFIG_HOME", QFile::encodeName(root.filePath("xdg")));
        }
        qputenv("FAIFO_TEST_GIT_EVENT", event.toUtf8());
        qputenv("FAIFO_TEST_REAL_GIT", QFile::encodeName(realGit));
        qputenv("FAIFO_TEST_GIT_GATE", QFile::encodeName(gate));
        qputenv("FAIFO_TEST_CHECKOUT", QFile::encodeName(checkout));
        qputenv("FAIFO_TEST_HEAD", unpublished.toUtf8());
        qputenv("FAIFO_TEST_INCLUDE", QFile::encodeName(includeFile));
        const auto refusal = team_git::removeWorktree(
            main, checkout, identity, {"topic", head, [](const QString& url) {
                                           return url == "https://github.com/o/r.git";
                                       }});
        if (event == "stable-include" || event == "clean" || event == "present-system") {
            QCOMPARE(refusal, QString{});
            QVERIFY(!QFileInfo(checkout).exists());
            return;
        }
        if (event == "conditional-include") {
            QVERIFY2(refusal.contains("conditional Git include"), qPrintable(refusal));
        } else if (event == "empty-system") {
            QVERIFY2(refusal.contains("origin files could not be read"), qPrintable(refusal));
        } else if (event == "registration-include" || event == "registration-system" ||
                   event == "registration-xdg") {
            QCOMPARE(git(main, {"remote", "get-url", "origin"}), "https://github.com/o/other.git");
            QVERIFY2(QFileInfo(checkout).isDir(), "The changed include must keep the checkout.");
            QVERIFY2(refusal.contains("origin changed"), qPrintable(refusal));
        } else if (event == "process")
            QVERIFY2(refusal.contains("using this worktree"), qPrintable(refusal));
        else if (event == "origin" || event == "registration-origin")
            QVERIFY2(refusal.contains("origin changed"), qPrintable(refusal));
        else if (event == "head" || event == "registration-head") {
            QVERIFY2(refusal.contains("verified merged source head"), qPrintable(refusal));
            QCOMPARE(git(checkout, {"rev-parse", "HEAD"}), unpublished);
            QCOMPARE(git(main, {"rev-parse", "refs/heads/topic"}), head);
            const auto unreachable = git(main, {"fsck", "--no-reflogs", "--unreachable"});
            QVERIFY(unreachable != "<failed>");
            QVERIFY(!unreachable.contains("unreachable commit " + unpublished));
        } else if (event == "branch-head") {
            QVERIFY2(refusal.contains("verified merged source head"), qPrintable(refusal));
            QCOMPARE(git(checkout, {"rev-parse", "HEAD"}), unpublished);
        } else if (event == "origin-timeout")
            QVERIFY2(refusal.contains("origin could not be read") && refusal.contains("in time"),
                     qPrintable(refusal));
        else
            QVERIFY2(refusal.contains("branch could not be read") && refusal.contains("in time"),
                     qPrintable(refusal));
        QVERIFY(QFileInfo(checkout).isDir());
    }

    void aMissingVerifiedCheckoutReconcilesOnlyItsRegistration() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString main = root.filePath("repo");
        const QString worktree = root.filePath("task");
        const QString unrelated = root.filePath("unrelated");
        QVERIFY(git(root.path(), {"init", main}) != "<failed>");
        QVERIFY(git(main, {"commit", "--allow-empty", "-m", "base"}) != "<failed>");
        const auto head = git(main, {"rev-parse", "HEAD"});
        QVERIFY(git(main, {"worktree", "add", "-b", "topic", worktree}) != "<failed>");
        QVERIFY(git(main, {"worktree", "add", "-b", "other", unrelated}) != "<failed>");
        const auto identity = faifocode::git::linkedWorktreeIdentity(worktree);
        QVERIFY(!identity.isEmpty());
        QVERIFY(QDir(worktree).removeRecursively());
        QVERIFY(QDir(unrelated).removeRecursively());
        const auto path = QFileInfo(root.path()).canonicalFilePath() + "/task";
#ifndef Q_OS_WIN
        {
            const auto realGit = QStandardPaths::findExecutable("git");
            QVERIFY(!realGit.isEmpty());
            const auto wrapper = root.filePath("git");
            QVERIFY(write(wrapper, R"SH(#!/bin/sh
case " $* " in
  *" --git-common-dir "*) exec sleep 30 ;;
esac
exec "$FAIFO_TEST_REAL_GIT" "$@"
)SH"));
            QVERIFY(QFile::setPermissions(
                wrapper, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
            const auto originalPath = qgetenv("PATH");
            const auto resetEnv = qScopeGuard([&] {
                qputenv("PATH", originalPath);
                qunsetenv("FAIFO_TEST_REAL_GIT");
            });
            qputenv("PATH", QFile::encodeName(root.path()) + ':' + originalPath);
            qputenv("FAIFO_TEST_REAL_GIT", QFile::encodeName(realGit));
            const auto refusal = faifocode::git::reconcileMissingLinkedWorktree(
                main, path, identity, {"topic", head});
            QVERIFY2(refusal.contains("Git common directory") && refusal.contains("in time"),
                     qPrintable(refusal));
            QVERIFY(git(main, {"worktree", "list"}).contains("/task "));
        }
#endif
        QCOMPARE(
            faifocode::git::reconcileMissingLinkedWorktree(main, path, identity, {"topic", head}),
            QString{});
        QVERIFY(!git(main, {"worktree", "list"}).contains("/task "));
        QVERIFY(git(main, {"worktree", "list"}).contains("/unrelated "));
        QVERIFY(QDir().mkpath(path));
        QVERIFY(write(path + "/kept", "unrelated data"));
        QVERIFY(
            !faifocode::git::reconcileMissingLinkedWorktree(main, path, identity, {"topic", head})
                 .isEmpty());
        QVERIFY(QFileInfo(path + "/kept").exists());
    }

    // T-23 criterion 1: deleting a large worktree holds no event loop. The removal the session
    // runtime asks for runs on a pool of its own; a timer on this thread keeps firing while a
    // clean, pushed worktree with 20,000 files is removed without force.
    void aLargeRemovalDoesNotBlockTheEventLoop() {
        QTemporaryDir root;
        const QString remote = root.filePath("remote.git");
        const QString main = root.filePath("main");
        const QString worktree = root.filePath("main-task");
        QVERIFY(git(root.path(), {"init", "--bare", remote}) != "<failed>");
        QVERIFY(git(root.path(), {"clone", remote, main}) != "<failed>");
        QVERIFY(git(main, {"commit", "--allow-empty", "-m", "base"}) != "<failed>");
        QVERIFY(git(main, {"push", "origin", "HEAD:main"}) != "<failed>");
        QVERIFY(git(main, {"worktree", "add", "-b", "team/1/T-1", worktree}) != "<failed>");
        const QByteArray content(1024, 'b');
        for (int directory = 0; directory < 200; ++directory) {
            const QString folder = worktree + QStringLiteral("/payload/d%1").arg(directory);
            QVERIFY(QDir().mkpath(folder));
            for (int file = 0; file < 100; ++file)
                QVERIFY(write(folder + QStringLiteral("/f%1.txt").arg(file), content));
        }
        QVERIFY(git(worktree, {"add", "payload"}) != "<failed>");
        QVERIFY(git(worktree, {"commit", "-m", "large tracked worktree"}) != "<failed>");
        QVERIFY(git(worktree, {"push", "origin", "team/1/T-1"}) != "<failed>");
        QVERIFY(team_git::sizeOnDisk(worktree) > 20'000'000);

        QThreadPool pool;
        pool.setMaxThreadCount(1);
        QObject receiver;
        QString answer = QStringLiteral("unanswered");
        bool answered = false;
        QElapsedTimer removal;
        removal.start();
        team_git::removeInBackground(pool, &receiver, main, worktree, [&](const QString& error) {
            answer = error;
            answered = true;
        });
        // Asked and returned: nothing was removed on this thread.
        QVERIFY(!answered);
        QVERIFY(removal.elapsed() < 1000);
        QElapsedTimer sinceTick;
        sinceTick.start();
        qint64 longestGap = 0;
        int ticks = 0;
        QTimer ticker;
        ticker.setInterval(5);
        connect(&ticker, &QTimer::timeout, this, [&] {
            longestGap = qMax(longestGap, sinceTick.restart());
            ++ticks;
        });
        ticker.start();
        QTRY_VERIFY_WITH_TIMEOUT(answered, 60000);
        ticker.stop();
        QCOMPARE(answer, QString());
        QVERIFY(!QFileInfo(worktree).exists());
        // The loop ran throughout; a removal on this thread would leave one gap as long as it.
        QVERIFY2(longestGap < 400,
                 qPrintable(
                     QStringLiteral("longest gap %1 ms over %2 ticks").arg(longestGap).arg(ticks)));
        // The branch and its commits stay.
        QVERIFY(git(main, {"rev-parse", "--verify", "team/1/T-1"}) != "<failed>");
    }

    // T-10: deleting a team with its worktrees removes each done task's worktree first, through
    // the single removal and its checks, keeps the ones a check refuses with the reason, and
    // deletes the team once the last one answered.
    void aDeletedTeamTakesItsDoneWorktrees() {
        const QString removable = taskWithWorktree("Cart");
        const QString busy = taskWithWorktree("Search");
        const QString shared = taskWithWorktree("Pay");
        const QString open = taskWithWorktree("Docs", false);
        const QString removablePath = get(removable).worktree;
        const QString busyPath = get(busy).worktree;
        const QString sharedPath = get(shared).worktree;
        // The open task works in Pay's folder, so that folder holds work not merged yet.
        QVERIFY(QDir(get(open).worktree).removeRecursively());
        const auto linked = faifocode::test::createSymlink(sharedPath, get(open).worktree, true);
        QVERIFY2(linked.isEmpty(), qPrintable(linked));
        host_.runningIn.insert(busyPath, QStringLiteral("“dev2” is running a turn"));
        host_.inFolder.insert(removablePath, {QStringLiteral("dev1")});
        host_.holdAnswers = true;
        std::optional<TeamError> error = TeamError{"unanswered", {}};
        QJsonObject worktrees;
        teams_->removeWithWorktrees(team_,
                                    [&](const std::optional<TeamError>& e, const QJsonObject& w) {
                                        error = e;
                                        worktrees = w;
                                    });
        // The team is there while its worktree is removed.
        QVERIFY(error && error->code == QStringLiteral("unanswered"));
        QVERIFY(teams_->team(team_) != nullptr);
        QCOMPARE(host_.removals.size(), 1);
        QCOMPARE(host_.removals.first().second, removablePath);
        host_.answer();
        QVERIFY2(!error, qPrintable(error ? error->message : QString()));
        QVERIFY(teams_->team(team_) == nullptr);
        QCOMPARE(worktrees.value("removed").toArray(), QJsonArray{removablePath});
        QMap<QString, QString> kept;
        for (const QJsonValue& row : worktrees.value("kept").toArray())
            kept.insert(row.toObject().value("path").toString(),
                        row.toObject().value("reason").toString());
        QStringList expected{busyPath, sharedPath};
        expected.sort();
        QCOMPARE(kept.keys(), expected);
        QVERIFY2(kept.value(busyPath).contains("running a turn"), qPrintable(kept.value(busyPath)));
        QVERIFY2(kept.value(sharedPath).contains(open + " also works in it"),
                 qPrintable(kept.value(sharedPath)));
        QVERIFY(worktrees.value("notes").toArray().isEmpty());
        // Only the clean one was asked of the host; the idle developer in it moved home.
        QCOMPARE(host_.removals.size(), 1);
        QVERIFY(!QFileInfo(removablePath).exists());
        QVERIFY(QFileInfo(busyPath).isDir());
        QVERIFY(QFileInfo(sharedPath).isDir());
        QCOMPARE(host_.pointed.value("dev1"), host_.repository);
    }

    // T-10: a worktree git refuses stays, and the team is deleted all the same; without a done
    // worktree the team goes at once; an unknown team changes nothing.
    void aKeptWorktreeDoesNotKeepTheTeam() {
        const QString failing = taskWithWorktree("Cart");
        const QString path = get(failing).worktree;
        host_.removalError =
            QStringLiteral("The worktree has commits that are on no remote branch.");
        std::optional<TeamError> error = TeamError{"unanswered", {}};
        QJsonObject worktrees;
        const auto answer = [&](const std::optional<TeamError>& e, const QJsonObject& w) {
            error = e;
            worktrees = w;
        };
        teams_->removeWithWorktrees(team_, answer);
        QVERIFY(!error);
        QVERIFY(teams_->team(team_) == nullptr);
        QVERIFY(worktrees.value("removed").toArray().isEmpty());
        const QJsonArray kept = worktrees.value("kept").toArray();
        QCOMPARE(kept.size(), 1);
        QCOMPARE(kept.first().toObject().value("path").toString(), path);
        QCOMPARE(kept.first().toObject().value("reason").toString(), host_.removalError);
        QVERIFY(QFileInfo(path).isDir());

        teams_->removeWithWorktrees(team_, answer);
        QVERIFY(error && error->code == QStringLiteral("team_not_found"));
        QCOMPARE(host_.removals.size(), 1);

        Team made = standardTeam();
        made.repository = host_.repository;
        made.name = QStringLiteral("Second");
        team_ = teams_->create(made, "user").teamId;
        QVERIFY(team_ > 0);
        (void)taskWithWorktree("Open", false);
        teams_->removeWithWorktrees(team_, answer);
        QVERIFY(!error);
        QVERIFY(teams_->team(team_) == nullptr);
        QVERIFY(worktrees.value("removed").toArray().isEmpty());
        QVERIFY(worktrees.value("kept").toArray().isEmpty());
        QCOMPARE(host_.removals.size(), 1);
    }

    // Criterion 5: the daemon serves the commands only to the desktop user. An agent has no
    // tool for them, and neither its own channel nor another client reaches them.
    void anAgentCannotRemoveAWorktree() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const QString agent = fixture.start("codex", "Hello");
        QVERIFY(!agent.isEmpty());

        const QJsonObject tools = agent_mcp::handleMessage(
            {{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/list"}},
            [](const QString& operation, const QJsonObject&) {
                return operation == "agents.whoami"
                           ? QJsonObject{{"ok", true}, {"team", QJsonObject{{"role", "leader"}}}}
                           : QJsonObject{};
            });
        const QJsonArray listed = tools.value("result").toObject().value("tools").toArray();
        QVERIFY(!listed.isEmpty());
        for (const QJsonValue& tool : listed)
            QVERIFY(!tool.toObject().value("name").toString().contains("worktree"));

        for (const QString& operation : {"agents.team_worktree_remove", "team.worktree.remove",
                                         "agents.team_worktree_cleanup", "team.worktree.cleanup"})
            QVERIFY(!fixture.agents(agent, operation, {{"team_id", "1"}, {"task_id", "T-1"}})
                         .value("ok")
                         .toBool());

        // An agent's connection carries only agents.* operations; the commands are not one.
        for (const QString& type :
             {"team.worktree.remove", "team.worktree.cleanup", "team.storage.get"})
            QVERIFY(!AgentBroker::isOperation(type));
        QJsonObject refused;
        fixture.host->handleCommandDeferred(
            agent_test::request("team.worktree.remove", {{"team_id", "1"}, {"task_id", "T-1"}}),
            "cloud-control-v2", [&](const QJsonObject& result) { refused = result; });
        QCOMPARE(refused.value("error_code").toString(), QStringLiteral("forbidden"));
        // T-23: the background cleanup is the desktop's alone as well.
        refused = {};
        fixture.host->handleCommandDeferred(
            agent_test::request("team.worktree.cleanup",
                                {{"team_id", "1"}, {"task_ids", QJsonArray{"T-1"}}}),
            "cloud-control-v2", [&](const QJsonObject& result) { refused = result; });
        QCOMPARE(refused.value("error_code").toString(), QStringLiteral("forbidden"));

        // The desktop is answered: there is no team 1, which is not a refusal of the caller.
        QJsonObject reply;
        fixture.host->handleCommandDeferred(
            agent_test::request("team.storage.get", {{"team_id", "1"}}), "desktop-test",
            [&](const QJsonObject& result) { reply = result; });
        QTRY_VERIFY(!reply.isEmpty());
        QCOMPARE(reply.value("error_code").toString(), QStringLiteral("team_not_found"));
        reply = {};
        fixture.host->handleCommandDeferred(
            agent_test::request("team.worktree.cleanup",
                                {{"team_id", "1"}, {"task_ids", QJsonArray{"T-1"}}}),
            "desktop-test", [&](const QJsonObject& result) { reply = result; });
        QTRY_VERIFY(!reply.isEmpty());
        QCOMPARE(reply.value("error_code").toString(), QStringLiteral("team_not_found"));
        // T-10: a team deleted with its worktrees is answered once they were removed, with what
        // was removed and kept even when refused.
        reply = {};
        fixture.host->handleCommandDeferred(
            agent_test::request("team.delete", {{"team_id", "1"}, {"remove_worktrees", true}}),
            "desktop-test", [&](const QJsonObject& result) { reply = result; });
        QTRY_VERIFY(!reply.isEmpty());
        QCOMPARE(reply.value("error_code").toString(), QStringLiteral("team_not_found"));
        QVERIFY(reply.value("worktrees").isObject());
    }

    // ADR 0140: a task's worktree stays while its pull request is open and under review, where the
    // reviewer is pointed at it, and after the merge until the leader cleans up.
    void theWorktreeStaysUntilTheLeaderCleansUp() {
        const QString id = taskWithWorktree("Cart", false);
        const QString path = get(id).worktree;
        const QString url = QStringLiteral("https://github.com/o/r/pull/7");
        QVERIFY(teams_->updateTask(team_, id, {{"pull_request", url}}, "lead").ok());
        QVERIFY(teams_->moveTask(team_, id, state::inReview, "dev1").ok());
        QCOMPARE(host_.pointed.value("rev"), path);
        accept(id);
        merged(id, url);
        teams_->checkPullRequests(team_);
        QCOMPARE(get(id).state, state::done);
        for (int pass = 0; pass < 5; ++pass)
            QCoreApplication::processEvents();
        teams_->checkPullRequests(team_);
        restart();
        QVERIFY(host_.removals.isEmpty());
        QCOMPARE(recordState(id), QStringLiteral("ready"));
        QCOMPARE(teams_->agentStatus(team(), 0, 15).value("merged_worktrees_on_disk").toArray(),
                 QJsonArray{id});

        for (const QString& other : {"dev1", "rev", "user", "daemon", ""})
            QCOMPARE(askCleanup({id}, other)->value("error"), QJsonValue("role_forbidden"));
        QVERIFY(host_.removals.isEmpty());

        const QJsonObject answer = cleanMerged({id});
        QCOMPARE(tasksOf(answer.value("removed").toArray()), QStringList{id});
        QCOMPARE(host_.removals.size(), 1);
        QCOMPARE(host_.removals.first(), std::pair(team().repository, path));
        QVERIFY(!QFileInfo(path).exists());
        QVERIFY(get(id).worktree.isEmpty());
        QCOMPARE(recordState(id), QStringLiteral("removed"));
        QCOMPARE(get(id).mergedWorktreeCleanup.value("by"), QJsonValue("lead"));
        QVERIFY(!get(id).mergedWorktreeCleanup.value("at").toString().isEmpty());
        const HistoryEntry& removed = get(id).history.constLast();
        QCOMPARE(removed.kind, QStringLiteral("worktree_removed"));
        QCOMPARE(removed.actor, QStringLiteral("lead"));
        QVERIFY2(removed.text.startsWith("The leader removed the worktree"),
                 qPrintable(removed.text));
        QVERIFY(!teams_->agentStatus(team(), 0, 15).contains("merged_worktrees_on_disk"));
        // Asked once more, it says the same and removes nothing.
        QCOMPARE(tasksOf(cleanMerged({id}).value("removed").toArray()), QStringList{id});
        QCOMPARE(host_.removals.size(), 1);
    }

    // A check refuses as often as it is asked, without a limit and without writing the same
    // answer again; the call after the reason is gone removes the worktree.
    void aKeptWorktreeIsCheckedAgainAtEveryCall() {
        const QString id = mergedTask("Cart", 8);
        const QString path = get(id).worktree;
        host_.runningIn.insert(path, QStringLiteral("“rev” is running a turn"));
        QJsonObject answer = cleanMerged({id});
        QVERIFY(reasonFor(answer, "kept", id).contains("“rev” is running a turn"));
        QVERIFY(reasonFor(answer, "kept", id, "next").contains("again"));
        QCOMPARE(recordState(id), QStringLiteral("kept"));
        QCOMPARE(get(id).mergedWorktreeCleanup.value("by"), QJsonValue("lead"));
        const qint64 revision = team().revision;
        for (int call = 0; call < 6; ++call)
            QVERIFY(!reasonFor(cleanMerged(), "kept", id).isEmpty());
        QCOMPARE(team().revision, revision);
        QVERIFY(host_.removals.isEmpty());
        restart();
        QVERIFY(host_.removals.isEmpty());

        host_.runningIn.clear();
        QCOMPARE(tasksOf(cleanMerged().value("removed").toArray()), QStringList{id});
        QCOMPARE(host_.removals.size(), 1);
    }

    void aKeptWorktreeSaysWhatToDoNext_data() {
        QTest::addColumn<QString>("error");
        QTest::addColumn<QString>("next");
        QTest::newRow("process") << "A process is using this worktree as its working directory: "
                                    "ssh (PID 41)."
                                 << "to close it";
        QTest::newRow("background-command")
            << "“Cart” still runs 1 background command. In the worktree: node (PID 7)."
            << "to close it";
        QTest::newRow("job") << "The managed job “Build” (running) runs in the worktree. Remove it "
                                "once it is idle."
                             << "again once it has ended";
        QTest::newRow("dirty") << "The worktree has uncommitted changes." << "commit and push";
        QTest::newRow("slow-git") << "git worktree remove failed: Git did not answer in time."
                                  << "Call team_task_cleanup again.";
        QTest::newRow("unknown") << "Git has locked this worktree." << "Tell the user";
    }

    void aKeptWorktreeSaysWhatToDoNext() {
        QFETCH(QString, error);
        QFETCH(QString, next);
        const QString id = mergedTask("Cart", 9);
        host_.removalError = error;
        const QJsonObject answer = cleanMerged({id});
        QCOMPARE(reasonFor(answer, "kept", id), error);
        const QString said = reasonFor(answer, "kept", id, "next");
        QVERIFY2(said.contains(next), qPrintable(said));
        QCOMPARE(recordState(id), QStringLiteral("kept"));
        QCOMPARE(get(id).mergedWorktreeCleanup.value("reason"), QJsonValue(error));
        QVERIFY(QFileInfo(get(id).worktree).isDir());
    }

    void onlyAVerifiedMergeIsCleaned_data() {
        QTest::addColumn<QString>("changed");
        QTest::newRow("wrong-repository") << "repository";
        QTest::newRow("wrong-base") << "base";
        QTest::newRow("wrong-head") << "head";
        QTest::newRow("closed-unmerged") << "closed";
        QTest::newRow("closed-by-hand") << "hand";
        QTest::newRow("unknown") << "unknown";
    }

    void onlyAVerifiedMergeIsCleaned() {
        QFETCH(QString, changed);
        QVERIFY(teams_->update(team_, {{"integration_branch", "develop"}}, "user").ok());
        const QString id = taskWithWorktree("Cart", changed == "hand");
        const QString path = get(id).worktree;
        if (changed != "hand") {
            const QString url = QStringLiteral("https://github.com/o/r/pull/38");
            QVERIFY(teams_->updateTask(team_, id, {{"pull_request", url}}, "lead").ok());
            QVERIFY(teams_->moveTask(team_, id, state::inReview, "dev1").ok());
            accept(id);
            merged(id, url);
            auto& fact = host_.pullRequests[url];
            QCOMPARE(fact.baseBranch, QStringLiteral("develop"));
            if (changed == "repository")
                fact.repositoryId = QString(64, QLatin1Char('b'));
            else if (changed == "base")
                fact.baseBranch = "integration";
            else if (changed == "head")
                fact.headCommit = QString(40, QLatin1Char('1'));
            else if (changed == "closed")
                fact.state = "closed";
            else
                fact.state = {};
            teams_->checkPullRequests(team_);
            QVERIFY(get(id).state != state::done);
        }
        QVERIFY(get(id).mergedWorktreeCleanup.isEmpty());
        const QJsonObject named = cleanMerged({id, "T-99"});
        QVERIFY(!reasonFor(named, "refused", id).isEmpty());
        QVERIFY(reasonFor(named, "refused", "T-99").contains("no task"));
        QVERIFY(cleanMerged().value("refused").toArray().isEmpty());
        QVERIFY(host_.removals.isEmpty());
        QVERIFY(QFileInfo(path).isDir());
    }

    void aCallNamesTasksOrAsksForAll() {
        const auto ask = [this](const QStringList& ids, const bool all) {
            QString code;
            teams_->cleanupMerged(team_, ids, all, "lead",
                                  [&code](const std::optional<TeamError>& error,
                                          const QJsonObject&) { code = error ? error->code : ""; });
            return code;
        };
        QCOMPARE(ask({}, false), QStringLiteral("invalid_payload"));
        QCOMPARE(ask({"T-1"}, true), QStringLiteral("invalid_payload"));
        QStringList many;
        for (int number = 1; number <= 201; ++number)
            many.append(QStringLiteral("T-%1").arg(number));
        QCOMPARE(ask(many, false), QStringLiteral("invalid_payload"));
        QVERIFY(ask({}, true).isEmpty());
    }

    // What a daemon before the leader's cleanup recorded is read, waits for the leader, and
    // keeps nothing of the agent turn it was to have.
    void recordsOfTheAgentCleanupContinue_data() {
        QTest::addColumn<QJsonObject>("old");
        QTest::addColumn<QString>("read");
        const QJsonObject agent{{"owner", "dev1"},     {"generation", 1}, {"provider", "codex"},
                                {"model", "gpt"},      {"attempt", 2},    {"git_attempt", 1},
                                {"retry_at", 1234567}, {"state", "agent"}};
        const auto as = [agent](const char* state, const char* reason) {
            auto record = agent;
            record.insert("state", state);
            record.insert("reason", reason);
            return record;
        };
        QTest::newRow("queued") << as("queued", "Model temporarily unavailable") << "ready";
        QTest::newRow("agent") << agent << "ready";
        QTest::newRow("ready") << as("ready", "A conversation move is pending.") << "ready";
        QTest::newRow("removing") << as("removing", "") << "removing";
        QTest::newRow("kept") << as("kept", "A process is using this worktree as its working "
                                            "directory.")
                              << "kept";
    }

    void recordsOfTheAgentCleanupContinue() {
        QFETCH(QJsonObject, old);
        QFETCH(QString, read);
        const QString id = mergedTask("Cart", 37);
        const QString path = get(id).worktree;
        Team stored = team();
        for (auto key = old.constBegin(); key != old.constEnd(); ++key)
            stored.task(id)->mergedWorktreeCleanup.insert(key.key(), key.value());
        QJsonObject document = toJson(stored);
        QVERIFY(journal_->saveTeam(team_, stored.revision, document, stored.memberSessions()));
        restart();
        QVERIFY(host_.removals.isEmpty());
        QCOMPARE(recordState(id), read);
        for (const auto key :
             {"owner", "generation", "provider", "model", "attempt", "git_attempt", "retry_at"})
            QVERIFY2(!get(id).mergedWorktreeCleanup.contains(key), key);
        QCOMPARE(tasksOf(cleanMerged().value("removed").toArray()), QStringList{id});
        QVERIFY(!QFileInfo::exists(path));
    }

    // A task merged before the daemon kept a record gets one from its history, when that proves
    // the merge and the folder is older than it.
    void aMergeWithoutARecordIsReadFromHistory_data() {
        QTest::addColumn<QString>("identity");
        QTest::addColumn<bool>("cleaned");
        QTest::newRow("same-checkout") << "registration|1" << true;
        QTest::newRow("made-after-the-merge") << "registration|9999999999999" << false;
        QTest::newRow("unknown-age") << "registration" << false;
    }

    void aMergeWithoutARecordIsReadFromHistory() {
        QFETCH(QString, identity);
        QFETCH(bool, cleaned);
        const QString id = mergedTask("Cart", 39);
        const QString path = get(id).worktree;
        Team legacy = team();
        legacy.task(id)->mergedWorktreeCleanup = {};
        QVERIFY(
            journal_->saveTeam(team_, legacy.revision, toJson(legacy), legacy.memberSessions()));
        host_.cleanupIdentities.insert(path, identity);
        restart();
        QVERIFY(get(id).mergedWorktreeCleanup.isEmpty());
        QCOMPARE(TeamCoordinator::mergedWorktreesLeft(team()), QStringList{id});
        const QJsonObject answer = cleanMerged();
        QCOMPARE(answer.value("removed").toArray().size(), cleaned ? 1 : 0);
        QCOMPARE(answer.value("refused").toArray().size(), cleaned ? 0 : 1);
        QCOMPARE(QFileInfo::exists(path), !cleaned);
    }

    // The leader is answered in time while Git still reads old merges; that call goes on, and
    // another one meanwhile removes nothing twice.
    void oldMergesAreReadWhileTheCallGoesOn() {
        const QString id = mergedTask("Cart", 40);
        const QString path = get(id).worktree;
        Team legacy = team();
        legacy.task(id)->mergedWorktreeCleanup = {};
        QVERIFY(
            journal_->saveTeam(team_, legacy.revision, toJson(legacy), legacy.memberSessions()));
        host_.cleanupIdentities.insert(path, "registration|1");
        restart();
        host_.holdAnswers = true;
        host_.gitReads = 0;
        teams_->setMergedCleanupWait(50);
        const QJsonObject late = cleanMerged();
        QCOMPARE(tasksOf(late.value("pending").toArray()), QStringList{id});
        QCOMPARE(host_.checkoutAsks, (QList<QStringList>{{id}}));
        QVERIFY(host_.removals.isEmpty());
        teams_->setMergedCleanupWait(10000);
        const auto joined = askCleanup({id});
        host_.answer(); // Both are told what Git says; one removal starts.
        QCOMPARE(host_.removals.size(), 1);
        QCOMPARE(recordState(id), QStringLiteral("removing"));
        host_.answer();
        QTRY_VERIFY(!joined->isEmpty());
        QCOMPARE(tasksOf(joined->value("removed").toArray()), QStringList{id});
        QCOMPARE(host_.removals.size(), 1);
        QCOMPARE(host_.gitReads, 0);
        QVERIFY(!QFileInfo::exists(path));
    }

    void aCheckoutReplacedAfterTheMergeIsKept() {
        const QString id = mergedTask("Cart", 36);
        host_.cleanupIdentities.insert(get(id).worktree, "another registration");
        QVERIFY(reasonFor(cleanMerged(), "kept", id).contains("registration changed"));
        QVERIFY(host_.removals.isEmpty());
        QVERIFY(QFileInfo(get(id).worktree).isDir());
    }

    // The owner's conversation still points at the folder and cannot be moved: the move is
    // tried again at every call.
    void aPendingMoveOutKeepsTheWorktree() {
        const QString id = taskWithWorktree("Cart", false);
        const QString path = get(id).worktree;
        const QString url = QStringLiteral("https://github.com/o/r/pull/42");
        QVERIFY(teams_->updateTask(team_, id, {{"pull_request", url}}, "lead").ok());
        QVERIFY(teams_->moveTask(team_, id, state::inReview, "dev1").ok());
        accept(id);
        host_.conversations["dev1"].worktree = path;
        host_.pointErrors.insert("dev1", "Cannot move the owner.");
        merged(id, url);
        teams_->checkPullRequests(team_);
        QCoreApplication::processEvents();
        QCOMPARE(recordState(id), QStringLiteral("ready"));
        const QString reason = reasonFor(cleanMerged({id}), "kept", id);
        QVERIFY2(reason.contains("could not be moved out") &&
                     reason.contains("Cannot move the owner."),
                 qPrintable(reason));
        QVERIFY(host_.removals.isEmpty());
        QVERIFY(QFileInfo(path).isDir());
        host_.pointErrors.clear();
        QCOMPARE(tasksOf(cleanMerged({id}).value("removed").toArray()), QStringList{id});
        QVERIFY(team().relocations.isEmpty());
    }

    // The daemon stopped after Git removed the folder and before that was recorded.
    void aRestartInTheMiddleIsFinishedByTheNextCall() {
        const QString id = mergedTask("Cart", 43);
        const QString path = get(id).worktree;
        host_.holdAnswers = true;
        const auto lost = askCleanup({id});
        QCOMPARE(host_.removals.size(), 1);
        QCOMPARE(recordState(id), QStringLiteral("removing"));
        QVERIFY(QDir(path).removeRecursively());
        host_.held.clear();
        host_.holdAnswers = false;
        restart();
        QVERIFY(lost->isEmpty());
        QCOMPARE(recordState(id), QStringLiteral("removing"));
        QCOMPARE(host_.removals.size(), 1);
        QCOMPARE(tasksOf(cleanMerged().value("removed").toArray()), QStringList{id});
        QCOMPARE(recordState(id), QStringLiteral("removed"));
        QVERIFY(get(id).worktree.isEmpty());
        QCOMPARE(historyOf(id, "worktree_removed"), 1);
    }

    void aCleanupThatCannotBeRecordedSaysSo_data() {
        QTest::addColumn<bool>("afterGit");
        QTest::addColumn<bool>("reusedPath");
        QTest::newRow("before-git") << false << false;
        QTest::newRow("after-git") << true << false;
        QTest::newRow("after-git-path-reused") << true << true;
    }

    void aCleanupThatCannotBeRecordedSaysSo() {
        QFETCH(bool, afterGit);
        QFETCH(bool, reusedPath);
        const QString id = mergedTask("Cart", 46);
        const QString path = get(id).worktree;
        const QString connection = "cleanup-test-writes";
        const auto disconnect = qScopeGuard([&] { QSqlDatabase::removeDatabase(connection); });
        auto database = QSqlDatabase::addDatabase("QSQLITE", connection);
        database.setDatabaseName(directory_.filePath("journal.sqlite3"));
        QVERIFY(database.open());
        QSqlQuery injection(database);
        const QString reject = "CREATE TRIGGER reject_cleanup_write BEFORE UPDATE ON teams "
                               "BEGIN SELECT RAISE(ABORT, 'cleanup journal fixture'); END";
        if (!afterGit)
            QVERIFY(injection.exec(reject));
        host_.holdAnswers = afterGit;
        const auto answer = askCleanup({id});
        if (afterGit) {
            QCOMPARE(recordState(id), QStringLiteral("removing"));
            QVERIFY(injection.exec(reject));
            host_.holdAnswers = false;
            host_.answer();
        }
        QTRY_VERIFY(!answer->isEmpty());
        QCOMPARE(QFileInfo::exists(path), !afterGit);
        QCOMPARE(historyOf(id, "worktree_removed"), 0);
        if (afterGit)
            QVERIFY(reasonFor(*answer, "pending", id).contains("folder is gone"));
        else
            QVERIFY2(reasonFor(*answer, "kept", id).contains("could not be recorded"),
                     QJsonDocument(*answer).toJson().constData());
        QCOMPARE(host_.removals.size(), afterGit ? 1 : 0);
        QVERIFY(injection.exec("DROP TRIGGER reject_cleanup_write"));

        const QString replacement = path + "/replacement.txt";
        if (reusedPath) {
            QVERIFY(QDir().mkpath(path));
            QVERIFY(write(replacement, "replacement checkout"));
            host_.cleanupIdentities.insert(path, "replacement");
            QVERIFY(reasonFor(cleanMerged(), "kept", id).contains("registration changed"));
            QVERIFY(QFileInfo::exists(replacement));
            return;
        }
        QCOMPARE(tasksOf(cleanMerged().value("removed").toArray()), QStringList{id});
        QCOMPARE(recordState(id), QStringLiteral("removed"));
        QCOMPARE(historyOf(id, "worktree_removed"), 1);
    }

    // A call answers in time without the slow removals. They go on, a second call joins them,
    // and an outcome nobody waited for is told once before the task is tried again.
    void aSlowRemovalIsPendingUntilTheNextCall() {
        const QString first = mergedTask("Cart", 47);
        const QString second = mergedTask("Docs", 48);
        teams_->setMergedCleanupWait(50);
        host_.removalError = "The worktree has uncommitted changes.";
        host_.holdAnswers = true;
        QJsonObject answer = cleanMerged();
        QCOMPARE(tasksOf(answer.value("pending").toArray()), QStringList({first, second}));
        QVERIFY(answer.value("note").toString().contains("again"));
        QCOMPARE(host_.removals.size(), 1);
        teams_->setMergedCleanupWait(10000);
        const auto joined = askCleanup({second});
        QVERIFY(joined->isEmpty());
        QCOMPARE(host_.removals.size(), 1);

        host_.answer(); // first is kept; second starts
        QCOMPARE(host_.removals.size(), 2);
        QVERIFY(joined->isEmpty());
        host_.answer();
        QVERIFY(!reasonFor(*joined, "kept", second).isEmpty());
        // Told, not tried.
        QVERIFY(!reasonFor(cleanMerged({first}), "kept", first).isEmpty());
        QCOMPARE(host_.removals.size(), 2);
        host_.holdAnswers = false;
        host_.removalError.clear();
        QCOMPARE(tasksOf(cleanMerged().value("removed").toArray()), QStringList({first, second}));
    }

    // One call for many worktrees removes them one after another, and the event loop answers
    // others meanwhile.
    void manyWorktreesGoOneAfterAnother_data() {
        QTest::addColumn<bool>("recorded");
        QTest::newRow("with a record") << true;
        QTest::newRow("merged before there were records") << false;
    }
    void manyWorktreesGoOneAfterAnother() {
        QFETCH(bool, recorded);
        constexpr int count = 220;
        Team backlog = team();
        const auto origin = host_.completionRepository(backlog, Task{}).value_or(QString{});
        for (int number = 1; number <= count; ++number) {
            auto& task = backlog.tasks.emplaceBack();
            task.id = QStringLiteral("T-%1").arg(number);
            task.state = state::done;
            task.branch = QStringLiteral("topic-%1").arg(number);
            task.worktree = host_.worktreeRoot + task.id;
            task.headCommit = host_.taskCommit(backlog, task);
            task.pullRequest = QStringLiteral("https://github.com/o/r/pull/%1").arg(number);
            QVERIFY(QDir().mkpath(task.worktree));
            task.mergedWorktreeCleanup = {{"path", task.worktree},
                                          {"identity", task.worktree},
                                          {"repository", backlog.repository},
                                          {"repository_id", origin},
                                          {"integration_branch", backlog.integrationBranch},
                                          {"pull_request", task.pullRequest},
                                          {"accepted_head", task.headCommit},
                                          {"accepted_branch", task.branch},
                                          {"merge_commit", evidence},
                                          {"state", "ready"}};
            if (recorded)
                continue;
            QJsonObject proof = std::exchange(task.mergedWorktreeCleanup, {});
            for (const char* key : {"path", "identity", "repository", "state"})
                proof.remove(QLatin1String(key));
            proof.insert("acceptance_source", "review");
            task.history.append({.at = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs),
                                 .actor = "daemon",
                                 .kind = "merged",
                                 .text = {},
                                 .data = proof,
                                 .wholeText = {}});
            host_.cleanupIdentities.insert(task.worktree, "registration|1");
        }
        QVERIFY(
            journal_->saveTeam(team_, backlog.revision, toJson(backlog), backlog.memberSessions()));
        restart();
        QVERIFY(host_.removals.isEmpty());

        // The host answers each from the event loop, as its worker thread does.
        host_.holdAnswers = true;
        QElapsedTimer sinceTick;
        qint64 longest = 0;
        // Processor time: how long the disk takes to save the journal is the computer's matter.
        const auto initialCpu = faifocode::testing::processCpuMilliseconds();
        QVERIFY(initialCpu.has_value());
        double busySince = *initialCpu;
        double worked = 0;
        qsizetype together = 0;
        QTimer tick;
        connect(&tick, &QTimer::timeout, this, [&] {
            longest = std::max(longest, sinceTick.restart());
            const auto busy = faifocode::testing::processCpuMilliseconds();
            QVERIFY(busy.has_value());
            worked = std::max(worked, *busy - std::exchange(busySince, *busy));
            together = std::max(together, host_.held.size());
            host_.answer();
        });
        sinceTick.start();
        tick.start(1);
        teams_->setMergedCleanupWait(60000);
        host_.gitReads = 0;
        host_.checkoutAsks.clear();
        const auto answer = askCleanup({});
        QTRY_VERIFY_WITH_TIMEOUT(!answer->isEmpty(), 60000);
        tick.stop();
        QCOMPARE(answer->value("removed").toArray().size(), count);
        QCOMPARE(host_.removals.size(), count);
        QCOMPARE(together, 1);
        // Git is asked about all the old ones once, and never by the event loop itself.
        QCOMPARE(host_.checkoutAsks.size(), recorded ? 0 : 1);
        QCOMPARE(host_.gitReads, 0);
        qInfo("%d worktrees; the event loop was away for at most %lld ms and worked %.3f ms", count,
              longest, worked);
        QVERIFY2(worked < 1000, qPrintable(QString::number(worked)));
    }

    // A digest that is sent anyway names the merged work still on disk, three times at most.
    void theLeaderIsRemindedThreeTimes() {
        const QString id = mergedTask("Cart", 49);
        const QString open = taskWithWorktree("Open", false);
        teams_->memberTurnEnded("lead");
        for (int round = 0; round < 10; ++round)
            QCoreApplication::processEvents();
        host_.messages.clear();
        const int before = get(id).mergedWorktreeCleanup.value("reminded").toInt();
        teams_->memberTurnEnded("lead");
        QTest::qWait(30);
        QVERIFY(host_.of("digest").isEmpty()); // A worktree left alone wakes nobody.
        for (int digest = 0; digest < 5; ++digest) {
            QVERIFY(teams_
                        ->moveTask(team_, open, state::blocked, "dev1",
                                   QStringLiteral("Question %1?").arg(digest))
                        .ok());
            teams_->memberTurnEnded("lead");
            QTRY_COMPARE(host_.of("digest").size(), digest + 1);
            QVERIFY(teams_->moveTask(team_, open, state::inProgress, "dev1").ok());
        }
        const auto digests = host_.of("digest");
        QCOMPARE(std::ranges::count_if(digests,
                                       [](const TeamMessage& message) {
                                           return message.body.contains("team_task_cleanup");
                                       }),
                 3 - before);
        QCOMPARE(get(id).mergedWorktreeCleanup.value("reminded"), QJsonValue(3));
        QVERIFY(host_.removals.isEmpty());
    }

    // ADR 0140: a pull request closed without merging keeps the task and its worktree; a task
    // the user closes by hand keeps it too, offered on the team page for the user to remove.
    void aClosedPullRequestKeepsTheWorktree() {
        const QString id = taskWithWorktree("Cart", false);
        const QString path = get(id).worktree;
        const QString url = QStringLiteral("https://github.com/o/r/pull/9");
        QVERIFY(teams_->updateTask(team_, id, {{"pull_request", url}}, "lead").ok());
        host_.pullRequests.insert(
            url, {.state = QStringLiteral("closed"), .mergeCommit = {}, .error = {}});
        teams_->checkPullRequests(team_);
        QCoreApplication::processEvents();
        QVERIFY(get(id).state != state::done);
        QVERIFY(teams_->moveTask(team_, id, state::done, "user", "Abandoned.", {}, true).ok());
        for (int i = 0; i < 5; ++i)
            QCoreApplication::processEvents();
        QVERIFY(host_.removals.isEmpty());
        QCOMPARE(get(id).worktree, path);
        QVERIFY(QFileInfo(path).isDir());
        QCOMPARE(tasksOf(storage().value("worktrees").toArray()), QStringList{id});
    }

    // ADR 0140: a done task's worktree that an open task also works in is never removed.
    void aWorktreeAnOpenTaskSharesIsKept() {
        FAIFOCODE_SKIP_ON_WINDOWS("the fixture links two worktrees with QFile::link, which makes "
                                  "a .lnk shortcut on Windows, not a symbolic link");
        const QString done = taskWithWorktree("Cart");
        const QString open = taskWithWorktree("Docs", false);
        QVERIFY(QDir(get(open).worktree).removeRecursively());
        QVERIFY(QFile::link(get(done).worktree, get(open).worktree));
        const TeamResult refused = remove(done);
        QCOMPARE(refused.error->code, QStringLiteral("worktree_not_removed"));
        QVERIFY2(refused.error->message.contains(open + " also works in"),
                 qPrintable(refused.error->message));
        QVERIFY(host_.removals.isEmpty());
    }

    // T-23: a desktop learns the background cleanup from the daemon's features.
    void theDaemonAdvertisesTheCleanup() {
        QVERIFY(protocol::features(1).contains("teams.cleanup/1"));
        QVERIFY(protocol::features(1).contains("teams.storage/1"));
    }
};

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    TeamStorageTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "TeamStorageTest.moc"
