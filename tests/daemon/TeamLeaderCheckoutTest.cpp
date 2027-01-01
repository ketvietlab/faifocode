#include "AgentTestFixture.h"
#include "LocalJobSupport.h"
#include "LocalOwnerRequest.h"
#include "TaskCommands.h"
#include "ipc/LocalIpcServer.h"
#include "runtime/TeamGit.h"
#include "runtime/TeamPlanningPullRequest.h"
#include "runtime/TeamWorktreeRemoval.h"
#include "runtime/WorktreeAddition.h"
#include "storage/LocalJournal.h"
#include "teams/TeamCompletionPolicy.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QScopeGuard>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QtEndian>
#include <QtTest>

#include <algorithm>
#include <atomic>
#include <thread>

using namespace agent_test;
using faifocode::daemon::team_git::output;

namespace {

void git(const QString& directory, const QStringList& args) {
    QVERIFY2(output(directory, args).has_value(), qPrintable(args.join(' ')));
}

void seedRepository(const QString& directory, bool withRemote = true) {
    QVERIFY(QDir().mkpath(directory));
    git(directory, {"init", "-q", "-b", "main"});
    git(directory, {"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid", "-c",
                    "commit.gpgsign=false", "commit", "-qm", "seed", "--allow-empty"});
    if (withRemote) {
        const QString remote = directory + ".git";
        git(directory, {"init", "-q", "--bare", remote});
        git(directory, {"remote", "add", "origin", remote});
        git(directory,
            {"push", "-q", "origin", "HEAD:refs/heads/main", "HEAD:refs/heads/release/team"});
    }
}

QString ref(const QString& path, const QString& revision) {
    return output(path, {"rev-parse", "--verify", revision}).value_or(QString{}).trimmed();
}

void commitFile(const QString& path, const QString& name, const QByteArray& contents) {
    QFile file(QDir(path).filePath(name));
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(file.write(contents), contents.size());
    file.close();
    git(path, {"add", "--", name});
    git(path, {"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid", "-c",
               "commit.gpgsign=false", "commit", "-qm", name});
}

void clonePublisher(const QString& repository, const QString& publisher) {
    git(repository, {"clone", "-q", "-b", "release/team", repository + ".git", publisher});
}

QString branch(const QString& path) {
    return output(path, {"branch", "--show-current"}).value_or(QString{}).trimmed();
}

QString teamIdOf(const QJsonObject& created) {
    return created.value("team").toObject().value("id").toString();
}

// The leader's own copy of the integration branch.
QString leaderBranchOf(const QJsonObject& created) {
    return "team/" + teamIdOf(created) + "/leader";
}

QString upstreamOf(const QString& path, const QString& branch) {
    return output(path, {"rev-parse", "--abbrev-ref", branch + "@{upstream}"})
        .value_or(QString{})
        .trimmed();
}

QJsonObject create(Fixture& fixture, const QString& path, const QString& goal = {},
                   const bool planning = false, const QString& policy = "ask",
                   const QString& planningMode = "rounds") {
    return fixture.host->handleCommand(
        request("team.create",
                {{"repository", path},
                 {"name", "Cart"},
                 {"goal", goal},
                 {"planning", planning},
                 {"planning_mode", planningMode},
                 {"integration_branch", "release/team"},
                 {"execution_policy", policy},
                 {"risk_acknowledged", policy == "full"},
                 {"plan", QJsonObject{{"leader", QJsonObject{{"provider", "claude"}}},
                                      {"developers", QJsonObject{{"provider", "codex"}}},
                                      {"reviewer", QJsonObject{{"provider", "claude"}}}}}}),
        "desktop-test");
}

QString leaderOf(const QJsonObject& result) {
    return result.value("team")
        .toObject()
        .value("members")
        .toArray()
        .at(0)
        .toObject()
        .value("session_id")
        .toString();
}

StoredSession executionOf(Fixture& fixture, const QString& id) {
    for (const auto& stored : fixture.journal->sessions())
        if (stored.id == id)
            return stored;
    return {};
}

QJsonObject turn(Fixture& fixture, const QString& sessionId, qint64 revision,
                 const QString& clientId = "desktop-test") {
    const auto reply = std::make_shared<std::optional<QJsonObject>>();
    fixture.host->handleCommandDeferred(
        request("session.start_turn",
                {{"prompt", "Check the checkout"}, {"expected_context_revision", revision}},
                sessionId, 1),
        clientId, [reply](const QJsonObject& result) { *reply = result; });
    if (!QTest::qWaitFor([reply] { return reply->has_value(); }, 10000))
        return {};
    return **reply;
}

// The minute's sync, now: a fetch, then the idle leaders follow.
void syncIntegration(Fixture& fixture) {
    auto* poller = fixture.host->findChild<QTimer*>("teamIntegrationSync");
    QVERIFY(poller);
    QVERIFY(QMetaObject::invokeMethod(poller, "timeout"));
}

// Git behind a script on PATH. `hold("fetch")` stops the next fetches until `release`, like a
// remote that does not answer, `hold("worktree-add")` a worktree being made; a `fail-fetch` file
// makes each fetch fail. Writing commands note when they start and end in each repository.
struct SteeredGit final {
    QTemporaryDir directory;
    QByteArray path = qgetenv("PATH");
    bool installed = false;

    SteeredGit() {
        const QString real = QStandardPaths::findExecutable("git");
        QFile script(directory.filePath("git"));
        if (real.isEmpty() || !directory.isValid() || !script.open(QIODevice::WriteOnly))
            return;
        script.write(QStringLiteral(R"SH(#!/bin/sh
real='%1'
notes='%2'
step=
case " $* " in
    *" fetch "*) step=fetch ;;
    *" worktree add "*) step=worktree-add ;;
    *" worktree remove "*|*" merge --ff-only "*|*" reset --keep "*|*" branch --set-upstream-to"*|*" branch --track "*) step=write ;;
esac
[ -n "$step" ] || exec "$real" "$@"
common=$("$real" rev-parse --path-format=absolute --git-common-dir)
echo "start $common" >> "$notes/writes"
echo ran >> "$notes/ran-$step"
if [ -e "$notes/hold-$step" ]; then
    { pwd; echo "$*"; } > "$notes/started-$step"
    while [ -e "$notes/hold-$step" ]; do sleep 0.05; done
fi
if [ -e "$notes/fail-$step" ]; then
    status=128
else
    "$real" "$@"
    status=$?
fi
echo "end $common" >> "$notes/writes"
exit $status
)SH")
                         .arg(real, directory.path())
                         .toUtf8());
        script.close();
        installed = script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        qputenv("PATH", directory.path().toUtf8() + ':' + path);
    }
    ~SteeredGit() {
        for (const QString& name : QDir(directory.path()).entryList({"hold-*"}, QDir::Files))
            QFile::remove(directory.filePath(name));
        qputenv("PATH", path);
    }
    SteeredGit(const SteeredGit&) = delete;
    SteeredGit& operator=(const SteeredGit&) = delete;

    void set(const QString& name) const {
        QFile file(directory.filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
    }
    void hold(const QString& step) const {
        QFile::remove(directory.filePath("started-" + step));
        set("hold-" + step);
    }
    void release(const QString& step) const { QFile::remove(directory.filePath("hold-" + step)); }
    bool started(const QString& step) const {
        return QFileInfo::exists(directory.filePath("started-" + step));
    }
    // The folder and arguments of the held command.
    QString heldCommand(const QString& step) const {
        QFile file(directory.filePath("started-" + step));
        return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString{};
    }
    // How often the step began, held ones too.
    qsizetype runs(const QString& step) const {
        QFile file(directory.filePath("ran-" + step));
        return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
    }
    // Whether two writing commands were in one repository at a time.
    bool overlapped() const {
        QFile file(directory.filePath("writes"));
        if (!file.open(QIODevice::ReadOnly))
            return true;
        QHash<QByteArray, int> running;
        for (const QByteArray& line : file.readAll().split('\n')) {
            const auto space = line.indexOf(' ');
            if (space > 0 &&
                (running[line.mid(space + 1)] += line.startsWith("start") ? 1 : -1) > 1)
                return true;
        }
        return false;
    }
};

// Answers later: `reply` holds it once it came.
std::shared_ptr<std::optional<QJsonObject>> sendTurn(Fixture& fixture, const QJsonObject& command) {
    const auto reply = std::make_shared<std::optional<QJsonObject>>();
    fixture.host->handleCommandDeferred(command, "desktop-test",
                                        [reply](const QJsonObject& result) { *reply = result; });
    return reply;
}

QJsonObject turnRequest(const QString& sessionId, const QString& prompt, const qint64 revision) {
    return request("session.start_turn",
                   {{"prompt", prompt}, {"expected_context_revision", revision}}, sessionId, 1);
}

QJsonObject switchTo(Fixture& fixture, const QString& sessionId, const QString& path) {
    return fixture.host->handleCommand(
        request("session.worktree.switch",
                {{"worktree_path", path}, {"expected_context_revision", 1}}, sessionId, 1),
        "desktop-test");
}

// What a switch of checkout leaves behind for the conversation: a later context revision.
bool moveContext(Fixture& fixture, const QString& sessionId) {
    const QString name = QStringLiteral("leader-context-mutation");
    bool success = false;
    {
        auto database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        database.setDatabaseName(fixture.directory.filePath("journal.sqlite3"));
        success = database.open() &&
                  QSqlQuery(database).exec(
                      QStringLiteral("UPDATE sessions SET context_revision = context_revision + 1 "
                                     "WHERE id = '%1'")
                          .arg(sessionId));
    }
    QSqlDatabase::removeDatabase(name);
    return success;
}

// Changes the leader's checkout right after Git ended a preparation a turn waits for, and before
// that turn goes on: the next `times` such preparations are out of date.
class CheckoutMover final {
  public:
    CheckoutMover(SessionHost* host, std::function<void()> move, const int times)
        : host_(host), move_(std::move(move)), left_(times) {
        host->setLeaderPreparedForTest([this] {
            if (left_ <= 0)
                return;
            --left_;
            move_();
            ++moves;
        });
    }
    ~CheckoutMover() {
        if (host_)
            host_->setLeaderPreparedForTest({});
    }
    CheckoutMover(const CheckoutMover&) = delete;
    CheckoutMover& operator=(const CheckoutMover&) = delete;
    int moves = 0;

  private:
    QPointer<SessionHost> host_;
    std::function<void()> move_;
    int left_;
};

// The checkout of `repository` that is on `name`.
QString checkoutOn(const QString& repository, const QString& name) {
    QString worktree;
    const auto listed = output(repository, {"worktree", "list", "--porcelain"}).value_or(QString{});
    for (const auto& line : listed.split(u'\n')) {
        if (line.startsWith("worktree "))
            worktree = line.mid(9);
        else if (line == "branch refs/heads/" + name)
            return worktree;
    }
    return {};
}

// A managed job of the leader's in `folder`, which works until the test lets it end.
struct LeaderJob final {
    Fixture& fixture;
    QString leader;
    QString gate = fixture.directory.filePath("job-may-end");
    QString id;

    LeaderJob(Fixture& host, const QString& leaderId) : fixture(host), leader(leaderId) {}
    ~LeaderJob() { end(); }
    LeaderJob(const LeaderJob&) = delete;
    LeaderJob& operator=(const LeaderJob&) = delete;

    QJsonObject command(const QString& type, const QJsonObject& payload) const {
        const auto reply = std::make_shared<std::optional<QJsonObject>>();
        fixture.host->handleCommandDeferred(
            request(type, payload, leader, 1), "desktop-test",
            [reply](const QJsonObject& result) { *reply = result; });
        return QTest::qWaitFor([&] { return reply->has_value(); }, 20000) ? **reply : QJsonObject{};
    }
    void start(const QString& folder) {
        const auto started = command(
            "session.task.start",
            {{"client_request_id", "build"},
             {"kind", "process"},
             {"title", "Build"},
             {"timeout_ms", 120000},
             {"execution_spec",
              QJsonObject{{"argv", task_commands::script(
                                       "while [ ! -e '" + gate + "' ]; do sleep 0.05; done", {})},
                          {"cwd", folder},
                          {"env_delta", QJsonObject{}}}}});
        QVERIFY2(started.value("ok").toBool(), qPrintable(text(started)));
        id = started.value("task").toObject().value("task_id").toString();
    }
    QString state() const {
        return command("session.task.get", {{"task_id", id}})
            .value("task")
            .toObject()
            .value("state")
            .toString();
    }
    void end() const {
        QFile file(gate);
        (void)file.open(QIODevice::WriteOnly);
    }
};

} // namespace

class TeamLeaderCheckoutTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void checkoutNoticeIsReadFromTheNewestCursorsOnly() {
        using faifocode::daemon::LocalJournal;
        QTemporaryDir scratch;
        QVERIFY(scratch.isValid());
        const auto path = scratch.filePath("journal.sqlite");
        LocalJournal journal{path};
        QVERIFY(journal.isOpen());
        const auto cleanup =
            qScopeGuard([] { QSqlDatabase::removeDatabase("checkout-notice-window"); });
        auto database = QSqlDatabase::addDatabase("QSQLITE", "checkout-notice-window");
        database.setDatabaseName(path);
        QVERIFY(database.open());
        const auto add = [&](const QString& table, const QString& session, const qint64 cursor,
                             const QString& type, const QString& payload) {
            QSqlQuery query(database);
            const bool replay = table == "replay_events";
            query.prepare(
                QStringLiteral("INSERT INTO %1 (session_id, generation, cursor, event_type, %2"
                               "payload, sent_at) VALUES (?, 1, ?, ?, %3?, '')")
                    .arg(table, replay ? "item_id, " : "", replay ? "'', " : ""));
            query.addBindValue(session);
            query.addBindValue(cursor);
            query.addBindValue(type);
            query.addBindValue(payload);
            return query.exec();
        };
        const auto window = LocalJournal::checkoutNoticeCursorWindow;
        for (const QString table : {"events", "replay_events"}) {
            const auto near = table + "-near";
            const auto far = table + "-far";
            for (const auto& session : {near, far}) {
                QVERIFY(add(table, session, 1, "conversation.checkout_blocked",
                            R"({"reason":"old","fetch_told":true})"));
                const auto newest = session == near ? window : window + 1;
                QVERIFY(add(table, session, newest, "turn.completed", "{}"));
            }
            QCOMPARE(journal.latestCheckoutNotice(near, 1).value("reason").toString(), "old");
            QVERIFY(journal.latestCheckoutNotice(far, 1).isEmpty());
        }
        database.close();
    }

    void planningCheckoutsAreDistinctAndDoNotFollowIntegration() {
        using namespace faifocode::daemon;
        QTemporaryDir scratch;
        QVERIFY(scratch.isValid());
        const auto root = QFileInfo(scratch.path()).canonicalFilePath();
        const auto repository = QDir(root).filePath("repo");
        seedRepository(repository, false);
        const teams::Team team{.id = 1, .repository = repository, .integrationBranch = "main"};
        auto round = teams::planning::create(1, team.integrationBranch);
        const auto initial = team_git::preparePlanningCheckout(team, round, repository);
        QVERIFY2(initial.error.isEmpty(), qPrintable(initial.error));
        QVERIFY(initial.created);
        QCOMPARE(branch(initial.worktree), round.branch(team.id));
        QCOMPARE(initial.baseCommit, ref(repository, "HEAD"));
        round.worktree = initial.worktree;
        round.baseCommit = initial.baseCommit;
        round.repositoryId = initial.repositoryId;
        QVERIFY(team_git::isPlanningCheckout(team, round, initial.worktree));

        const teams::Team other{.id = 2, .repository = repository, .integrationBranch = "main"};
        const auto otherRound = teams::planning::create(1, other.integrationBranch);
        const auto second = team_git::preparePlanningCheckout(other, otherRound, repository);
        QVERIFY2(second.error.isEmpty(), qPrintable(second.error));
        QVERIFY(second.worktree != initial.worktree);
        QVERIFY(!team_git::isPlanningCheckout(team, round, second.worktree));
        QVERIFY(!team_git::preparePlanningCheckout(team, round, repository,
                                                   QSet<QString>{initial.worktree})
                     .error.isEmpty());

        commitFile(repository, "advance.txt", "integration");
        QFile draft(QDir(initial.worktree).filePath("draft.md"));
        QVERIFY(draft.open(QIODevice::WriteOnly));
        QCOMPARE(draft.write("# draft\n"), 8);
        draft.close();
        const auto reused = team_git::preparePlanningCheckout(team, round, initial.worktree);
        QVERIFY2(reused.error.isEmpty(), qPrintable(reused.error));
        QVERIFY(!reused.created);
        QCOMPARE(reused.worktree, initial.worktree);
        QCOMPARE(ref(reused.worktree, "HEAD"), initial.baseCommit);
        QVERIFY(draft.exists());
        QVERIFY(!team_git::preparePlanningCheckout(other, otherRound, initial.worktree)
                     .error.isEmpty());
    }

    void planningNeverAdoptsAnUnregisteredCheckout() {
        using namespace faifocode::daemon;
        QTemporaryDir scratch;
        QVERIFY(scratch.isValid());
        const auto repository =
            QDir(QFileInfo(scratch.path()).canonicalFilePath()).filePath("repo");
        seedRepository(repository, false);
        const teams::Team team{.id = 1, .repository = repository, .integrationBranch = "main"};
        const auto round = teams::planning::create(1, team.integrationBranch);
        const auto occupied = repository + "-planning-" + round.id;
        git(repository, {"worktree", "add", "-b", round.branch(team.id), "--", occupied, "main"});
        QVERIFY(!team_git::isPlanningCheckout(team, round, occupied));
        const auto refused = team_git::preparePlanningCheckout(team, round, repository);
        QVERIFY(!refused.error.isEmpty());
        QCOMPARE(branch(occupied), round.branch(team.id));
    }

    void planningArtifactChecksTheWholeTreeAndMarkdown() {
        using namespace faifocode::daemon;
        QTemporaryDir scratch;
        QVERIFY(scratch.isValid());
        const auto repository =
            QDir(QFileInfo(scratch.path()).canonicalFilePath()).filePath("repo");
        seedRepository(repository, false);
        const teams::Team team{.id = 1, .repository = repository, .integrationBranch = "main"};
        auto round = teams::planning::create(1, "main");
        const auto ready = team_git::preparePlanningCheckout(team, round, repository);
        QVERIFY2(ready.error.isEmpty(), qPrintable(ready.error));
        round.worktree = ready.worktree;
        round.baseCommit = ready.baseCommit;
        QVERIFY(QDir(round.worktree).mkpath("docs/team-plans"));
        commitFile(round.worktree, round.path(), "# Planning\n\nBuild and test the change.\n");
        const auto plan = team_git::planningArtifact(team, round);
        QVERIFY2(plan.error.isEmpty(), qPrintable(plan.error));
        QCOMPARE(plan.commit, ref(round.worktree, "HEAD"));
        commitFile(round.worktree, "product.cpp", "// unrelated change\n");
        QVERIFY(!team_git::planningArtifact(team, round).error.isEmpty());
        QVERIFY(!team_git::planningMarkdownError(QStringLiteral("# User transcript\n")).isEmpty());
        QVERIFY(!team_git::planningMarkdownError(QStringLiteral("Use `/Users/sample/project`.\n"))
                     .isEmpty());
    }

    void managedPlanningWritesOnlyTheRoundPathAndRecoversTheSameCommit() {
        using namespace faifocode::daemon;
        QTemporaryDir scratch;
        QVERIFY(scratch.isValid());
        const auto repository =
            QDir(QFileInfo(scratch.path()).canonicalFilePath()).filePath("repo");
        seedRepository(repository, false);
        const teams::Team team{.id = 1, .repository = repository, .integrationBranch = "main"};
        auto round = teams::planning::create(1, "main");
        const auto ready = team_git::preparePlanningCheckout(team, round, repository);
        QVERIFY2(ready.error.isEmpty(), qPrintable(ready.error));
        round.worktree = ready.worktree;
        round.baseCommit = ready.baseCommit;
        const QString draft = "# Planning\n\nVerify the change locally.\n";
        const auto first = team_git::writePlanningArtifact(team, round, draft);
        QVERIFY2(first.error.isEmpty(), qPrintable(first.error));
        QVERIFY(!first.commit.isEmpty());
        QCOMPARE(team_git::writePlanningArtifact(team, round, draft).commit, first.commit);
        QVERIFY(
            !team_git::writePlanningArtifact(team, round, draft + "Changed.\n").error.isEmpty());
        round.commit = first.commit;
        const auto next = team_git::writePlanningArtifact(team, round, draft + "Changed.\n");
        QVERIFY2(next.error.isEmpty(), qPrintable(next.error));
        QVERIFY(next.commit != first.commit);
        QCOMPARE(ref(round.worktree, "HEAD^"), first.commit);
        QCOMPARE(ref(repository, "HEAD"), ready.baseCommit);
        QVERIFY(QFileInfo::exists(QDir(round.worktree).filePath(round.path())));
    }

    void recoveryRejectsASecondParentAndPublicationChecksIntermediateTrees() {
        using namespace faifocode::daemon;
        QTemporaryDir scratch;
        QVERIFY(scratch.isValid());
        const auto repository = QFileInfo(scratch.path()).canonicalFilePath() + "/repo";
        seedRepository(repository, false);
        const teams::Team team{.id = 1, .repository = repository, .integrationBranch = "main"};
        auto round = teams::planning::create(1, "main");
        const auto ready = team_git::preparePlanningCheckout(team, round, repository);
        QVERIFY2(ready.error.isEmpty(), qPrintable(ready.error));
        round.worktree = ready.worktree;
        round.baseCommit = ready.baseCommit;
        commitFile(repository, "product.cpp", "// unrelated change\n");
        const auto side = ref(repository, "HEAD");
        const QString draft = "# Plan\n";
        const auto written = team_git::writePlanningArtifact(team, round, draft);
        QVERIFY2(written.error.isEmpty(), qPrintable(written.error));
        const auto merge = output(
            round.worktree, {"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid",
                             "commit-tree", written.commit + "^{tree}", "-p", round.baseCommit,
                             "-p", side, "-m", "Unexpected merge"});
        QVERIFY(merge.has_value());
        git(round.worktree, {"reset", "--hard", merge->trimmed()});
        QVERIFY(!team_git::writePlanningArtifact(team, round, draft).error.isEmpty());
        QVERIFY(!team_git::planningArtifact(team, round).error.isEmpty());
        QCOMPARE(ref(round.worktree, "HEAD"), merge->trimmed());

        // A linear history may also hide unrelated changes by reverting them at the tip.
        git(round.worktree, {"reset", "--hard", written.commit});
        commitFile(round.worktree, "product.cpp", "// temporary change\n");
        git(round.worktree, {"rm", "--", "product.cpp"});
        git(round.worktree, {"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid",
                             "-c", "commit.gpgsign=false", "commit", "-qm", "Hide the change"});
        QVERIFY(!team_git::planningArtifact(team, round).error.isEmpty());
    }

    void verifiedPlanningMergeAllowsLeavingWithNarrowFetchButKeepsLocalChanges() {
        using namespace faifocode::daemon;
        QTemporaryDir scratch;
        QVERIFY(scratch.isValid());
        const auto repository = QFileInfo(scratch.path()).canonicalFilePath() + "/repo";
        seedRepository(repository);
        git(repository,
            {"config", "remote.origin.fetch", "+refs/heads/main:refs/remotes/origin/main"});
        teams::Team team{.id = 1, .repository = repository, .integrationBranch = "main"};
        auto round = teams::planning::create(1, "main");
        const auto ready = team_git::preparePlanningCheckout(team, round, repository);
        QVERIFY2(ready.error.isEmpty(), qPrintable(ready.error));
        round.worktree = ready.worktree;
        round.baseCommit = ready.baseCommit;
        const auto written = team_git::writePlanningArtifact(team, round, "# Planning\n");
        QVERIFY2(written.error.isEmpty(), qPrintable(written.error));
        round.commit = written.commit;
        git(round.worktree, {"push", "origin", "HEAD:refs/heads/" + round.branch(team.id)});
        QVERIFY(ref(repository, "refs/remotes/origin/" + round.branch(team.id)).isEmpty());
        QVERIFY(!team_git::prepareLeaderCheckout(team, round.worktree).error.isEmpty());

        // Simulate the host's verified squash merge. Its hash differs from the Planning head.
        commitFile(repository, "squashed.md", "# Planning\n");
        git(repository, {"push", "origin", "main"});
        round.mergeCommit = ref(repository, "HEAD");
        round.state = teams::planning::State::merged;
        team.planningRounds.append(round);

        commitFile(round.worktree, round.path(), "# Unpublished extension\n");
        QVERIFY(!team_git::prepareLeaderCheckout(team, round.worktree).error.isEmpty());
        team_git::removeMergedPlanningCheckout(team, round);
        QVERIFY(QFileInfo::exists(round.worktree));
        git(round.worktree, {"reset", "--hard", round.commit});
        QFile dirty(QDir(round.worktree).filePath("draft.md"));
        QVERIFY(dirty.open(QIODevice::WriteOnly));
        dirty.close();
        QVERIFY(!team_git::prepareLeaderCheckout(team, round.worktree).error.isEmpty());
        QVERIFY(dirty.remove());

        const auto switched = team_git::prepareLeaderCheckout(team, round.worktree);
        QVERIFY2(switched.error.isEmpty(), qPrintable(switched.error));
        QCOMPARE(branch(switched.worktree), team_git::leaderBranch(team.id));
        team_git::removeMergedPlanningCheckout(team, round);
        QVERIFY(!QFileInfo::exists(round.worktree));
        QCOMPARE(ref(repository, round.branch(team.id)), round.commit);
    }

    void anOfflineDraftCanPinItsFirstCompatibleHostedOrigin() {
#ifdef Q_OS_UNIX
        using namespace faifocode::daemon;
        QTemporaryDir scratch;
        QVERIFY(scratch.isValid());
        const auto root = QFileInfo(scratch.path()).canonicalFilePath();
        const auto repository = root + "/repo";
        seedRepository(repository, false);
        const teams::Team team{.id = 1, .repository = repository, .integrationBranch = "main"};
        auto round = teams::planning::create(1, "main");
        const auto offline = team_git::preparePlanningCheckout(team, round, repository);
        QVERIFY2(offline.error.isEmpty(), qPrintable(offline.error));
        QVERIFY(offline.repositoryId.isEmpty());
        round.worktree = offline.worktree;
        round.baseCommit = offline.baseCommit;
        const auto written = team_git::writePlanningArtifact(team, round, "# Plan offline\n");
        QVERIFY2(written.error.isEmpty(), qPrintable(written.error));

        // Report a hosted identity but fetch through a local origin. No network access.
        const auto realGit = QStandardPaths::findExecutable("git");
        QVERIFY(!realGit.isEmpty());
        const auto path = qgetenv("PATH");
        const auto restore = qScopeGuard([&] { qputenv("PATH", path); });
        QFile shim(root + "/git");
        QVERIFY(shim.open(QIODevice::WriteOnly));
        shim.write("#!/bin/sh\n"
                   "case \"$2/$3\" in\n"
                   "remote/get-url) printf '%s\\n' https://github.com/example/planning.git ;;\n"
                   "*) exec \"$FAIFO_PLANNING_FIXTURE_GIT\" \"$@\" ;;\n"
                   "esac\n");
        shim.close();
        QVERIFY(shim.setPermissions(QFileDevice::ReadOwner | QFileDevice::ExeOwner));
        const auto restoreGit = qScopeGuard([] { qunsetenv("FAIFO_PLANNING_FIXTURE_GIT"); });
        qputenv("FAIFO_PLANNING_FIXTURE_GIT", realGit.toUtf8());
        qputenv("PATH", root.toUtf8() + ':' + path);

        const auto unrelated = root + "/unrelated";
        seedRepository(unrelated, false);
        git(unrelated, {"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid", "-c",
                        "commit.gpgsign=false", "commit", "--amend", "--allow-empty", "-qm",
                        "Unrelated root"});
        git(repository, {"remote", "add", "origin", unrelated});
        const auto rejected = team_git::preparePlanningCheckout(team, round, round.worktree);
        QVERIFY2(rejected.error.isEmpty(), qPrintable(rejected.error));
        QVERIFY(rejected.repositoryId.isEmpty());

        const auto remote = root + "/remote.git";
        git(repository, {"clone", "--bare", repository, remote});
        git(repository, {"remote", "set-url", "origin", remote});
        const auto pinned = team_git::preparePlanningCheckout(team, round, round.worktree);
        QVERIFY2(pinned.error.isEmpty(), qPrintable(pinned.error));
        QCOMPARE(pinned.repositoryId,
                 teams::completion::repositoryId("https://github.com/example/planning.git"));
        QCOMPARE(pinned.worktree, round.worktree);
        QCOMPARE(pinned.baseCommit, round.baseCommit);
        QCOMPARE(ref(round.worktree, "HEAD"), written.commit);
        // The marker is durable even if the team journal has not recorded the pin yet.
        QCOMPARE(team_git::preparePlanningCheckout(team, round, round.worktree).repositoryId,
                 pinned.repositoryId);
#endif
    }

    void managedPlanningRefusesAPathSymlink() {
#ifdef Q_OS_UNIX
        using namespace faifocode::daemon;
        QTemporaryDir scratch;
        QVERIFY(scratch.isValid());
        const auto root = QFileInfo(scratch.path()).canonicalFilePath();
        const auto repository = QDir(root).filePath("repo");
        const auto outside = QDir(root).filePath("outside");
        QVERIFY(QDir().mkdir(outside));
        seedRepository(repository, false);
        const teams::Team team{.id = 1, .repository = repository, .integrationBranch = "main"};
        auto round = teams::planning::create(1, "main");
        const auto ready = team_git::preparePlanningCheckout(team, round, repository);
        QVERIFY2(ready.error.isEmpty(), qPrintable(ready.error));
        round.worktree = ready.worktree;
        round.baseCommit = ready.baseCommit;
        QVERIFY(QFile::link(outside, QDir(round.worktree).filePath("docs")));
        QVERIFY(!team_git::writePlanningArtifact(team, round, "# Planning\n").error.isEmpty());
        QVERIFY(QDir(outside).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty());
        QCOMPARE(ref(round.worktree, "HEAD"), ready.baseCommit);
#endif
    }

    void planningAuthorToolBindsTheLeaderAndReplaysWithoutAnotherCommit() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        seedRepository(repo);
        const auto created = create(fixture, repo, {}, true);
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const auto team = created.value("team").toObject();
        const auto id = team.value("planning_round").toObject().value("id").toString();
        const auto leader = leaderOf(created);
        QVERIFY(!id.isEmpty());
        QTRY_COMPARE(executionOf(fixture, leader).contextRevision, 2);
        const auto path = executionOf(fixture, leader).worktreePath;
        QCOMPARE(branch(path), team.value("leader_branch").toString());
        const auto call = [&](const QString& token, const QJsonObject& body) {
            const auto reply = std::make_shared<std::optional<QJsonObject>>();
            fixture.host->handleAgentCommandDeferred(
                token, "agents.team_planning_write", body,
                [reply](const auto& value) { *reply = value; });
            return QTest::qWaitFor([reply] { return reply->has_value(); }, 10000) ? **reply
                                                                                  : QJsonObject{};
        };
        const QJsonObject write{{"round_id", id},
                                {"expected_revision", 0},
                                {"request_id", "draft-1"},
                                {"markdown", "# Planning\n"}};
        QCOMPARE(call(QStringLiteral("not-an-agent"), write).value("error_code").toString(),
                 QStringLiteral("forbidden"));
        const auto token = fixture.host->agentToken(leader);
        auto spoof = write;
        spoof.insert("actor", "user");
        QCOMPARE(call(token, spoof).value("error_code").toString(),
                 QStringLiteral("invalid_payload"));
        // Git writes the plan off the event loop and the journal records it afterwards.
        QStringList whileSaving;
        const auto saving = std::make_shared<std::optional<QJsonObject>>();
        fixture.host->handleAgentCommandDeferred(token, "agents.team_planning_write", write,
                                                 [saving](const auto& value) { *saving = value; });
        whileSaving = fixture.host->updateBlockers();
        QTRY_VERIFY_WITH_TIMEOUT(saving->has_value(), 10000);
        const auto drafted = **saving;
        QVERIFY2(drafted.value("ok").toBool(), qPrintable(text(drafted)));
        QVERIFY2(whileSaving.contains("A team plan is being saved."),
                 qPrintable(whileSaving.join(u' ')));
        QVERIFY(!fixture.host->updateBlockers().contains("A team plan is being saved."));
        QCOMPARE(drafted.value("commit").toString(), ref(path, "HEAD"));
        QCOMPARE(drafted.value("revision").toInteger(), 1);
        const auto planLink = drafted.value("plan_link").toString();
        QVERIFY(planLink.startsWith("[Plan](<file:") && planLink.endsWith(">)"));
        const auto destination = QUrl(planLink.mid(8, planLink.size() - 10)).toLocalFile();
        QVERIFY(QFileInfo(destination).isFile());
        QCOMPARE(
            QFileInfo(destination).canonicalFilePath(),
            QFileInfo(QDir(path).filePath("docs/team-plans/" + id + ".md")).canonicalFilePath());
        QCOMPARE(call(token, write), drafted);
        auto changed = write;
        changed.insert("markdown", "# Different plan\n");
        QCOMPARE(call(token, changed).value("error_code").toString(),
                 QStringLiteral("planning_conflict"));
        QCOMPARE(ref(path, "HEAD"), drafted.value("commit").toString());
        // An update that already holds the engine lets Git write no plan.
        QVERIFY2(fixture.host->holdForUpdate(),
                 qPrintable(fixture.host->updateBlockers().join(u' ')));
        auto next = write;
        next.insert("expected_revision", 1);
        next.insert("request_id", "draft-2");
        next.insert("markdown", "# Next plan\n");
        QCOMPARE(call(token, next).value("error_code").toString(),
                 QStringLiteral("daemon_restarting"));
        QCOMPARE(ref(path, "HEAD"), drafted.value("commit").toString());
        fixture.host->releaseUpdateHold();
        const auto teamId = team.value("id");
        const auto desktop = [&](const QString& op, const QJsonObject& args,
                                 const QString& client = "desktop-test") {
            auto payload = args;
            payload.insert("team_id", teamId);
            return fixture.host->handleCommand(request(op, payload), client);
        };
        const auto list = desktop("team.planning.list", {{"limit", 1}});
        QCOMPARE(list.value("rounds").toArray().size(), 1);
        QVERIFY(!list.value("has_more").toBool());
        const auto audit = desktop("team.planning.get", {{"round_id", id}, {"limit", 1}});
        QVERIFY(audit.value("ok").toBool());
        QCOMPARE(audit.value("updates").toArray().first().toObject().value("kind").toString(),
                 QStringLiteral("planning_draft"));
        QVERIFY(!audit.value("round").toObject().contains("repository"));
        QVERIFY(!desktop("team.planning.list", {}, "cloud-control-v2").value("ok").toBool());
        const auto artifact = std::make_shared<std::optional<QJsonObject>>();
        fixture.host->handleCommandDeferred(
            request("team.planning.artifact.get",
                    {{"team_id", teamId}, {"round_id", id}, {"expected_revision", 1}}),
            "desktop-test", [artifact](const auto& value) { *artifact = value; });
        QTRY_VERIFY(artifact->has_value());
        QVERIFY2(artifact->value().value("ok").toBool(), qPrintable(text(artifact->value())));
        QCOMPARE(artifact->value().value("markdown").toString(), QStringLiteral("# Planning\n"));
        QVERIFY(artifact->value().value("read_only").toBool());
    }

    void planningMergeAdapterFencesHeadAndRechecksHostTarget() {
#ifdef Q_OS_UNIX
        using namespace faifocode::daemon;
        QTemporaryDir scratch;
        QVERIFY(scratch.isValid());
        const auto root = QFileInfo(scratch.path()).canonicalFilePath();
        const auto repository = QDir(root).filePath("repo");
        seedRepository(repository, false);
        const teams::Team team{.id = 1, .repository = repository, .integrationBranch = "main"};
        auto round = teams::planning::create(1, "main");
        const auto ready = team_git::preparePlanningCheckout(team, round, repository);
        QVERIFY2(ready.error.isEmpty(), qPrintable(ready.error));
        round.worktree = ready.worktree;
        round.baseCommit = ready.baseCommit;
        const auto artifact = team_git::writePlanningArtifact(team, round, "# Planning\n");
        QVERIFY2(artifact.error.isEmpty(), qPrintable(artifact.error));
        round.commit = artifact.commit;
        round.scopeCommit = round.commit;
        round.reviewedCommit = round.commit;
        round.author = "leader";
        round.reviewer = "reviewer";
        round.reviewRequest = "review-request";
        round.pullRequest = "https://github.com/example/planning/pull/4";
        git(repository, {"remote", "add", "origin", "https://github.com/example/planning.git"});
        round.repositoryId = teams::completion::repositoryId(round.pullRequest);

        const auto answer = [&](const QString& headRepo, const QString& target, bool merged,
                                const QString& sha = {}) {
            return QJsonDocument(QJsonObject{{"html_url", round.pullRequest},
                                             {"state", merged ? "closed" : "open"},
                                             {"merged", merged},
                                             {"merge_commit_sha", QString(40, u'f')},
                                             {"base",
                                              QJsonObject {
                                                  {"ref", target},
                                                  { "repo",
                                                    QJsonObject {
                                                        {"full_name", "example/planning"}
                                                    } }
                                              }},
                                             { "head",
                                               QJsonObject {
                                                   {"ref", round.branch(team.id)},
                                                   {"sha", sha.isEmpty() ? round.commit : sha},
                                                   { "repo",
                                                     QJsonObject {
                                                         { "full_name",
                                                           headRepo }
                                                     } }
                                               } }})
                .toJson();
        };
        const auto localFile = [&](const QString& name) { return QDir(root).filePath(name); };
        const auto save = [&](const QString& name, const QByteArray& value) {
            QFile file(localFile(name));
            return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
                   file.write(value) == value.size();
        };
        QVERIFY(save("open.json", answer("fork/planning", "main", false)));
        QVERIFY(save("gh",
                     "#!/bin/sh\n"
                     "root=$(dirname \"$0\")\n"
                     "[ \"$1/$2/$3/$4\" = api/--hostname/github.com/--method ] || exit 1\n"
                     "case \"$5\" in\n"
                     "PUT) [ \"$6/$7/$8\" = \"repos/example/planning/pulls/4/merge/-f/sha=$(cat "
                     "\"$root/sha\")\" ] || exit 3\n"
                     "     printf '%s\\n' \"$*\" > \"$root/put\"\n"
                     "     cp \"$root/after.json\" \"$root/open.json\" || exit 4\n"
                     "     [ ! -f \"$root/reject\" ] || exit 1\n"
                     "     printf '{\"merged\":true}\\n' ;;\n"
                     "GET) cat \"$root/open.json\" ;;\n"
                     "*) exit 1 ;;\n"
                     "esac\n"));
        QVERIFY(
            QFile::setPermissions(localFile("gh"), QFileDevice::ReadOwner | QFileDevice::ExeOwner));
        const auto path = qgetenv("PATH");
        const auto restorePath = qScopeGuard([&] { qputenv("PATH", path); });
        qputenv("PATH", root.toUtf8() + ':' + path);
        const auto mergePlan = [&] {
            return team_git::submitPlanningMerge(team, round,
                                                 team_git::readPlanningMergePreflight(team, round));
        };
        const auto fork = mergePlan();
        QVERIFY(!teams::planning::matches(round, team.id, fork));
        QVERIFY(!QFileInfo::exists(localFile("put")));
        QVERIFY(save("open.json", answer("example/planning", "other", false)));
        QVERIFY(!teams::planning::matches(round, team.id, mergePlan()));
        QVERIFY(!QFileInfo::exists(localFile("put")));
        QVERIFY(save("sha", round.commit.toUtf8()));
        const QString movedHead(40, u'e');
        QVERIFY(save("open.json", answer("example/planning", "main", false, movedHead)));
        QVERIFY(!teams::planning::matches(round, team.id, mergePlan()));
        QVERIFY(!QFileInfo::exists(localFile("put")));

        QVERIFY(save("open.json", answer("example/planning", "main", false)));
        QVERIFY(save("after.json", answer("example/planning", "main", false, movedHead)));
        QVERIFY(save("reject", {}));
        const auto rejected = mergePlan();
        QVERIFY(rejected.mergeRequested);
        QCOMPARE(rejected.head, movedHead);
        QVERIFY(!rejected.error.isEmpty());
        QVERIFY(QFile::remove(localFile("put")));
        QVERIFY(QFile::remove(localFile("reject")));

        QVERIFY(save("open.json", answer("example/planning", "main", false)));
        QVERIFY(save("after.json", answer("example/planning", "other", true)));
        const auto retargeted = mergePlan();
        QVERIFY(retargeted.mergeRequested);
        QCOMPARE(retargeted.baseBranch, QStringLiteral("other"));
        QCOMPARE(retargeted.state, QStringLiteral("merged"));
        QVERIFY(!teams::planning::matches(round, team.id, retargeted));
        QVERIFY(QFile::remove(localFile("put")));

        QVERIFY(save("open.json", answer("example/planning", "main", false)));
        QVERIFY(save("after.json", answer("example/planning", "main", true)));
        const auto merged = mergePlan();
        QVERIFY2(teams::planning::matches(round, team.id, merged), qPrintable(merged.error));
        QCOMPARE(merged.state, QStringLiteral("merged"));
        QVERIFY(merged.mergeRequested);
        QVERIFY(QFile::remove(localFile("put")));
        const auto replayed = mergePlan();
        QCOMPARE(replayed.state, QStringLiteral("merged"));
        QVERIFY(!replayed.mergeRequested);
        QVERIFY(!QFileInfo::exists(localFile("put")));
#endif
    }

    void creationAndPollingFastForwardIntegrationWithoutMovingATask() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        const QString publisher = fixture.directory.filePath("publisher");
        seedRepository(repo);
        clonePublisher(repo, publisher);
        git(repo, {"branch", "release/team"});
        git(repo, {"branch", "feat/already-assigned"});
        const QString original = ref(repo, "HEAD");

        commitFile(publisher, "remote-first", "one");
        git(publisher, {"push", "-q", "origin", "release/team"});
        const auto created = create(fixture, repo);
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QTRY_COMPARE(ref(repo, "refs/heads/release/team"), ref(publisher, "HEAD"));
        QTRY_COMPARE(executionOf(fixture, leader).contextRevision, 2);
        const QString checkout = executionOf(fixture, leader).worktreePath;
        QVERIFY(QFileInfo::exists(QDir(checkout).filePath("remote-first")));
        QCOMPARE(branch(checkout), leaderBranchOf(created));
        QCOMPARE(upstreamOf(checkout, leaderBranchOf(created)),
                 QStringLiteral("origin/release/team"));
        QCOMPARE(QFileInfo(checkout).fileName(), "project-team-" + teamIdOf(created) + "-leader");

        commitFile(publisher, "remote-second", "two");
        git(publisher, {"push", "-q", "origin", "release/team"});
        syncIntegration(fixture);
        QTRY_COMPARE(ref(repo, "refs/heads/release/team"), ref(publisher, "HEAD"));
        QCOMPARE(ref(repo, "refs/remotes/origin/release/team"), ref(publisher, "HEAD"));
        QCOMPARE(ref(repo, "refs/heads/feat/already-assigned"), original);
        QCOMPARE(ref(repo, "HEAD"), original);
        QCOMPARE(executionOf(fixture, leader).contextRevision, 2);
        // The same job then fast-forwards the leader's own branch. Git writes the files before
        // it moves the branch, so wait for the branch.
        QTRY_COMPARE(ref(checkout, "HEAD"), ref(publisher, "HEAD"));
        QVERIFY(QFileInfo::exists(QDir(checkout).filePath("remote-second")));
    }

    // A task starts from origin's integration branch. Neither the leader's checkout nor the
    // user's own checkout of the local integration branch holds an assignment up.
    void assignmentStartsFromOriginWhateverTheLocalCheckoutsHold() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        const QString publisher = fixture.directory.filePath("publisher");
        seedRepository(repo);
        clonePublisher(repo, publisher);
        const auto created = create(fixture, repo);
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QTRY_COMPARE(executionOf(fixture, leader).contextRevision, 2);
        const QString checkout = executionOf(fixture, leader).worktreePath;
        const QString leaderHead = ref(checkout, "HEAD");
        const QJsonObject team = created.value("team").toObject();
        const QString teamId = team.value("id").toString();
        const QString developer =
            team.value("members").toArray().at(1).toObject().value("session_id").toString();
        for (const QString title : {"Cart", "Checkout", "Refund"}) {
            const auto task = fixture.host->handleCommand(
                request("team.task.create", {{"team_id", teamId}, {"title", title}}),
                "desktop-test");
            QVERIFY2(task.value("ok").toBool(), qPrintable(text(task)));
        }

        const auto assign = [&](const QString& taskId) {
            const auto reply = std::make_shared<QJsonObject>();
            fixture.host->handleCommandDeferred(
                request("team.task.assign",
                        {{"team_id", teamId}, {"task_id", taskId}, {"owner", developer}}),
                "desktop-test", [reply](const QJsonObject& result) { *reply = result; });
            if (!QTest::qWaitFor([reply] { return !reply->isEmpty(); }, 10000))
                return QJsonObject{};
            return *reply;
        };

        commitFile(publisher, "before-assignment", "one");
        git(publisher, {"push", "-q", "origin", "release/team"});
        const auto assigned = assign("T-1");
        QVERIFY2(assigned.value("ok").toBool(), qPrintable(text(assigned)));
        QCOMPARE(assigned.value("task").toObject().value("base_commit").toString(),
                 ref(publisher, "HEAD"));
        // An assignment does not move the leader's checkout; its next turn does.
        QCOMPARE(ref(checkout, "HEAD"), leaderHead);

        // The user works on the local integration branch in a checkout of their own.
        const QString mine = fixture.directory.filePath("mine");
        git(repo, {"worktree", "add", "--", mine, "release/team"});
        const QString userHead = ref(mine, "HEAD");
        QFile local(QDir(mine).filePath("local"));
        QVERIFY(local.open(QIODevice::WriteOnly));
        QCOMPARE(local.write("pending"), 7);
        local.close();
        QFile leaderEdit(QDir(checkout).filePath("draft"));
        QVERIFY(leaderEdit.open(QIODevice::WriteOnly));
        leaderEdit.close();
        commitFile(publisher, "after-assignment", "two");
        git(publisher, {"push", "-q", "origin", "release/team"});
        const auto second = assign("T-2");
        QVERIFY2(second.value("ok").toBool(), qPrintable(text(second)));
        const auto task = second.value("task").toObject();
        QCOMPARE(task.value("base_commit").toString(), ref(publisher, "HEAD"));
        QCOMPARE(ref(repo, "refs/heads/" + task.value("branch").toString()),
                 ref(publisher, "HEAD"));
        QCOMPARE(ref(mine, "HEAD"), userHead);
        QVERIFY(local.exists());
        QVERIFY(leaderEdit.exists());

        // An assignment that cannot fetch says so to whoever asked; the leader's own checkout is
        // not what failed, and its conversation is not marked.
        const auto marks = fixture.count(leader, "conversation.checkout_blocked");
        git(repo, {"remote", "set-url", "origin", repo + "-offline.git"});
        const auto refused = assign("T-3");
        QVERIFY(!refused.value("ok").toBool());
        QVERIFY2(text(refused).contains("release/team"), qPrintable(text(refused)));
        QCOMPARE(fixture.count(leader, "conversation.checkout_blocked"), marks);
    }

    void unsafeIntegrationUpdatesLeaveTheCheckoutAndRunTheTurn_data() {
        QTest::addColumn<QString>("condition");
        QTest::addColumn<QString>("reason");
        QTest::newRow("colliding file") << QStringLiteral("collision") << QStringLiteral("collide");
        QTest::newRow("ahead") << QStringLiteral("ahead") << QStringLiteral("commits outside");
        QTest::newRow("diverged") << QStringLiteral("diverged")
                                  << QStringLiteral("commits outside");
        QTest::newRow("merge conflict")
            << QStringLiteral("conflict") << QStringLiteral("Finish or abort");
    }

    // An update that would lose or overwrite something in the leader's checkout is not made, but
    // the leader's turn still runs there and is told why, instead of failing until the checkout
    // is cleaned.
    void unsafeIntegrationUpdatesLeaveTheCheckoutAndRunTheTurn() {
        QFETCH(QString, condition);
        QFETCH(QString, reason);
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        const QString publisher = fixture.directory.filePath("publisher");
        seedRepository(repo);
        clonePublisher(repo, publisher);
        const auto created = create(fixture, repo, "Ship the cart");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QTRY_COMPARE(executionOf(fixture, leader).contextRevision, 2);
        QTRY_COMPARE(fixture.count(leader, "turn.completed"), 1);
        const auto initial = executionOf(fixture, leader);
        const QString checkout = initial.worktreePath;
        const QString original = ref(checkout, "HEAD");
        if (condition == "collision") {
            // The leader wrote a file that integration now adds as well.
            QFile local(QDir(checkout).filePath("same-file"));
            QVERIFY(local.open(QIODevice::WriteOnly));
            QCOMPARE(local.write("leader's plan"), 13);
            local.close();
        } else {
            commitFile(checkout, "same-file", "local");
        }
        if (condition != "ahead") {
            commitFile(publisher, "same-file", "remote");
            git(publisher, {"push", "-q", "origin", "release/team"});
        }
        if (condition == "conflict") {
            git(checkout, {"fetch", "-q", "origin", "release/team"});
            QVERIFY(!output(checkout,
                            {"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid",
                             "merge", "--no-edit", "origin/release/team"}));
            QCOMPARE(ref(checkout, "MERGE_HEAD"), ref(publisher, "HEAD"));
        }
        const QString localHead = ref(checkout, "HEAD");
        const auto state = output(checkout, {"status", "--porcelain"});
        if (condition != "collision")
            QVERIFY(localHead != original);
        syncIntegration(fixture);
        // The fetch is over once the idle leader followed it, or could not.
        QTRY_COMPARE(fixture.count(leader, "conversation.checkout_blocked"), 1);
        const auto ran = turn(fixture, leader, initial.contextRevision);
        QVERIFY2(ran.value("ok").toBool(), qPrintable(text(ran)));
        QCOMPARE(ref(checkout, "HEAD"), localHead);
        QCOMPARE(output(checkout, {"status", "--porcelain"}), state);
        QCOMPARE(ref(checkout, "refs/remotes/origin/release/team"), ref(publisher, "HEAD"));
        QCOMPARE(executionOf(fixture, leader).worktreePath, checkout);
        QTRY_COMPARE(fixture.count(leader, "turn.completed"), 2);
        const auto notices = fixture.payloads(leader, "conversation.checkout_blocked");
        QCOMPARE(notices.size(), 1);
        QVERIFY(notices.first().value("turn_runs").toBool());
        QVERIFY2(notices.first().value("reason").toString().contains(reason),
                 qPrintable(text(notices.first())));
        if (condition == "collision")
            QVERIFY(notices.first().value("reason").toString().contains("same-file"));
        // The leader reads why, and where its notes belong.
        const auto log = QString::fromUtf8(logText(fixture.claudeLog));
        QVERIFY(log.contains("your checkout was not updated to the integration branch"));
        QVERIFY(log.contains("team_plan_write"));
    }

    // Files the leader left in its checkout move along with integration when nothing collides.
    void anUntrackedFileFollowsTheLeadersCheckout() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        const QString publisher = fixture.directory.filePath("publisher");
        seedRepository(repo);
        clonePublisher(repo, publisher);
        const auto created = create(fixture, repo, "Ship the cart");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QTRY_COMPARE(executionOf(fixture, leader).contextRevision, 2);
        QTRY_COMPARE(fixture.count(leader, "turn.completed"), 1);
        const auto initial = executionOf(fixture, leader);
        const QString checkout = initial.worktreePath;
        QVERIFY(QDir(checkout).mkpath("docs"));
        QFile notes(QDir(checkout).filePath("docs/module-map.md"));
        QVERIFY(notes.open(QIODevice::WriteOnly));
        QCOMPARE(notes.write("# Map\n"), 6);
        notes.close();
        commitFile(publisher, "integrated", "remote");
        git(publisher, {"push", "-q", "origin", "release/team"});
        syncIntegration(fixture);
        QTRY_COMPARE(ref(checkout, "HEAD"), ref(publisher, "HEAD"));
        const auto ran = turn(fixture, leader, initial.contextRevision);
        QVERIFY2(ran.value("ok").toBool(), qPrintable(text(ran)));
        QCOMPARE(ref(checkout, "HEAD"), ref(publisher, "HEAD"));
        QVERIFY(notes.exists());
        QTRY_COMPARE(fixture.count(leader, "turn.completed"), 2);
        QCOMPARE(fixture.count(leader, "conversation.checkout_blocked"), 0);
        QVERIFY(!QString::fromUtf8(logText(fixture.claudeLog))
                     .contains("your checkout was not updated to the integration branch"));
    }

    void taskDiffUsesTheRemoteMergeBaseWhenTheLocalBranchLags() {
        const QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString repo = root.filePath("project");
        const QString publisher = root.filePath("publisher");
        seedRepository(repo);
        clonePublisher(repo, publisher);
        git(repo, {"branch", "release/team"});
        const QString original = ref(repo, "HEAD");
        commitFile(publisher, "integration-change", "already integrated");
        git(publisher, {"push", "-q", "origin", "release/team"});
        commitFile(publisher, "task-change", "review this");
        git(publisher, {"push", "-q", "origin", "HEAD:refs/heads/feat/cart"});
        git(repo, {"fetch", "-q", "origin"});
        git(repo, {"branch", "feat/cart", "origin/feat/cart"});

        namespace teams = faifocode::daemon::teams;
        const teams::Team team{.repository = repo, .integrationBranch = "release/team"};
        const teams::Task task{
            .branch = "feat/cart", .baseCommit = original, .headCommit = ref(publisher, "HEAD")};
        const auto diff = faifocode::daemon::team_git::taskDiff(team, task);
        QVERIFY(diff);
        QCOMPARE(diff->files, (QStringList{"task-change"}));
        QVERIFY(diff->diff.contains("review this"));
        QCOMPARE(ref(repo, "refs/heads/release/team"), original);
    }

    void theLeaderUsesTheConfiguredBranchAtCreationAndTurnStart() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        seedRepository(repo);
        const auto created = create(fixture, repo, "Ship the cart");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QVERIFY(!leader.isEmpty());
        QTRY_COMPARE(executionOf(fixture, leader).contextRevision, 2);
        const auto initial = executionOf(fixture, leader);
        QCOMPARE(initial.contextRevision, 2);
        QCOMPARE(branch(initial.worktreePath), leaderBranchOf(created));
        QCOMPARE(ref(initial.worktreePath, "HEAD"), ref(repo, "refs/remotes/origin/release/team"));
        QCOMPARE(branch(repo), QStringLiteral("main"));
        QTRY_COMPARE(fixture.count(leader, "turn.completed"), 1);

        git(initial.worktreePath, {"switch", "--detach"});
        const auto next = turn(fixture, leader, initial.contextRevision);
        QVERIFY2(next.value("ok").toBool(), qPrintable(text(next)));
        const auto selected = executionOf(fixture, leader);
        QVERIFY(selected.worktreePath != initial.worktreePath);
        QCOMPARE(branch(selected.worktreePath), leaderBranchOf(created));
        QCOMPARE(branch(repo), QStringLiteral("main"));
        QTRY_VERIFY(!QFileInfo::exists(initial.worktreePath));
        QTRY_COMPARE(fixture.count(leader, "turn.completed"), 2);

        const QString other = fixture.directory.filePath("other");
        seedRepository(other);
        QCOMPARE(switchTo(fixture, leader, other).value("error_code").toString(),
                 QStringLiteral("team_integration_locked"));

        const QString ordinary = fixture.start("codex", "Ordinary conversation", {}, repo);
        QVERIFY(!ordinary.isEmpty());
        QTRY_COMPARE(fixture.count(ordinary, "turn.completed"), 1);
        const auto moved = switchTo(fixture, ordinary, other);
        QVERIFY2(moved.value("ok").toBool(), qPrintable(text(moved)));
        QCOMPARE(branch(other), QStringLiteral("main"));
    }

    void aDirtyOrUnpublishedCheckoutBlocksTheTurn_data() {
        QTest::addColumn<bool>("dirty");
        QTest::newRow("untracked file") << true;
        QTest::newRow("unpublished commit") << false;
    }

    void aDirtyOrUnpublishedCheckoutBlocksTheTurn() {
        QFETCH(bool, dirty);
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        seedRepository(repo);
        const auto created = create(fixture, repo);
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QVERIFY(!leader.isEmpty());
        QTRY_COMPARE(executionOf(fixture, leader).contextRevision, 2);
        const auto initial = executionOf(fixture, leader);
        const QString checkout = initial.worktreePath;
        git(checkout, {"switch", "-c", "topic"});
        QFile pending(checkout + "/pending");
        if (dirty) {
            QVERIFY(pending.open(QIODevice::WriteOnly));
            QCOMPARE(pending.write("my edits"), 8);
            pending.close();
        } else {
            git(checkout,
                {"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid", "-c",
                 "commit.gpgsign=false", "commit", "-qm", "private", "--allow-empty"});
        }
        const auto head = output(checkout, {"rev-parse", "HEAD"});
        const auto refused = turn(fixture, leader, initial.contextRevision);
        QCOMPARE(refused.value("error_code").toString(), QStringLiteral("team_checkout_blocked"));
        const auto localError = refused.value("error_message").toString();
        const QString action =
            dirty ? QStringLiteral("uncommitted") : QStringLiteral("unpublished");
        QVERIFY(localError.contains(action));
        QVERIFY(localError.contains(checkout));

        const auto remoteRefusal =
            turn(fixture, leader, initial.contextRevision, "cloud-control-v2");
        QCOMPARE(remoteRefusal.value("error_code").toString(),
                 QStringLiteral("team_checkout_blocked"));
        QCOMPARE(remoteRefusal.value("error_message").toString(),
                 QStringLiteral("The integration checkout is blocked."));
        const auto notices = fixture.payloads(leader, "conversation.checkout_blocked");
        QCOMPARE(notices.size(), 1);
        QVERIFY(!text(notices.first()).contains(QFileInfo(checkout).absolutePath()));
        const auto notice = notices.first().value("reason").toString();
        QVERIFY(notice.contains(action));
        QVERIFY(notice.contains(QFileInfo(checkout).fileName()));
        QCOMPARE(executionOf(fixture, leader).worktreePath, checkout);
        QCOMPARE(branch(checkout), QStringLiteral("topic"));
        QCOMPARE(output(checkout, {"rev-parse", "HEAD"}), head);
        QCOMPARE(pending.exists(), dirty);
        QCOMPARE(fixture.count(leader, "user.message"), 0);
    }

    void teamStartupWaitsForTheBranchInALocalRepository() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        seedRepository(repo, false);
        git(repo, {"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid", "-c",
                   "commit.gpgsign=false", "commit", "-qm", "private", "--allow-empty"});
        const auto primaryHead = output(repo, {"rev-parse", "HEAD"});
        QFile edits(repo + "/untracked");
        QVERIFY(edits.open(QIODevice::WriteOnly));
        QCOMPARE(edits.write("local work"), 10);
        edits.close();
        const auto created = create(fixture, repo, "Ship the cart");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        QCOMPARE(created.value("team").toObject().value("leader_integration_branch").toString(),
                 QStringLiteral("release/team"));
        const QString leader = leaderOf(created);
        QTRY_COMPARE(fixture.count(leader, "conversation.checkout_blocked"), 1);
        const auto notice = fixture.payloads(leader, "conversation.checkout_blocked").first();
        QVERIFY(!text(notice).contains(QFileInfo(repo).absolutePath()));
        QVERIFY(notice.value("reason").toString().contains(QFileInfo(repo).fileName()));
        QTRY_COMPARE(fixture.journal->agentMessagesTo(leader, 1, {"queued"}).size(), 1);
        QCOMPARE(fixture.count(leader, "user.message"), 0);
        QVERIFY(fixture.journal->agentMessagesTo(leader, 1, {"failed"}).isEmpty());
        fixture.restart();
        git(repo, {"branch", "release/team"});
        QTRY_COMPARE(fixture.count(leader, "turn.completed"), 1);
        QCOMPARE(fixture.count(leader, "user.message"), 1);
        QCOMPARE(fixture.journal->agentMessagesTo(leader, 1, {"delivered"}).size(), 1);
        QCOMPARE(branch(executionOf(fixture, leader).worktreePath), leaderBranchOf(created));
        QCOMPARE(ref(executionOf(fixture, leader).worktreePath, "HEAD"),
                 ref(repo, "refs/heads/release/team"));
        QCOMPARE(branch(repo), QStringLiteral("main"));
        QCOMPARE(output(repo, {"rev-parse", "HEAD"}), primaryHead);
        QVERIFY(edits.exists());
    }

    void aTeammatesMessageWaitsForChangesInTheLeadersCheckout() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        seedRepository(repo);
        const auto created = create(fixture, repo);
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QTRY_COMPARE(executionOf(fixture, leader).contextRevision, 2);
        const QString checkout = executionOf(fixture, leader).worktreePath;
        git(checkout, {"switch", "-c", "topic"});
        QFile pending(checkout + "/pending");
        QVERIFY(pending.open(QIODevice::WriteOnly));
        pending.close();
        const auto team = created.value("team").toObject();
        const auto developer = team.value("members").toArray().at(1).toObject();
        const auto sent = fixture.agents(developer.value("session_id").toString(), "agents.send",
                                         {{"to", "leader"}, {"text", "The cart is ready."}});
        QVERIFY2(sent.value("ok").toBool(), qPrintable(text(sent)));
        QTRY_COMPARE(fixture.count(leader, "conversation.checkout_blocked"), 1);
        QCOMPARE(fixture.journal->agentMessagesTo(leader, 1, {"queued"}).size(), 1);
        QVERIFY(fixture.journal->agentMessagesTo(leader, 1, {"failed"}).isEmpty());
        QCOMPARE(fixture.count(leader, "user.message"), 0);
        QVERIFY(pending.remove());
        QTRY_COMPARE(fixture.count(leader, "turn.completed"), 1);
        QCOMPARE(fixture.journal->agentMessagesTo(leader, 1, {"delivered"}).size(), 1);
        QCOMPARE(fixture.count(leader, "user.message"), 1);
    }

    void aLocalLeaderTurnWaitsForGitWithoutBlockingOtherCommands() {
#ifdef Q_OS_WIN
        QSKIP("The fixture wraps Git with a POSIX shell script.");
#else
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        seedRepository(repo);
        const QString gitPath = QStandardPaths::findExecutable("git");
        QVERIFY(!gitPath.isEmpty());
        QFile wrapper(fixture.directory.filePath("git"));
        QVERIFY(wrapper.open(QIODevice::WriteOnly));
        wrapper.write(
            "#!/bin/sh\n"
            "if [ \"$2 $3\" = 'worktree add' ]; then\n"
            "  : > \"$FAIFOCODE_TEST_WORKTREE_GATE.started\"\n"
            "  while [ ! -e \"$FAIFOCODE_TEST_WORKTREE_GATE.release\" ]; do sleep 0.1; done\n"
            "fi\n"
            "exec \"$FAIFOCODE_TEST_REAL_GIT\" \"$@\"\n");
        wrapper.close();
        QVERIFY(wrapper.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const QString gate = fixture.directory.filePath("checkout");
        const QByteArray oldPath = qgetenv("PATH");
        qputenv("PATH", fixture.directory.path().toUtf8() + ':' + oldPath);
        qputenv("FAIFOCODE_TEST_WORKTREE_GATE", gate.toUtf8());
        qputenv("FAIFOCODE_TEST_REAL_GIT", gitPath.toUtf8());
        QFile release(gate + ".release");
        const auto restore = qScopeGuard([&] {
            if (!release.exists())
                release.open(QIODevice::WriteOnly);
            qputenv("PATH", oldPath);
            qunsetenv("FAIFOCODE_TEST_WORKTREE_GATE");
            qunsetenv("FAIFOCODE_TEST_REAL_GIT");
        });
        QElapsedTimer elapsed;
        elapsed.start();
        const auto created = create(fixture, repo);
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        QVERIFY(elapsed.elapsed() < 5000);
        QTRY_VERIFY(QFileInfo::exists(gate + ".started"));
        const QString leader = leaderOf(created);
        QCOMPARE(executionOf(fixture, leader).contextRevision, 1);

        const QString endpoint =
            QDir::temp().filePath("kp-" + QUuid::createUuid().toString(QUuid::Id128).left(12));
        LocalIpcServer server(fixture.host.get(), endpoint, "test-token");
        QVERIFY2(server.listen(), qPrintable(server.errorString()));
        QByteArray buffer;
        QHash<QString, QJsonObject> replies;
        QLocalSocket socket;
        connect(&socket, &QLocalSocket::readyRead, &socket, [&] {
            buffer.append(socket.readAll());
            while (buffer.size() >= 4) {
                const auto size = qsizetype(qFromBigEndian<quint32>(buffer.constData()));
                if (buffer.size() - 4 < size)
                    break;
                const auto envelope = QJsonDocument::fromJson(buffer.mid(4, size)).object();
                buffer.remove(0, 4 + size);
                const auto correlation = envelope.value("correlation_id").toString();
                if (!correlation.isEmpty())
                    replies.insert(correlation, envelope.value("payload").toObject());
            }
        });
        socket.connectToServer(server.fullServerName());
        QTRY_COMPARE(socket.state(), QLocalSocket::ConnectedState);
        const auto send = [&](const QJsonObject& command) {
            socket.write(protocol::encodeFrame(command));
            return command.value("message_id").toString();
        };
        const auto hello =
            send(request("daemon.hello", {{"token", "test-token"}, {"client_id", "desktop-test"}}));
        QTRY_VERIFY(replies.value(hello).value("ok").toBool());

        const auto turnId = send(request(
            "session.start_turn",
            {{"prompt", "Check the checkout"}, {"expected_context_revision", 1}}, leader, 1));
        const auto listId = send(request("session.list"));
        QTRY_VERIFY(replies.value(listId).value("ok").toBool());
        QVERIFY2(!replies.contains(turnId), qPrintable(text(replies.value(turnId))));
        QCOMPARE(fixture.count(leader, "user.message"), 0);

        QVERIFY(release.open(QIODevice::WriteOnly));
        release.close();
        QTRY_VERIFY_WITH_TIMEOUT(replies.contains(turnId), 10000);
        QVERIFY2(replies.value(turnId).value("ok").toBool(),
                 qPrintable(text(replies.value(turnId))));
        QCOMPARE(executionOf(fixture, leader).contextRevision, 2);
        QCOMPARE(branch(executionOf(fixture, leader).worktreePath), leaderBranchOf(created));
        QTRY_COMPARE(fixture.count(leader, "turn.completed"), 1);
#endif
    }

    void aDecisionReplyWaitsForItsLeaderCheckoutThroughIpc_data() {
        QTest::addColumn<bool>("branchChangedBeforeRecovery");
        QTest::addColumn<bool>("changedBehindPreparation");
        QTest::newRow("same-checkout") << false << false;
        QTest::newRow("restart-on-another-branch") << true << false;
        QTest::newRow("changed-behind-a-preparation") << false << true;
    }

    void aDecisionReplyWaitsForItsLeaderCheckoutThroughIpc() {
        QFETCH(bool, branchChangedBeforeRecovery);
        QFETCH(bool, changedBehindPreparation);
        Fixture fixture;
        QVERIFY(fixture.open());
        const auto repo = fixture.directory.filePath("project");
        seedRepository(repo);
        const auto created = create(fixture, repo);
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const auto id = leaderOf(created);
        QVERIFY(!id.isEmpty());
        QTRY_COMPARE(executionOf(fixture, id).contextRevision, 2);
        const auto send = [&](const QString& type, const QJsonObject& payload) {
            return localOwnerRequest(fixture.host.get(), request(type, payload, id, 1));
        };
        QVERIFY(send("session.start_turn",
                     {{"prompt", "needs-approval"}, {"expected_context_revision", 2}})
                    .value("ok")
                    .toBool());
        QJsonArray pending;
        QTRY_VERIFY((pending = fixture.host
                                   ->handleCommand(request("session.pending_approvals", {}, id, 1),
                                                   "desktop-test")
                                   .value("pending_approvals")
                                   .toArray())
                        .size() == 1);
        const auto recorded = fixture.agents(
            id, "agents.request_user_decision",
            {{"summary", "Merge both fixture pull requests into integration?"},
             {"choices", QJsonArray{QJsonObject{{"id", "allow"},
                                                {"label", "Allow both merges"},
                                                {"reply", "Merge both fixture pull requests."}},
                                    QJsonObject{{"id", "decline"},
                                                {"label", "Decline"},
                                                {"reply", "Leave both pull requests open."}}}}});
        QVERIFY2(recorded.value("ok").toBool(), qPrintable(text(recorded)));
        QVERIFY(send("approval.resolve",
                     {{"approval_id", pending.first().toObject().value("approval_id")},
                      {"resolution", QJsonObject{{"decision", "accept"}}}})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE(fixture.count(id, "turn.completed"), 1);
        const QJsonObject choice{{"request_id", recorded.value("request_id")},
                                 {"revision", recorded.value("revision")},
                                 {"turn_sequence", 1},
                                 {"expected_context_revision", 2},
                                 {"choice_id", "allow"}};
        if (branchChangedBeforeRecovery) {
            connect(fixture.host.get(), &SessionHost::eventReady, this,
                    [&](const QJsonObject& event) {
                        if (event.value("event_type") == "user.message" &&
                            event.value("payload").toObject().contains("decision_reply"))
                            fixture.host.reset();
                    });
            // Not over IPC: a server must not outlive the host it serves.
            fixture.host->handleCommandDeferred(request("session.decision.answer", choice, id, 1),
                                                "desktop-test", [](const QJsonObject&) {});
            QTRY_VERIFY(!fixture.host);
            const auto stored = executionOf(fixture, id);
            QCOMPARE(stored.contextRevision, 2);
            QVERIFY(!fixture.journal->pendingDecisionLaunch(stored).isEmpty());
            git(stored.worktreePath, {"switch", "-c", "different-checkout-branch"});
            fixture.restart();
            QTRY_COMPARE(executionOf(fixture, id).state, "failed");
            QCOMPARE(executionOf(fixture, id).contextRevision, 2);
            QVERIFY(!logText(fixture.claudeLog).contains("Merge both fixture pull requests."));
            QCOMPARE(fixture.count(id, "user.message"), 2);
            QVERIFY(fixture.journal->pendingDecisionLaunch(executionOf(fixture, id)).isEmpty());
            return;
        }
        if (changedBehindPreparation) {
            const auto checkout = executionOf(fixture, id).worktreePath;
            CheckoutMover mover(
                fixture.host.get(), [&] { git(checkout, {"checkout", "-q", "--detach"}); }, 1);
            const auto refused = send("session.decision.answer", choice);
            QCOMPARE(mover.moves, 1);
            QVERIFY2(refused.value("error_code") == "stale_decision", qPrintable(text(refused)));
            QVERIFY(executionOf(fixture, id).contextRevision > 2);
            QCOMPARE(fixture.count(id, "user.message"), 1);
            QCOMPARE(fixture.count(id, "turn.completed"), 1);
            return;
        }
        const auto accepted = send("session.decision.answer", choice);
        QVERIFY2(accepted.value("ok").toBool(), qPrintable(text(accepted)));
        QVERIFY(send("session.decision.answer", choice).value("duplicate").toBool());
        QTRY_COMPARE(fixture.count(id, "turn.completed"), 2);
        QCOMPARE(fixture.payloads(id, "user.message").last().value("text").toString(),
                 "Merge both fixture pull requests.");
        QCOMPARE(fixture.count(id, "user.message"), 2);
        QCOMPARE(executionOf(fixture, id).contextRevision, 2);
    }

    // A leader that asks about its team decision shows the board's decision: its question,
    // context and choices. The owner's choice there answers the decision on the board, once.
    // The decision outlives the checkout its card was made in: a later context revision
    // leaves the card answerable, and the board still says whether it is open.
    void aTeamDecisionCardAnswersTheBoardDecision_data() {
        QTest::addColumn<bool>("moved");
        QTest::addColumn<QString>("closedFirst");
        QTest::newRow("same-checkout") << false << QString{};
        QTest::newRow("checkout-moved") << true << QString{};
        QTest::newRow("answered-on-board-then-moved") << true << QStringLiteral("answer");
        QTest::newRow("withdrawn-then-moved") << true << QStringLiteral("withdraw");
    }

    void aTeamDecisionCardAnswersTheBoardDecision() {
        QFETCH(bool, moved);
        QFETCH(QString, closedFirst);
        Fixture fixture;
        QVERIFY(fixture.open());
        const auto repo = fixture.directory.filePath("project");
        seedRepository(repo);
        const auto created = create(fixture, repo);
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const auto id = leaderOf(created);
        QVERIFY(!id.isEmpty());
        QTRY_COMPARE(executionOf(fixture, id).contextRevision, 2);
        const auto send = [&](const QString& type, const QJsonObject& payload) {
            return localOwnerRequest(fixture.host.get(), request(type, payload, id, 1));
        };
        QVERIFY(send("session.start_turn",
                     {{"prompt", "needs-approval"}, {"expected_context_revision", 2}})
                    .value("ok")
                    .toBool());
        QJsonArray pending;
        QTRY_VERIFY((pending = fixture.host
                                   ->handleCommand(request("session.pending_approvals", {}, id, 1),
                                                   "desktop-test")
                                   .value("pending_approvals")
                                   .toArray())
                        .size() == 1);
        const auto raised = fixture.agents(
            id, "agents.team_decision_raise",
            {{"question", "Which path takes Cinder Trail #93 to staging?"},
             {"context", "Review #93, merge it into integration, then cut release 0.3.4."},
             {"choices", QJsonArray{"Standard release flow", "Hotfix from staging"}},
             {"recommended", "Standard release flow"}});
        QVERIFY2(raised.value("ok").toBool(), qPrintable(text(raised)));
        QCOMPARE(fixture
                     .agents(id, "agents.request_user_decision",
                             {{"summary", "Pick"}, {"team_decision_id", "D-9"}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("invalid_payload"));
        // The summary names the decision: its own short choices give way to the board's.
        const auto recorded = fixture.agents(
            id, "agents.request_user_decision",
            {{"summary", "D-1: choose the path to staging"},
             {"choices", QJsonArray{QJsonObject{{"id", "a"}, {"label", "A"}, {"reply", "A"}},
                                    QJsonObject{{"id", "b"}, {"label", "B"}, {"reply", "B"}}}}});
        QVERIFY2(recorded.value("ok").toBool(), qPrintable(text(recorded)));
        QVERIFY(send("approval.resolve",
                     {{"approval_id", pending.first().toObject().value("approval_id")},
                      {"resolution", QJsonObject{{"decision", "accept"}}}})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE(fixture.count(id, "turn.completed"), 1);
        const auto card =
            fixture.payloads(id, "turn.completed").last().value("decision_request").toObject();
        QCOMPARE(card.value("team_decision_id").toString(), QStringLiteral("D-1"));
        QCOMPARE(card.value("summary").toString(),
                 QStringLiteral("Which path takes Cinder Trail #93 to staging?"));
        QCOMPARE(card.value("context").toString(),
                 QStringLiteral("Review #93, merge it into integration, then cut release 0.3.4."));
        const auto choices = card.value("choices").toArray();
        QCOMPARE(choices.size(), 2);
        QCOMPARE(choices.at(0).toObject().value("label").toString(),
                 QStringLiteral("Standard release flow"));
        QVERIFY(choices.at(0).toObject().value("recommended").toBool());
        QVERIFY(!choices.at(1).toObject().value("recommended").toBool());

        const auto openQuestion = [&] {
            for (const auto& value :
                 fixture.host->handleCommand(request("session.list"), "desktop-test")
                     .value("sessions")
                     .toArray())
                if (value.toObject().value("session_id").toString() == id)
                    return value.toObject().value("open_question").toObject();
            return QJsonObject{};
        };
        QCOMPARE(openQuestion().value("team_decision_id").toString(), QStringLiteral("D-1"));
        QCOMPARE(openQuestion().value("context"), card.value("context"));
        QCOMPARE(openQuestion().value("choices").toArray(), choices);
        QCOMPARE(openQuestion().value("expected_context_revision").toInteger(), 2);

        const QJsonObject choice{{"request_id", recorded.value("request_id")},
                                 {"revision", recorded.value("revision")},
                                 {"turn_sequence", 1},
                                 {"expected_context_revision", 2},
                                 {"choice_id", "choice-1"}};
        const auto teamId = teamIdOf(created);
        if (closedFirst == QStringLiteral("answer")) {
            const auto board = fixture.host->handleCommand(
                request("team.decision.answer", {{"team_id", teamId},
                                                 {"decision_id", "D-1"},
                                                 {"choice", "Hotfix from staging"}}),
                "desktop-test");
            QVERIFY2(board.value("ok").toBool(), qPrintable(text(board)));
        } else if (closedFirst == QStringLiteral("withdraw")) {
            const auto withdrawn = fixture.agents(id, "agents.team_decision_withdraw",
                                                  {{"decision_id", "D-1"}, {"reason", "moot"}});
            QVERIFY2(withdrawn.value("ok").toBool(), qPrintable(text(withdrawn)));
        }
        const auto window = [&] {
            return fixture.host->handleCommand(request("session.transcript_window", {}, id, 1),
                                               "desktop-test");
        };
        const auto cardRow = [&] {
            for (const auto& value : window().value("events").toArray()) {
                const auto payload = value.toObject().value("payload").toObject();
                if (payload.contains("decision_request"))
                    return payload;
            }
            return QJsonObject{};
        };
        if (moved) {
            QTRY_COMPARE(executionOf(fixture, id).state, "ready");
            QVERIFY(moveContext(fixture, id));
            fixture.restart();
            QVERIFY(executionOf(fixture, id).contextRevision > 2);
        }
        if (closedFirst == QStringLiteral("withdraw")) {
            QVERIFY(!openQuestion().contains("request_id"));
            QVERIFY(!cardRow().contains("decision_open"));
            const auto refused = send("session.decision.answer", choice);
            QCOMPARE(refused.value("error_code").toString(), QStringLiteral("stale_decision"));
            return;
        }
        if (closedFirst.isEmpty()) {
            // Both lists still offer the card, with the identity it was recorded with.
            QCOMPARE(openQuestion().value("team_decision_id").toString(), QStringLiteral("D-1"));
            QCOMPARE(openQuestion().value("expected_context_revision").toInteger(), 2);
            QVERIFY(cardRow().value("decision_open").toBool());
            QCOMPARE(window().value("active_decision_request_id"), recorded.value("request_id"));

            const auto current = executionOf(fixture, id).contextRevision;
            const QList<std::pair<QString, QJsonValue>> mismatches{
                {"request_id", "00000000-0000-4000-8000-000000000000"},
                {"revision", 7},
                {"turn_sequence", 2},
                {"expected_context_revision", moved ? current : current + 1}};
            for (const auto& [key, value] : mismatches) {
                auto wrong = choice;
                wrong.insert(key, value);
                QCOMPARE(send("session.decision.answer", wrong).value("error_code").toString(),
                         QStringLiteral("stale_decision"));
            }
            for (const auto& wrong : {request("session.decision.answer", choice, id, 2),
                                      request("session.decision.answer", choice, "nobody", 1)})
                QVERIFY(!localOwnerRequest(fixture.host.get(), wrong).value("ok").toBool());
            QCOMPARE(openQuestion().value("team_decision_id").toString(), QStringLiteral("D-1"));

            const auto accepted = send("session.decision.answer", choice);
            QVERIFY2(accepted.value("ok").toBool(), qPrintable(text(accepted)));
            QCOMPARE(accepted.value("receipt").toObject().value("label").toString(),
                     QStringLiteral("Standard release flow"));
        }
        // Answered for the team and the conversation at once.
        QVERIFY(!openQuestion().contains("request_id"));
        QVERIFY(!openQuestion().contains("summary"));
        // The board's decision is closed; the card says how it was answered from now on.
        QCOMPARE(fixture.host
                     ->handleCommand(
                         request("team.decision.list", {{"team_id", teamId}, {"state", "open"}}),
                         "desktop-test")
                     .value("decisions")
                     .toArray()
                     .size(),
                 0);
        const auto again = send("session.decision.answer", choice);
        QCOMPARE(again.value("error_code").toString(), QStringLiteral("decision_already_answered"));
        // The first answer stands; a second one writes nothing.
        QCOMPARE(again.value("receipt").toObject().value("label").toString(),
                 closedFirst.isEmpty() ? QStringLiteral("Standard release flow")
                                       : QStringLiteral("Hotfix from staging"));
        QCOMPARE(cardRow().value("decision_resolution").toObject().value("source").toString(),
                 QStringLiteral("team"));
        // No chat reply besides: the team tells the leader.
        for (const auto& message : fixture.payloads(id, "user.message"))
            QVERIFY(!message.contains("decision_reply"));
    }

    // A teammate's message that waited for the leader's checkout is delivered as soon as the
    // checkout is ready. The broker's retries back off to a minute while the checkout counts
    // as ready for ten seconds, so a slow fetch made every retry miss it and the leader woke
    // only with the user's next message.
    void aMessageWaitingForTheLeadersCheckoutGoesWhenItIsReady() {
#ifdef Q_OS_WIN
        QSKIP("The fixture wraps Git with a POSIX shell script.");
#else
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        seedRepository(repo);
        const QString gitPath = QStandardPaths::findExecutable("git");
        QVERIFY(!gitPath.isEmpty());
        QFile wrapper(fixture.directory.filePath("git"));
        QVERIFY(wrapper.open(QIODevice::WriteOnly));
        wrapper.write(
            "#!/bin/sh\n"
            "for argument in \"$@\"; do\n"
            "  if [ \"$argument\" = fetch ]; then\n"
            "    : > \"$FAIFOCODE_TEST_FETCH_GATE.started\"\n"
            "    while [ ! -e \"$FAIFOCODE_TEST_FETCH_GATE.release\" ]; do sleep 0.1; done\n"
            "    break\n"
            "  fi\n"
            "done\n"
            "exec \"$FAIFOCODE_TEST_REAL_GIT\" \"$@\"\n");
        wrapper.close();
        QVERIFY(wrapper.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const QString gate = fixture.directory.filePath("fetch");
        const QByteArray oldPath = qgetenv("PATH");
        qputenv("PATH", fixture.directory.path().toUtf8() + ':' + oldPath);
        qputenv("FAIFOCODE_TEST_FETCH_GATE", gate.toUtf8());
        qputenv("FAIFOCODE_TEST_REAL_GIT", gitPath.toUtf8());
        QFile release(gate + ".release");
        const auto restore = qScopeGuard([&] {
            if (!release.exists())
                release.open(QIODevice::WriteOnly);
            qputenv("PATH", oldPath);
            qunsetenv("FAIFOCODE_TEST_FETCH_GATE");
            qunsetenv("FAIFOCODE_TEST_REAL_GIT");
        });
        const auto created = create(fixture, repo);
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        QTRY_VERIFY(QFileInfo::exists(gate + ".started"));
        const QString leader = leaderOf(created);
        const auto developer =
            created.value("team").toObject().value("members").toArray().at(1).toObject();
        const auto sent = fixture.agents(developer.value("session_id").toString(), "agents.send",
                                         {{"to", "leader"}, {"text", "The cart is ready."}});
        QVERIFY2(sent.value("ok").toBool(), qPrintable(text(sent)));
        // Past the broker's first two retries (2 s, then 4 s later): its next is 8 s away.
        QTest::qWait(7000);
        QCOMPARE(fixture.journal->agentMessagesTo(leader, 1, {"queued"}).size(), 1);
        QCOMPARE(fixture.count(leader, "user.message"), 0);

        QVERIFY(release.open(QIODevice::WriteOnly));
        release.close();
        QElapsedTimer elapsed;
        elapsed.start();
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "user.message"), 1, 4000);
        QVERIFY2(elapsed.elapsed() < 4000, "The message waited for the broker's next retry.");
        QCOMPARE(fixture.journal->agentMessagesTo(leader, 1, {"delivered"}).size(), 1);
        QCOMPARE(branch(executionOf(fixture, leader).worktreePath), leaderBranchOf(created));
#endif
    }

    void theLeaderFollowsBranchAndRepositoryChanges() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        seedRepository(repo);
        const auto created = create(fixture, repo);
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QVERIFY(!leader.isEmpty());
        const QString teamId = teamIdOf(created);
        QTRY_COMPARE(executionOf(fixture, leader).contextRevision, 2);
        const QString first = executionOf(fixture, leader).worktreePath;

        // The leader's branch keeps its name and follows the new integration branch.
        commitFile(repo, "next-only", "next");
        git(repo, {"branch", "release/next"});
        git(repo, {"push", "-q", "origin", "release/next"});
        const auto updated = fixture.host->handleCommand(
            request("team.update", {{"team_id", teamId}, {"integration_branch", "release/next"}}),
            "desktop-test");
        QVERIFY2(updated.value("ok").toBool(), qPrintable(text(updated)));
        QTRY_VERIFY(QFileInfo::exists(QDir(first).filePath("next-only")));
        QCOMPARE(executionOf(fixture, leader).worktreePath, first);
        QCOMPARE(branch(first), leaderBranchOf(created));
        QTRY_COMPARE(upstreamOf(first, leaderBranchOf(created)),
                     QStringLiteral("origin/release/next"));
        QCOMPARE(branch(repo), QStringLiteral("main"));

        // In another repository the leader gets a checkout of its own there, even beside the
        // user's checkout of the integration branch.
        const QString nextRepo = fixture.directory.filePath("new-project");
        seedRepository(nextRepo);
        const QString checkout = fixture.directory.filePath("integration checkout");
        git(nextRepo, {"worktree", "add", "-b", "release/team", "--", checkout, "HEAD"});
        const int revision = executionOf(fixture, leader).contextRevision;
        const auto moved = fixture.agents(leader, "agents.team_repository_set",
                                          {{"repository", nextRepo},
                                           {"integration_branch", "release/team"},
                                           {"reason", "The cart moved here."}});
        QVERIFY2(moved.value("ok").toBool(), qPrintable(text(moved)));
        QTRY_COMPARE(executionOf(fixture, leader).contextRevision, revision + 1);
        const auto selected = executionOf(fixture, leader);
        QVERIFY(selected.worktreePath != QFileInfo(checkout).canonicalFilePath());
        QCOMPARE(QFileInfo(selected.worktreePath).fileName(),
                 "new-project-team-" + teamId + "-leader");
        QCOMPARE(branch(selected.worktreePath), leaderBranchOf(created));
        const auto next = turn(fixture, leader, selected.contextRevision);
        QVERIFY2(next.value("ok").toBool(), qPrintable(text(next)));
        QCOMPARE(branch(nextRepo), QStringLiteral("main"));
        QCOMPARE(branch(checkout), QStringLiteral("release/team"));
        QTRY_COMPARE(fixture.count(leader, "turn.completed"), 1);
    }

    void openPullRequestPlanningSwitchesRepositoriesAndKeepsTheDraft() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString source = fixture.directory.filePath("source");
        const QString destination = fixture.directory.filePath("destination");
        seedRepository(source);
        seedRepository(destination);
        const auto created = create(fixture, source, {}, true, "ask", "pull_request");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const auto teamId = teamIdOf(created);
        const auto leader = leaderOf(created);
        const auto round = created.value("team").toObject();
        const auto plan = round.value("plan_pull_request").toObject().value("branch").toString();
        QTRY_COMPARE(branch(executionOf(fixture, leader).worktreePath), plan);
        const auto old = executionOf(fixture, leader).worktreePath;
        commitFile(old, "draft.md", "This is the source draft\n");
        QFile privateNotes(QDir(old).filePath("notes.md"));
        QVERIFY(privateNotes.open(QIODevice::WriteOnly));
        QCOMPARE(privateNotes.write("Working notes\n"), 14);
        privateNotes.close();

        const auto change = [&](const QString& repo, const QJsonValue& revision) {
            return sendTurn(fixture, request("team.update", {{"team_id", teamId},
                                                             {"repository", repo},
                                                             {"integration_branch", "release/team"},
                                                             {"planning_switch", true},
                                                             {"expected_revision", revision}}));
        };
        const auto stale = change(destination, -1);
        QTRY_VERIFY(stale->has_value());
        QCOMPARE(stale->value().value("error_code").toString(), QStringLiteral("stale_revision"));
        const auto badPath = change(old, round.value("revision"));
        QTRY_VERIFY(badPath->has_value());
        QCOMPARE(badPath->value().value("error_code").toString(),
                 QStringLiteral("invalid_repository"));
        git(source, {"config", "--remove-section", "remote.origin"});
        const auto unavailable = change(destination, round.value("revision"));
        QTRY_VERIFY(unavailable->has_value());
        QCOMPARE(unavailable->value().value("error_code").toString(),
                 QStringLiteral("planning_conflict"));
        git(source, {"remote", "add", "origin", source + ".git"});
        const auto switched = change(destination, round.value("revision"));
        QTRY_VERIFY(switched->has_value());
        QVERIFY2(switched->value().value("ok").toBool(), qPrintable(text(switched->value())));
        const auto moved = switched->value().value("team").toObject();
        QVERIFY(moved.value("planning").toBool());
        const auto nextPlan =
            moved.value("plan_pull_request").toObject().value("branch").toString();
        QVERIFY(nextPlan != plan);
        QTRY_COMPARE(branch(executionOf(fixture, leader).worktreePath), nextPlan);
        const auto next = executionOf(fixture, leader).worktreePath;
        QCOMPARE(ref(next, "HEAD"), ref(destination, "origin/release/team"));
        QVERIFY(!QFileInfo::exists(QDir(next).filePath("draft.md")));
        QVERIFY(!QFileInfo::exists(QDir(next).filePath("notes.md")));
        QVERIFY(QFileInfo::exists(QDir(old).filePath("draft.md")));
        QVERIFY(QFileInfo::exists(QDir(old).filePath("notes.md")));

        fixture.restart();
        const auto replay = change(destination, round.value("revision"));
        QTRY_VERIFY(replay->has_value());
        QVERIFY2(replay->value().value("ok").toBool(), qPrintable(text(replay->value())));
        QCOMPARE(replay->value().value("team").toObject().value("plan_pull_request"),
                 moved.value("plan_pull_request"));
        QCOMPARE(executionOf(fixture, leader).worktreePath, next);
    }

    void planningDocumentsRequireAnExactPreview() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString source = fixture.directory.filePath("source");
        const QString destination = fixture.directory.filePath("destination");
        seedRepository(source);
        seedRepository(destination);
        const auto created = create(fixture, source, {}, true, "ask", "pull_request");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const auto round = created.value("team").toObject();
        const auto plan = round.value("plan_pull_request").toObject().value("branch").toString();
        const auto leader = leaderOf(created);
        QTRY_COMPARE(branch(executionOf(fixture, leader).worktreePath), plan);
        const auto old = executionOf(fixture, leader).worktreePath;
        QVERIFY(QDir(old).mkpath("docs"));
        commitFile(old, "docs/draft.md", "First draft\n");
        commitFile(old, "docs/other.md", "This document stays at the source\n");
        QJsonObject payload{{"team_id", teamIdOf(created)},
                            {"repository", destination},
                            {"planning_switch", true},
                            {"expected_revision", round.value("revision")},
                            {"documents", QJsonArray{"docs/draft.md"}}};
        auto read = sendTurn(fixture, request("team.planning.repository.preview", payload));
        QTRY_VERIFY(read->has_value());
        QVERIFY2(read->value().value("ok").toBool(), qPrintable(text(read->value())));
        const auto documents = read->value().value("documents").toArray();
        QCOMPARE(documents.size(), 1);
        QCOMPARE(documents.first().toObject().value("text").toString(),
                 QStringLiteral("First draft\n"));
        payload.insert("preview_id", read->value().value("preview_id"));
        git(destination, {"remote", "set-url", "origin", source + ".git"});
        const auto movedOrigin = sendTurn(fixture, request("team.update", payload));
        QTRY_VERIFY(movedOrigin->has_value());
        QCOMPARE(movedOrigin->value().value("error_code").toString(),
                 QStringLiteral("planning_documents_changed"));
        git(destination, {"remote", "set-url", "origin", destination + ".git"});
        commitFile(old, "docs/draft.md", "Second draft\n");
        const auto stale = sendTurn(fixture, request("team.update", payload));
        QTRY_VERIFY(stale->has_value());
        QCOMPARE(stale->value().value("error_code").toString(),
                 QStringLiteral("planning_documents_changed"));

        read = sendTurn(fixture, request("team.planning.repository.preview", payload));
        QTRY_VERIFY(read->has_value());
        QVERIFY2(read->value().value("ok").toBool(), qPrintable(text(read->value())));
        payload.insert("preview_id", read->value().value("preview_id"));
        const auto confirmed = sendTurn(fixture, request("team.update", payload));
        QTRY_VERIFY(confirmed->has_value());
        QVERIFY2(confirmed->value().value("ok").toBool(), qPrintable(text(confirmed->value())));
        QTRY_VERIFY(executionOf(fixture, leader).worktreePath != old);
        const auto next = executionOf(fixture, leader).worktreePath;
        QFile copied(QDir(next).filePath("docs/draft.md"));
        QVERIFY(copied.open(QIODevice::ReadOnly));
        QCOMPARE(copied.readAll(), QByteArray("Second draft\n"));
        QVERIFY(!QFileInfo::exists(QDir(next).filePath("docs/other.md")));
        QCOMPARE(ref(next, "HEAD"), ref(destination, "origin/release/team"));
    }

    void pullRequestPreflightChecksTheCheckoutAndTheActualOrigin() {
        QTemporaryDir directory;
        const auto repo = directory.filePath("planning");
        const auto other = directory.filePath("other");
        seedRepository(repo);
        seedRepository(other);
        const QString origin = "https://github.com/acme/planning";
        git(repo, {"remote", "set-url", "origin", origin});
        const teams::Team team{
            .id = 5, .repository = repo, .integrationBranch = "release/team", .planNumber = 1};
        git(repo, {"switch", "-c", team.planBranch()});
        const QJsonObject target{
            {"repository", origin}, {"head", team.planBranch()}, {"base", team.integrationBranch}};
        QVERIFY(team_git::checkPlanningPullRequestTarget(team, repo, target).isEmpty());
        QVERIFY(!team_git::checkPlanningPullRequestTarget(team, other, target).isEmpty());
        auto wrong = target;
        wrong.insert("base", "main");
        QVERIFY(!team_git::checkPlanningPullRequestTarget(team, repo, wrong).isEmpty());
        wrong = target;
        wrong.insert("head", "main");
        QVERIFY(!team_git::checkPlanningPullRequestTarget(team, repo, wrong).isEmpty());
        git(repo, {"remote", "set-url", "--push", "origin", "https://github.com/acme/other"});
        QVERIFY(!team_git::checkPlanningPullRequestTarget(team, repo, target).isEmpty());
        auto pinned = team;
        pinned.planSdd.insert("repository_id", teams::completion::repositoryId(origin));
        git(repo, {"remote", "set-url", "origin", "https://github.com/acme/other"});
        auto moved = target;
        moved.insert("repository", "https://github.com/acme/other");
        QVERIFY(!team_git::checkPlanningPullRequestTarget(pinned, repo, moved).isEmpty());
    }

    void pullRequestPlanningArgumentsAreNamedAndStillWorkAfterARefresh() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        seedRepository(repo);
        const auto created = create(fixture, repo, "Ship the cart", false, "ask", "pull_request");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const auto teamId = teamIdOf(created);
        const auto leader = leaderOf(created);
        QTRY_COMPARE(fixture.count(leader, "turn.completed"), 1);
        const auto ready = [&] {
            return executionOf(fixture, leader).state == QStringLiteral("ready");
        };
        QTRY_VERIFY_WITH_TIMEOUT(ready(), 10000);
        const auto command = [&](const QString& type, const QJsonObject& body) {
            return fixture.host->handleCommand(request(type, body), "desktop-test");
        };
        const auto revision = [&] {
            return command("team.get", {{"team_id", teamId}})
                .value("team")
                .toObject()
                .value("revision")
                .toInteger();
        };

        // A Refresh is refused while Planning is open, so Planning opens after one.
        const auto refreshed =
            command("team.refresh", {{"team_id", teamId}, {"expected_revision", revision()}});
        QVERIFY2(refreshed.value("ok").toBool(), qPrintable(text(refreshed)));
        QTRY_VERIFY_WITH_TIMEOUT(ready(), 10000);
        const auto given = logText(fixture.claudeLog).size();
        const auto opening =
            sendTurn(fixture, request("team.update", {{"team_id", teamId}, {"planning", true}}));
        QTRY_VERIFY_WITH_TIMEOUT(opening->has_value(), 10000);
        const auto opened = opening->value();
        QVERIFY2(opened.value("ok").toBool(), qPrintable(text(opened)));
        const auto head = opened.value("team")
                              .toObject()
                              .value("plan_pull_request")
                              .toObject()
                              .value("branch")
                              .toString();
        QVERIFY(!head.isEmpty());
        // What the refreshed leader is told names the arguments.
        QTRY_VERIFY_WITH_TIMEOUT(
            logText(fixture.claudeLog).mid(given).contains("plan_pull_request.number"), 10000);
        QTRY_COMPARE(branch(executionOf(fixture, leader).worktreePath), head);
        QTRY_VERIFY_WITH_TIMEOUT(ready(), 10000);

        const QString origin = "https://github.com/acme/planning";
        git(repo, {"remote", "set-url", "origin", origin});
        const auto call = [&](const QString& action, const QJsonObject& body) {
            const auto reply = std::make_shared<std::optional<QJsonObject>>();
            fixture.host->handleAgentCommandDeferred(
                fixture.host->agentToken(leader), "agents.team_planning_" + action, body,
                [reply](const auto& value) { *reply = value; });
            return QTest::qWaitFor([reply] { return reply->has_value(); }, 10000) ? **reply
                                                                                  : QJsonObject{};
        };
        const auto refusal = [&](const QString& action, const QJsonObject& body,
                                 const QString& code, const QString& names) {
            const auto reply = call(action, body);
            QVERIFY2(reply.value("error_code").toString() == code &&
                         reply.value("error_message").toString().contains(names),
                     qPrintable(text(reply)));
        };
        const QJsonObject target{
            {"number", 1}, {"repository", origin}, {"head", head}, {"base", "release/team"}};
        const auto with = [&](const QString& field, const QJsonValue& value) {
            auto body = target;
            body.insert(field, value);
            return body;
        };
        const auto valid = call("pr_preflight", target);
        QVERIFY2(valid.value("ok").toBool(), qPrintable(text(valid)));

        auto round = target;
        round.remove("number");
        refusal("pr_preflight", round, "invalid_payload", "plan_pull_request.number");
        round.insert("round", 1);
        refusal("pr_preflight", round, "invalid_payload", "no \"round\" argument");
        refusal("pr_preflight", with("number", "1"), "invalid_payload", "\"number\"");
        refusal("pr_preflight", with("number", 1.5), "invalid_payload", "\"number\"");
        for (const auto* url : {"acme/planning", "git@github.com:acme/planning.git",
                                "http://github.com/acme/planning", "https://github.com/acme",
                                "https://github.com/acme/plan%ZZ"})
            refusal("pr_preflight", with("repository", url), "invalid_payload", "\"repository\"");
        auto renamed = target;
        renamed.insert("repository_url", renamed.take("repository"));
        refusal("pr_preflight", renamed, "invalid_payload", "no \"repository_url\" argument");
        refusal("pr_preflight", with("head", QJsonValue::Null), "invalid_payload", "\"head\"");
        refusal("pr_preflight", with("base", 1), "invalid_payload", "\"base\"");
        refusal("pr_preflight", with("number", 2), "stale_revision", "plan_pull_request.number");
        refusal("pr_preflight", with("repository", "https://github.com/acme/other"),
                "wrong_planning_target", "origin");
        refusal("pr_preflight", with("base", "main"), "wrong_planning_target", "release/team");

        const QString commit = ref(repo, "HEAD");
        refusal("review_offer", {{"round", 1}, {"head_commit", commit}}, "invalid_payload",
                "no \"round\" argument");
        refusal("review_offer", {{"number", "1"}, {"head_commit", commit}}, "invalid_payload",
                "plan_pull_request.number");
        refusal("review_offer", {{"number", 2}, {"head_commit", commit}}, "stale_revision",
                "team_get");
        refusal("review_offer", {{"number", 1}}, "invalid_payload", "\"head_commit\"");
    }

    void planningDestinationRetryRefusesUnrelatedOrDirtyWorktrees() {
        QTemporaryDir directory;
        const auto repo = directory.filePath("destination");
        seedRepository(repo);
        teams::Team target{
            .id = 5, .repository = repo, .integrationBranch = "release/team", .planNumber = 2};
        const auto path = repo + "-team-5-plan-2";
        QVERIFY(QDir().mkdir(path));
        QVERIFY(!team_git::preparePlanningDestination(target, {}).error.isEmpty());
        QVERIFY(QDir().rmdir(path));
        QVERIFY(!team_git::preparePlanningDestination(target, CheckoutUse(QSet<QString>{path}))
                     .error.isEmpty());
        const auto created = team_git::preparePlanningDestination(target, {});
        QVERIFY2(created.error.isEmpty(), qPrintable(created.error));
        QCOMPARE(created.worktree, path);
        QCOMPARE(team_git::preparePlanningDestination(target, {}).worktree, path);
        commitFile(repo, "integration.md", "New integration tip\n");
        git(repo, {"push", "-q", "origin", "HEAD:refs/heads/release/team"});
        const auto retried = team_git::preparePlanningDestination(target, {});
        QVERIFY2(retried.error.isEmpty(), qPrintable(retried.error));
        QCOMPARE(retried.baseCommit, created.baseCommit);
        QFile draft(QDir(path).filePath("draft.md"));
        QVERIFY(draft.open(QIODevice::WriteOnly));
        QCOMPARE(draft.write("Local draft\n"), 12);
        draft.close();
        QVERIFY(!team_git::preparePlanningDestination(target, {}).error.isEmpty());
        QVERIFY(draft.exists());
    }

    // The leader never shares the checkout that holds the integration branch: there the user's
    // own conversations run turns and keep uncommitted work, which used to hold the leader up.
    void theUsersIntegrationCheckoutDoesNotHoldTheLeaderUp() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        const QString publisher = fixture.directory.filePath("publisher");
        seedRepository(repo);
        clonePublisher(repo, publisher);
        git(repo, {"switch", "-q", "release/team"});
        const QString userHead = ref(repo, "HEAD");
        QFile mine(QDir(repo).filePath("mine"));
        QVERIFY(mine.open(QIODevice::WriteOnly));
        QCOMPARE(mine.write("work in progress"), 16);
        mine.close();

        const auto created = create(fixture, repo, "Ship the cart");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QTRY_COMPARE(executionOf(fixture, leader).contextRevision, 2);
        const auto initial = executionOf(fixture, leader);
        QVERIFY(initial.worktreePath != QFileInfo(repo).canonicalFilePath());
        QCOMPARE(branch(initial.worktreePath), leaderBranchOf(created));
        QTRY_COMPARE(fixture.count(leader, "turn.completed"), 1);

        commitFile(publisher, "merged-pull-request", "merged");
        git(publisher, {"push", "-q", "origin", "release/team"});
        // The idle leader follows the sync although the user has the integration branch checked
        // out. The remote ref moves earlier, while the sync still writes to the repository, and a
        // turn taken then runs on the old commit. A sync does nothing while another fetch runs.
        QTRY_VERIFY((syncIntegration(fixture),
                     ref(initial.worktreePath, "HEAD") == ref(publisher, "HEAD")));
        const auto next = turn(fixture, leader, initial.contextRevision);
        QVERIFY2(next.value("ok").toBool(), qPrintable(text(next)));
        QCOMPARE(executionOf(fixture, leader).worktreePath, initial.worktreePath);
        QCOMPARE(ref(initial.worktreePath, "HEAD"), ref(publisher, "HEAD"));
        QVERIFY(QFileInfo::exists(QDir(initial.worktreePath).filePath("merged-pull-request")));
        QCOMPARE(fixture.count(leader, "conversation.checkout_blocked"), 0);
        // The user's checkout, its branch and its work stay as they were.
        QCOMPARE(branch(repo), QStringLiteral("release/team"));
        QCOMPARE(ref(repo, "HEAD"), userHead);
        QVERIFY(mine.exists());
        QTRY_COMPARE(fixture.count(leader, "turn.completed"), 2);
    }

    // The remote does not answer, and the leader's checkout is ready: the turn is taken at once.
    void aReadyLeadersTurnDoesNotWaitForASlowRemote() {
#ifdef Q_OS_WIN
        QSKIP("The fixture wraps Git with a POSIX shell script.");
#else
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        seedRepository(repo);
        const SteeredGit steered;
        QVERIFY(steered.installed);
        const auto created = create(fixture, repo, "Ship the cart");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 1, 20000);
        const auto initial = executionOf(fixture, leader);

        steered.hold("fetch");
        syncIntegration(fixture);
        QTRY_VERIFY(steered.started("fetch"));
        const auto fetches = steered.runs("fetch");
        QList<qint64> answered;
        for (int turns = 2; turns <= 6; ++turns) {
            const auto command = turnRequest(leader, "Check the checkout", initial.contextRevision);
            QElapsedTimer elapsed;
            elapsed.start();
            const auto reply = sendTurn(fixture, command);
            // The same command again, as a client that lost the answer sends it.
            const auto again = sendTurn(fixture, command);
            QTRY_VERIFY_WITH_TIMEOUT(reply->has_value(), 5000);
            answered.append(elapsed.elapsed());
            QVERIFY2((*reply)->value("ok").toBool(), qPrintable(text(**reply)));
            QTRY_VERIFY(again->has_value());
            QVERIFY2((*again)->value("ok").toBool(), qPrintable(text(**again)));
            QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), turns, 20000);
            QCOMPARE(fixture.count(leader, "user.message"), turns);
        }
        qInfo() << "session.start_turn answered in ms:" << answered;
        // Each one: a single slow answer is a turn that waited.
        for (const auto took : std::as_const(answered))
            QVERIFY2(took < 500, "The turn waited for the remote.");
        QVERIFY(QFileInfo::exists(steered.directory.filePath("hold-fetch")));
        QCOMPARE(executionOf(fixture, leader).worktreePath, initial.worktreePath);
        QCOMPARE(fixture.count(leader, "conversation.checkout_blocked"), 0);
        // The held fetch began before the turns: one more follows it, not one for each turn.
        steered.release("fetch");
        QTRY_COMPARE(steered.runs("fetch"), fetches + 1);
        QTest::qWait(1000);
        QCOMPARE(steered.runs("fetch"), fetches + 1);
        QVERIFY(!steered.overlapped());
#endif
    }

    // A merge made since the last fetch, however recent that is: the turn is told its checkout
    // may miss it, and the next turn has it.
    void aTurnRightAfterAMergeIsToldAndTheNextOneHasIt() {
#ifdef Q_OS_WIN
        QSKIP("The fixture wraps Git with a POSIX shell script.");
#else
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        const QString publisher = fixture.directory.filePath("publisher");
        seedRepository(repo);
        clonePublisher(repo, publisher);
        const SteeredGit steered;
        QVERIFY(steered.installed);
        const auto created = create(fixture, repo, "Ship the cart");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 1, 20000);
        const auto initial = executionOf(fixture, leader);
        const QString before = ref(initial.worktreePath, "HEAD");
        commitFile(publisher, "first", "first");
        git(publisher, {"push", "-q", "origin", "release/team"});
        syncIntegration(fixture);
        QTRY_COMPARE(ref(initial.worktreePath, "HEAD"), ref(publisher, "HEAD"));
        const QString first = ref(publisher, "HEAD");
        QVERIFY(first != before);
        commitFile(publisher, "merged", "merged");
        git(publisher, {"push", "-q", "origin", "release/team"});

        const QByteArray note = "your checkout has origin/release/team as fetched";
        const auto told = logText(fixture.claudeLog).count(note);
        steered.hold("fetch");
        const auto ran = turn(fixture, leader, initial.contextRevision);
        QVERIFY2(ran.value("ok").toBool(), qPrintable(text(ran)));
        QTRY_VERIFY(steered.started("fetch"));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 2, 20000);
        QVERIFY(logText(fixture.claudeLog).count(note) > told);
        QCOMPARE(ref(initial.worktreePath, "HEAD"), first);

        steered.release("fetch");
        QTRY_COMPARE(ref(initial.worktreePath, "HEAD"), ref(publisher, "HEAD"));
        const auto next = turn(fixture, leader, initial.contextRevision);
        QVERIFY2(next.value("ok").toBool(), qPrintable(text(next)));
        QVERIFY(QFileInfo::exists(QDir(initial.worktreePath).filePath("merged")));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 3, 20000);
        QCOMPARE(fixture.count(leader, "conversation.checkout_blocked"), 0);
        QVERIFY(!steered.overlapped());
#endif
    }

    // Two messages reach the leader while Git prepares its checkout, and the second is refused at
    // once. The first still counts from its own time: it is told how old its integration is, and
    // a fetch follows it.
    void aRefusedTurnLeavesTheTimeOfTheOneThatWaits() {
#ifdef Q_OS_WIN
        QSKIP("The fixture wraps Git with a POSIX shell script.");
#else
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        const QString publisher = fixture.directory.filePath("publisher");
        seedRepository(repo);
        clonePublisher(repo, publisher);
        const auto created = create(fixture, repo, "Ship the cart");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 1, 20000);
        const auto initial = executionOf(fixture, leader);
        const QString repository = created.value("team").toObject().value("repository").toString();
        const SteeredGit steered;
        QVERIFY(steered.installed);
        commitFile(publisher, "merged", "merged");
        git(publisher, {"push", "-q", "origin", "release/team"});

        // The last fetch is recent, and the checkout has something to move to. Only the fetch:
        // a sync would write too, and the turn would find the repository taken instead.
        QCOMPARE(faifocode::daemon::team_git::fetchIntegration(
                     {.repository = repository, .integrationBranch = "release/team"}),
                 faifocode::daemon::team_git::IntegrationFetch::fetched);
        steered.hold("write");
        const QByteArray note = "your checkout has origin/release/team as fetched";
        const auto told = logText(fixture.claudeLog).count(note);
        const auto first =
            sendTurn(fixture, turnRequest(leader, "Check the checkout", initial.contextRevision));
        QTRY_VERIFY(steered.started("write"));
        const auto fetches = steered.runs("fetch");
        QVERIFY(!first->has_value());
        const auto second = sendTurn(
            fixture, turnRequest(leader, "An old window asks", initial.contextRevision + 7));
        QVERIFY(second->has_value());
        QCOMPARE((*second)->value("error_code").toString(), QStringLiteral("stale_context"));
        QVERIFY(!first->has_value());
        QVERIFY(faifocode::daemon::team_git::recentlyFetched(
            faifocode::daemon::team_git::integrationFreshness(repository, "release/team").current));

        steered.release("write");
        QTRY_VERIFY(first->has_value());
        QVERIFY2((*first)->value("ok").toBool(), qPrintable(text(**first)));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 2, 20000);
        QCOMPARE(fixture.count(leader, "user.message"), 2);
        QVERIFY(logText(fixture.claudeLog).count(note) > told);
        QTRY_COMPARE(steered.runs("fetch"), fetches + 1);
        QVERIFY(!steered.overlapped());
#endif
    }

    // A managed job works in the leader's checkout: no sync and no turn changes the files under
    // it, the leader's turn still starts and is told, and the checkout follows once the job ends.
    void aBackgroundJobKeepsTheCheckoutUntilItEnds() {
#ifdef Q_OS_WIN
        QSKIP("The fixture wraps Git with a POSIX shell script.");
#else
        REQUIRE_LOCAL_JOBS();
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        const QString publisher = fixture.directory.filePath("publisher");
        seedRepository(repo);
        clonePublisher(repo, publisher);
        const auto created = create(fixture, repo, "Ship the cart", false, "full");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 1, 20000);
        const auto initial = executionOf(fixture, leader);
        const QString checkout = initial.worktreePath;
        const QString before = ref(checkout, "HEAD");
        const SteeredGit steered;
        QVERIFY(steered.installed);

        // Below the root of the checkout, as a build is.
        const QString folder = QDir(checkout).filePath("build");
        QVERIFY(QDir().mkpath(folder));
        LeaderJob job(fixture, leader);
        // The fetch is held first, so the job starts while the remote answers.
        commitFile(publisher, "merged", "merged");
        git(publisher, {"push", "-q", "origin", "release/team"});
        steered.hold("fetch");
        syncIntegration(fixture);
        QTRY_VERIFY(steered.started("fetch"));
        job.start(folder);
        QTRY_COMPARE_WITH_TIMEOUT(job.state(), QStringLiteral("running"), 20000);

        steered.release("fetch");
        // The sync behind that fetch is over: the turn finds the job, not a busy repository.
        QTRY_COMPARE(ref(repo, "refs/heads/release/team"), ref(publisher, "HEAD"));
        {
            const faifocode::daemon::RepositoryWrite synced(repo);
        }
        QCOMPARE(ref(checkout, "HEAD"), before);

        const auto ran = turn(fixture, leader, initial.contextRevision);
        QVERIFY2(ran.value("ok").toBool(), qPrintable(text(ran)));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 2, 20000);
        QVERIFY(logText(fixture.claudeLog).contains("background job"));
        QVERIFY(logText(fixture.claudeLog).contains("a later turn updates it"));
        QCOMPARE(fixture.count(leader, "conversation.checkout_blocked"), 0);
        QCOMPARE(job.state(), QStringLiteral("running"));
        const auto fetches = steered.runs("fetch");
        QTRY_VERIFY((syncIntegration(fixture), steered.runs("fetch") > fetches));
        QTest::qWait(1000);
        QCOMPARE(ref(checkout, "HEAD"), before);
        QVERIFY(!QFileInfo::exists(QDir(checkout).filePath("merged")));

        job.end();
        QTRY_COMPARE_WITH_TIMEOUT(job.state(), QStringLiteral("completed"), 20000);
        QTRY_VERIFY_WITH_TIMEOUT(
            (syncIntegration(fixture), ref(checkout, "HEAD") == ref(publisher, "HEAD")), 20000);
        QVERIFY(QFileInfo::exists(QDir(checkout).filePath("merged")));
        QCOMPARE(fixture.count(leader, "conversation.checkout_blocked"), 0);
        QCOMPARE(fixture.count(leader, "conversation.checkout_ready"), 0);
        QVERIFY(!steered.overlapped());
#endif
    }

    // The team chose another integration branch, and a job starts while the fetch for it is out:
    // the leader's turn runs beside the job on the files the job started with.
    void aJobStartedDuringAnIntegrationChangeKeepsTheCheckout() {
#ifdef Q_OS_WIN
        QSKIP("The fixture wraps Git with a POSIX shell script.");
#else
        REQUIRE_LOCAL_JOBS();
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        const QString publisher = fixture.directory.filePath("publisher");
        seedRepository(repo);
        clonePublisher(repo, publisher);
        const auto created = create(fixture, repo, "Ship the cart", false, "full");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 1, 20000);
        const auto initial = executionOf(fixture, leader);
        const QString checkout = initial.worktreePath;
        const QString before = ref(checkout, "HEAD");
        commitFile(publisher, "merged", "merged");
        git(publisher, {"push", "-q", "origin", "HEAD:refs/heads/release/next"});
        const SteeredGit steered;
        QVERIFY(steered.installed);

        steered.hold("fetch");
        const auto updated = fixture.host->handleCommand(
            request("team.update",
                    {{"team_id", teamIdOf(created)}, {"integration_branch", "release/next"}}),
            "desktop-test");
        QVERIFY2(updated.value("ok").toBool(), qPrintable(text(updated)));
        const auto reply =
            sendTurn(fixture, turnRequest(leader, "Check the checkout", initial.contextRevision));
        QTRY_VERIFY(steered.started("fetch"));
        QVERIFY(!reply->has_value());
        LeaderJob job(fixture, leader);
        job.start(checkout);
        QTRY_COMPARE_WITH_TIMEOUT(job.state(), QStringLiteral("running"), 20000);

        steered.release("fetch");
        QTRY_VERIFY_WITH_TIMEOUT(reply->has_value(), 20000);
        QVERIFY2((*reply)->value("ok").toBool(), qPrintable(text(**reply)));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 2, 20000);
        QCOMPARE(job.state(), QStringLiteral("running"));
        QCOMPARE(ref(checkout, "HEAD"), before);
        QVERIFY(!QFileInfo::exists(QDir(checkout).filePath("merged")));
        QVERIFY(logText(fixture.claudeLog).contains("a later turn updates it"));

        job.end();
        QTRY_COMPARE_WITH_TIMEOUT(job.state(), QStringLiteral("completed"), 20000);
        QTRY_VERIFY_WITH_TIMEOUT(
            (syncIntegration(fixture), ref(checkout, "HEAD") == ref(publisher, "HEAD")), 20000);
        QVERIFY(QFileInfo::exists(QDir(checkout).filePath("merged")));
        QVERIFY(!steered.overlapped());
#endif
    }

    // Git is already moving the leader's checkout when a job and another conversation's turn are
    // to start in it. Both are accepted at once and start only after the move, on its files.
    void workWaitsForACheckoutThatIsMoving() {
#ifdef Q_OS_WIN
        QSKIP("The fixture wraps Git with a POSIX shell script.");
#else
        REQUIRE_LOCAL_JOBS();
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        const QString publisher = fixture.directory.filePath("publisher");
        seedRepository(repo);
        clonePublisher(repo, publisher);
        const auto created = create(fixture, repo, "Ship the cart", false, "full");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 1, 20000);
        const auto initial = executionOf(fixture, leader);
        const QString checkout = initial.worktreePath;
        const QString before = ref(checkout, "HEAD");
        const QString other = fixture.start("claude", "Look around");
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(other, "turn.completed"), 1, 20000);
        const auto switched = switchTo(fixture, other, checkout);
        QVERIFY2(switched.value("ok").toBool(), qPrintable(text(switched)));
        commitFile(publisher, "merged", "merged");
        git(publisher, {"push", "-q", "origin", "release/team"});
        git(repo, {"fetch", "-q", "origin", "+release/team:refs/remotes/origin/release/team"});
        const SteeredGit steered;
        QVERIFY(steered.installed);

        steered.hold("write");
        const auto reply =
            sendTurn(fixture, turnRequest(leader, "Check the checkout", initial.contextRevision));
        QTRY_VERIFY(steered.started("write"));
        LeaderJob job(fixture, leader);
        job.start(checkout);
        const auto beside = sendTurn(
            fixture, turnRequest(other, "Look again", executionOf(fixture, other).contextRevision));
        QVERIFY(beside->has_value());
        QVERIFY2((*beside)->value("ok").toBool(), qPrintable(text(**beside)));
        QTRY_COMPARE_WITH_TIMEOUT(job.state(), QStringLiteral("starting"), 20000);
        QTest::qWait(1000);
        QCOMPARE(job.state(), QStringLiteral("starting"));
        QCOMPARE(fixture.count(other, "turn.started"), 1);
        QVERIFY(!reply->has_value());
        QCOMPARE(ref(checkout, "HEAD"), before);

        steered.release("write");
        QTRY_COMPARE_WITH_TIMEOUT(job.state(), QStringLiteral("running"), 20000);
        const QString moved = ref(publisher, "HEAD");
        QCOMPARE(ref(checkout, "HEAD"), moved);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(other, "turn.completed"), 2, 20000);
        QTRY_VERIFY_WITH_TIMEOUT(reply->has_value(), 20000);
        QVERIFY2((*reply)->value("ok").toBool(), qPrintable(text(**reply)));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 2, 20000);

        // The next integration waits for the job.
        commitFile(publisher, "later", "later");
        git(publisher, {"push", "-q", "origin", "release/team"});
        QTRY_VERIFY((syncIntegration(fixture),
                     ref(repo, "refs/remotes/origin/release/team") == ref(publisher, "HEAD")));
        QTest::qWait(1000);
        QCOMPARE(job.state(), QStringLiteral("running"));
        QCOMPARE(ref(checkout, "HEAD"), moved);
        QVERIFY(!steered.overlapped());
#endif
    }

    // The Stop of a turn that waits for the move holds: the provider never keeps working on it.
    void aStoppedTurnDoesNotOutliveTheMove() {
#ifdef Q_OS_WIN
        QSKIP("The fixture wraps Git with a POSIX shell script.");
#else
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        const QString publisher = fixture.directory.filePath("publisher");
        seedRepository(repo);
        clonePublisher(repo, publisher);
        const auto created = create(fixture, repo, "Ship the cart");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 1, 20000);
        const auto initial = executionOf(fixture, leader);
        const QString other = fixture.start("claude", "Look around");
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(other, "turn.completed"), 1, 20000);
        const auto switched = switchTo(fixture, other, initial.worktreePath);
        QVERIFY2(switched.value("ok").toBool(), qPrintable(text(switched)));
        commitFile(publisher, "merged", "merged");
        git(publisher, {"push", "-q", "origin", "release/team"});
        git(repo, {"fetch", "-q", "origin", "+release/team:refs/remotes/origin/release/team"});
        const SteeredGit steered;
        QVERIFY(steered.installed);

        steered.hold("write");
        const auto reply =
            sendTurn(fixture, turnRequest(leader, "Check the checkout", initial.contextRevision));
        QTRY_VERIFY(steered.started("write"));
        const auto beside =
            sendTurn(fixture, turnRequest(other, "please hang",
                                          executionOf(fixture, other).contextRevision));
        QVERIFY(beside->has_value());
        QVERIFY2((*beside)->value("ok").toBool(), qPrintable(text(**beside)));
        const auto stopped =
            fixture.host->handleCommand(request("session.interrupt", {}, other, 1), "desktop-test");
        QVERIFY2(stopped.value("ok").toBool(), qPrintable(text(stopped)));
        QTest::qWait(500);
        QCOMPARE(fixture.count(other, "turn.started"), 1);

        steered.release("write");
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(other, "turn.completed"), 2, 20000);
        const auto ended = fixture.payloads(other, "turn.completed").last();
        QCOMPARE(ended.value("status").toString(), QStringLiteral("interrupted"));
        QCOMPARE(ended.value("reason").toString(), QStringLiteral("user"));
        QTRY_VERIFY_WITH_TIMEOUT(reply->has_value(), 20000);
        QVERIFY2((*reply)->value("ok").toBool(), qPrintable(text(**reply)));
#endif
    }

    // One lock decides between a move and the work that starts: whichever comes first holds the
    // other back, also when many threads ask at once.
    void aMoveAndTheWorkInACheckoutExcludeEachOther() {
        using faifocode::daemon::CheckoutUse;
        const CheckoutUse use(QSet<QString>{"/busy"});
        QVERIFY(!CheckoutUse::Move(use, "/busy").held());
        int woken = 0;
        {
            const CheckoutUse::Move move(use, "/idle");
            QVERIFY(move.held());
            QVERIFY(!use.enter({"/elsewhere"}, [&] { woken += 100; }));
            QVERIFY(use.enter({"/idle", "/around"}, [&] { ++woken; }));
            QCOMPARE(woken, 0);
        }
        QCOMPARE(woken, 1);
        QVERIFY(!CheckoutUse::Move(use, "/idle").held());
        QVERIFY(!CheckoutUse::Move(use, "/elsewhere").held());

        for (int round = 0; round < 2000; ++round) {
            const CheckoutUse shared;
            std::atomic_bool working{false};
            std::atomic_bool together{false};
            std::thread mover([&] {
                const CheckoutUse::Move move(shared, "/checkout");
                if (move.held() && working)
                    together = true;
            });
            if (!shared.enter({"/checkout"}, [&] { working = true; }))
                working = true;
            mover.join();
            QVERIFY(!together);
            QVERIFY(working);
        }
    }

    // A finished task's worktree goes while the daemon fetches the same repository: the removal
    // waits for the fetch, and its Git never runs beside it.
    void aWorktreeRemovalWaitsForTheFetch() {
#ifdef Q_OS_WIN
        QSKIP("The fixture wraps Git with a POSIX shell script.");
#else
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        seedRepository(repo);
        const auto created = create(fixture, repo, "Ship the cart");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leaderOf(created), "turn.completed"), 1, 20000);
        const QString finished = fixture.directory.filePath("project-finished");
        git(repo, {"worktree", "add", "-b", "fix/finished", "--", finished, "origin/main"});
        const SteeredGit steered;
        QVERIFY(steered.installed);

        steered.hold("fetch");
        syncIntegration(fixture);
        QTRY_VERIFY(steered.started("fetch"));
        const auto writes = steered.runs("write");
        QThreadPool pool;
        std::optional<QString> answer;
        faifocode::daemon::team_git::removeInBackground(
            pool, fixture.host.get(), repo, QFileInfo(finished).canonicalFilePath(),
            [&](const QString& refusal) { answer = refusal; });
        QTest::qWait(1000);
        QVERIFY(!answer);
        QVERIFY(QFileInfo::exists(finished));
        QCOMPARE(steered.runs("write"), writes);

        steered.release("fetch");
        QTRY_VERIFY_WITH_TIMEOUT(answer.has_value(), 20000);
        QCOMPARE(*answer, QString{});
        QVERIFY(!QFileInfo::exists(finished));
        QVERIFY(steered.runs("write") > writes);
        QVERIFY(!steered.overlapped());
#endif
    }

    // The fetch behind a running turn fails: that turn is over the remote already, so the next
    // one is told. Once a fetch works again, no later turn is.
    void aFetchThatFailsBehindATurnIsToldToTheNextOne() {
#ifdef Q_OS_WIN
        QSKIP("The fixture wraps Git with a POSIX shell script.");
#else
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        seedRepository(repo);
        const SteeredGit steered;
        QVERIFY(steered.installed);
        const auto created = create(fixture, repo, "Ship the cart");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 1, 20000);
        const auto initial = executionOf(fixture, leader);
        const QString repository = created.value("team").toObject().value("repository").toString();
        const auto failed = [&] {
            return faifocode::daemon::team_git::integrationFreshness(repository, "release/team")
                .failed;
        };
        const QByteArray failure = "Could not fetch origin/release/team";
        const auto told = [&] { return logText(fixture.claudeLog).count(failure); };

        steered.hold("fetch");
        const auto reply =
            sendTurn(fixture, turnRequest(leader, "needs-approval", initial.contextRevision));
        QTRY_VERIFY(reply->has_value());
        QVERIFY2((*reply)->value("ok").toBool(), qPrintable(text(**reply)));
        QTRY_VERIFY(steered.started("fetch"));
        QJsonArray pending;
        QTRY_VERIFY(
            (pending = fixture.host
                           ->handleCommand(request("session.pending_approvals", {}, leader, 1),
                                           "desktop-test")
                           .value("pending_approvals")
                           .toArray())
                .size() == 1);
        steered.set("fail-fetch");
        steered.release("fetch");
        QTRY_VERIFY(failed());
        QCOMPARE(told(), 0);
        const auto resolved = localOwnerRequest(
            fixture.host.get(),
            request("approval.resolve",
                    {{"approval_id", pending.first().toObject().value("approval_id")},
                     {"resolution", QJsonObject{{"decision", "accept"}}}},
                    leader, 1));
        QVERIFY2(resolved.value("ok").toBool(), qPrintable(text(resolved)));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 2, 20000);

        const auto next = turn(fixture, leader, initial.contextRevision);
        QVERIFY2(next.value("ok").toBool(), qPrintable(text(next)));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 3, 20000);
        QVERIFY(told() > 0);
        QCOMPARE(fixture.count(leader, "conversation.checkout_blocked"), 1);

        QVERIFY(QFile::remove(steered.directory.filePath("fail-fetch")));
        // A sync does nothing while the fetch behind the turn runs.
        QTRY_VERIFY(
            (syncIntegration(fixture), fixture.count(leader, "conversation.checkout_ready") == 1));
        const auto before = told();
        const auto later = turn(fixture, leader, initial.contextRevision);
        QVERIFY2(later.value("ok").toBool(), qPrintable(text(later)));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 4, 20000);
        QCOMPARE(told(), before);
        QCOMPARE(fixture.count(leader, "conversation.checkout_blocked"), 1);
        QVERIFY(!steered.overlapped());
#endif
    }

    // The checkout of a running turn keeps its commits when a newer integration arrives; the
    // next turn starts on them. A teammate's message still waits for the fetch.
    void aRunningTurnKeepsItsCheckoutAndTheNextOneFollows() {
#ifdef Q_OS_WIN
        QSKIP("The fixture wraps Git with a POSIX shell script.");
#else
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        const QString publisher = fixture.directory.filePath("publisher");
        seedRepository(repo);
        clonePublisher(repo, publisher);
        const SteeredGit steered;
        QVERIFY(steered.installed);
        const auto created = create(fixture, repo, "Ship the cart");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 1, 20000);
        const QString checkout = executionOf(fixture, leader).worktreePath;
        const QString before = ref(checkout, "HEAD");
        commitFile(publisher, "merged", "merged");
        git(publisher, {"push", "-q", "origin", "release/team"});
        const QString developer = created.value("team")
                                      .toObject()
                                      .value("members")
                                      .toArray()
                                      .at(1)
                                      .toObject()
                                      .value("session_id")
                                      .toString();
        const auto send = [&](const QString& message) {
            const auto sent =
                fixture.agents(developer, "agents.send", {{"to", "leader"}, {"text", message}});
            QVERIFY2(sent.value("ok").toBool(), qPrintable(text(sent)));
        };

        steered.hold("fetch");
        const auto reply = sendTurn(fixture, turnRequest(leader, "needs-approval", 2));
        QTRY_VERIFY(reply->has_value());
        QVERIFY2((*reply)->value("ok").toBool(), qPrintable(text(**reply)));
        QCOMPARE(fixture.count(leader, "user.message"), 2);
        // The turn is told what it runs on.
        QTRY_VERIFY(logText(fixture.claudeLog).contains("your checkout has origin/release/team"));
        QTRY_VERIFY(steered.started("fetch"));
        QJsonArray pending;
        QTRY_VERIFY(
            (pending = fixture.host
                           ->handleCommand(request("session.pending_approvals", {}, leader, 1),
                                           "desktop-test")
                           .value("pending_approvals")
                           .toArray())
                .size() == 1);

        steered.release("fetch");
        // The sync behind that fetch ends by moving the local integration branch, and the next
        // turn must not find it still writing to the repository.
        QTRY_COMPARE(ref(repo, "refs/heads/release/team"), ref(publisher, "HEAD"));
        {
            const faifocode::daemon::RepositoryWrite synced(repo);
        }
        // Time for the host to offer the result to the leader, whose turn is still running.
        QTest::qWait(1000);
        QCOMPARE(ref(checkout, "HEAD"), before);
        QVERIFY(!QFileInfo::exists(QDir(checkout).filePath("merged")));

        send("The cart is merged.");
        const auto resolved = localOwnerRequest(
            fixture.host.get(),
            request("approval.resolve",
                    {{"approval_id", pending.first().toObject().value("approval_id")},
                     {"resolution", QJsonObject{{"decision", "accept"}}}},
                    leader, 1));
        QVERIFY2(resolved.value("ok").toBool(), qPrintable(text(resolved)));
        // The teammate's message starts the next turn, with the merge it is about.
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "user.message"), 3, 20000);
        QCOMPARE(ref(checkout, "HEAD"), ref(publisher, "HEAD"));
        QVERIFY(QFileInfo::exists(QDir(checkout).filePath("merged")));
        QCOMPARE(executionOf(fixture, leader).worktreePath, checkout);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 3, 20000);

        // A message that starts a turn itself waits for a fetch that is recent enough.
        commitFile(publisher, "checkout", "checkout");
        git(publisher, {"push", "-q", "origin", "release/team"});
        QTest::qWait(faifocode::daemon::team_git::preparationLastsMs + 500);
        steered.hold("fetch");
        send("The checkout is merged.");
        QTRY_VERIFY(steered.started("fetch"));
        QTest::qWait(500);
        QCOMPARE(fixture.count(leader, "user.message"), 3);
        steered.release("fetch");
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "user.message"), 4, 20000);
        QCOMPARE(ref(repo, "refs/remotes/origin/release/team"), ref(publisher, "HEAD"));
        // The message waited for the fetch, not for the sync behind it. One retried while that
        // sync writes runs on the checkout as it is, and is told so.
        if (ref(checkout, "HEAD") != ref(publisher, "HEAD"))
            QTRY_VERIFY(logText(fixture.claudeLog).contains("Another Git command"));
        QCOMPARE(fixture.count(leader, "conversation.checkout_blocked"), 0);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 4, 20000);
        QVERIFY(!steered.overlapped());
#endif
    }

    // Another team's long Git command, in another repository or in this one, does not hold the
    // leader's turn. In this one the checkout waits for a later turn, which the leader is told.
    void anotherTeamsGitDoesNotHoldTheLeadersTurn_data() {
        QTest::addColumn<bool>("sameRepository");
        QTest::newRow("another repository") << false;
        QTest::newRow("the leader's repository") << true;
    }

    void anotherTeamsGitDoesNotHoldTheLeadersTurn() {
#ifdef Q_OS_WIN
        QSKIP("The fixture wraps Git with a POSIX shell script.");
#else
        QFETCH(bool, sameRepository);
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        const QString other = fixture.directory.filePath("other");
        const QString publisher = fixture.directory.filePath("publisher");
        seedRepository(repo);
        seedRepository(other);
        clonePublisher(repo, publisher);
        const auto created = create(fixture, repo, "Ship the cart");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 1, 20000);
        const QString checkout = executionOf(fixture, leader).worktreePath;
        const QString before = ref(checkout, "HEAD");
        commitFile(publisher, "merged", "merged");
        git(publisher, {"push", "-q", "origin", "release/team"});
        const SteeredGit steered;
        QVERIFY(steered.installed);

        steered.hold("worktree-add");
        const auto second = create(fixture, sameRepository ? repo : other);
        QVERIFY2(second.value("ok").toBool(), qPrintable(text(second)));
        QTRY_VERIFY(steered.started("worktree-add"));
        if (!sameRepository)
            git(repo, {"fetch", "-q", "origin", "+release/team:refs/remotes/origin/release/team"});
        QCOMPARE(ref(repo, "refs/remotes/origin/release/team"), ref(publisher, "HEAD"));

        QElapsedTimer elapsed;
        elapsed.start();
        const auto reply = sendTurn(fixture, turnRequest(leader, "Check the checkout", 2));
        QTRY_VERIFY(reply->has_value());
        qInfo() << "session.start_turn answered in ms:" << elapsed.elapsed();
        QVERIFY2((*reply)->value("ok").toBool(), qPrintable(text(**reply)));
        QCOMPARE(executionOf(fixture, leaderOf(second)).contextRevision, 1);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 2, 20000);
        if (sameRepository) {
            QCOMPARE(ref(checkout, "HEAD"), before);
            QVERIFY(logText(fixture.claudeLog).contains("Another Git command"));
            QVERIFY(logText(fixture.claudeLog).contains("a later turn updates it"));
        } else {
            QCOMPARE(ref(checkout, "HEAD"), ref(publisher, "HEAD"));
        }
        QCOMPARE(fixture.count(leader, "conversation.checkout_blocked"), 0);

        // The fetch behind that turn waited for the same repository and takes it next.
        if (sameRepository)
            steered.hold("fetch");
        steered.release("worktree-add");
        QTRY_COMPARE_WITH_TIMEOUT(executionOf(fixture, leaderOf(second)).contextRevision, 2, 20000);
        if (sameRepository)
            QTRY_VERIFY(steered.started("fetch"));
        // A turn that finds it taken runs on the checkout as it is too, and one of the next
        // turns updates it.
        int turns = 2;
        do {
            const auto next = turn(fixture, leader, 2);
            QVERIFY2(next.value("ok").toBool(), qPrintable(text(next)));
            ++turns;
            QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), turns, 20000);
            if (ref(checkout, "HEAD") == ref(publisher, "HEAD"))
                break;
            qInfo() << "turn" << turns << "kept the checkout";
            QVERIFY(sameRepository);
            steered.release("fetch");
            // The sync behind that fetch still writes to the repository, and a turn sent now
            // keeps the checkout again, with another fetch behind it: let it move the idle leader.
            QTRY_COMPARE(ref(checkout, "HEAD"), ref(publisher, "HEAD"));
        } while (turns < 8);
        QCOMPARE(turns > 3, sameRepository);
        QCOMPARE(ref(checkout, "HEAD"), ref(publisher, "HEAD"));
        QCOMPARE(fixture.count(leader, "conversation.checkout_blocked"), 0);
        QCOMPARE(fixture.count(leader, "conversation.checkout_ready"), 0);
        QVERIFY(!steered.overlapped());
#endif
    }

    // Offline the leader works on what it has. An idle one says nothing however often the fetch
    // fails; a turn is told, and the conversation once.
    void aFailedFetchLeavesTheCheckoutAndRunsTheTurn() {
#ifdef Q_OS_WIN
        QSKIP("The fixture wraps Git with a POSIX shell script.");
#else
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        const QString publisher = fixture.directory.filePath("publisher");
        seedRepository(repo);
        clonePublisher(repo, publisher);
        const SteeredGit steered;
        QVERIFY(steered.installed);
        const auto created = create(fixture, repo, "Ship the cart");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 1, 20000);
        const auto initial = executionOf(fixture, leader);
        const QString before = ref(initial.worktreePath, "HEAD");
        commitFile(publisher, "merged", "merged");
        git(publisher, {"push", "-q", "origin", "release/team"});

        steered.set("fail-fetch");
        const auto failing = steered.runs("fetch") + 3;
        QTRY_VERIFY_WITH_TIMEOUT((syncIntegration(fixture), steered.runs("fetch") >= failing),
                                 20000);
        QTest::qWait(500);
        QCOMPARE(fixture.count(leader, "conversation.checkout_blocked"), 0);
        const auto ran = turn(fixture, leader, initial.contextRevision);
        QVERIFY2(ran.value("ok").toBool(), qPrintable(text(ran)));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 2, 20000);
        QVERIFY(logText(fixture.claudeLog).contains("Could not fetch origin/release/team"));
        QCOMPARE(executionOf(fixture, leader).worktreePath, initial.worktreePath);
        QCOMPARE(ref(initial.worktreePath, "HEAD"), before);
        QCOMPARE(branch(initial.worktreePath), leaderBranchOf(created));
        QCOMPARE(output(initial.worktreePath, {"status", "--porcelain"}), QString{});
        QCOMPARE(fixture.count(leader, "conversation.checkout_blocked"), 1);
        const auto notice = fixture.payloads(leader, "conversation.checkout_blocked").first();
        QVERIFY(notice.value("turn_runs").toBool());
        QVERIFY(notice.value("needs_attention").toBool());
        QCOMPARE(notice.value("branch").toString(), leaderBranchOf(created));
        QCOMPARE(notice.value("integration_branch").toString(), QStringLiteral("release/team"));
        QVERIFY(notice.value("reason").toString().contains("Could not fetch origin/release/team"));
        const auto again = turn(fixture, leader, initial.contextRevision);
        QVERIFY2(again.value("ok").toBool(), qPrintable(text(again)));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 3, 20000);
        QCOMPARE(fixture.count(leader, "conversation.checkout_blocked"), 1);

        // A daemon started again knows the failure was told.
        fixture.restart();
        const auto restarted = turn(fixture, leader, initial.contextRevision);
        QVERIFY2(restarted.value("ok").toBool(), qPrintable(text(restarted)));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 4, 20000);
        QCOMPARE(fixture.count(leader, "conversation.checkout_blocked"), 1);

        // Something for the user to sort out in between does not make the failure a new one.
        const QString marker =
            output(initial.worktreePath, {"rev-parse", "--git-path", "MERGE_HEAD"})
                .value_or(QString{})
                .trimmed();
        QVERIFY(!marker.isEmpty());
        const QString mergeHead = QDir(initial.worktreePath).absoluteFilePath(marker);
        QFile merging(mergeHead);
        QVERIFY(merging.open(QIODevice::WriteOnly));
        merging.write(before.toUtf8() + '\n');
        merging.close();
        const auto underWay = turn(fixture, leader, initial.contextRevision);
        QVERIFY2(underWay.value("ok").toBool(), qPrintable(text(underWay)));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 5, 20000);
        QTRY_COMPARE(fixture.count(leader, "conversation.checkout_blocked"), 2);
        QVERIFY(QFile::remove(mergeHead));
        fixture.restart();
        const auto sorted = turn(fixture, leader, initial.contextRevision);
        QVERIFY2(sorted.value("ok").toBool(), qPrintable(text(sorted)));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 6, 20000);
        QCOMPARE(fixture.count(leader, "conversation.checkout_blocked"), 2);

        QVERIFY(QFile::remove(steered.directory.filePath("fail-fetch")));
        // A sync does nothing while the fetch behind the turn runs.
        QTRY_VERIFY((syncIntegration(fixture),
                     ref(initial.worktreePath, "HEAD") == ref(publisher, "HEAD")));
        QTRY_COMPARE(fixture.count(leader, "conversation.checkout_ready"), 1);

        // It worked, so the next failure is a new one, after another restart too.
        fixture.restart();
        steered.set("fail-fetch");
        const auto failingAgain = steered.runs("fetch") + 2;
        QTRY_VERIFY_WITH_TIMEOUT((syncIntegration(fixture), steered.runs("fetch") >= failingAgain),
                                 20000);
        QTest::qWait(500);
        QCOMPARE(fixture.count(leader, "conversation.checkout_blocked"), 2);
        const auto told = turn(fixture, leader, initial.contextRevision);
        QVERIFY2(told.value("ok").toBool(), qPrintable(text(told)));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 7, 20000);
        QTRY_COMPARE(fixture.count(leader, "conversation.checkout_blocked"), 3);

        // The same failure now refuses the turn: the conversation may not keep saying it runs.
        git(initial.worktreePath, {"checkout", "-q", "--detach"});
        const auto refused = turn(fixture, leader, initial.contextRevision);
        QCOMPARE(refused.value("error_code").toString(), QStringLiteral("team_checkout_blocked"));
        QCOMPARE(fixture.count(leader, "conversation.checkout_blocked"), 4);
        QVERIFY(!fixture.payloads(leader, "conversation.checkout_blocked")
                     .last()
                     .value("turn_runs")
                     .toBool());
#endif
    }

    // A failure told before something else is shown is new again only once a fetch worked.
    // A preparation's answer can be out of date when the turn that waited for it is sent again.
    // The turn then waits for the next one, and "preparing" is never its final answer.
    void aCheckoutChangedBehindAPreparationIsNeverAnsweredPreparing_data() {
        QTest::addColumn<bool>("detach");
        QTest::addColumn<int>("changes");
        QTest::addColumn<QString>("clientId");
        QTest::addColumn<QString>("code");
        QTest::addColumn<bool>("fetchFails");
        QTest::newRow("detached") << true << 1 << "desktop-test" << "" << false;
        // The next preparation needs the remote for a detached checkout.
        QTest::newRow("detached-fetch-fails")
            << true << 1 << "desktop-test" << "team_checkout_blocked" << true;
        QTest::newRow("another-branch") << false << 1 << "desktop-test" << "" << false;
        QTest::newRow("every-time")
            << false << 100 << "desktop-test" << "team_checkout_blocked" << false;
        QTest::newRow("every-time-paired")
            << false << 100 << "cloud-control-v2" << "team_checkout_blocked" << false;
    }

    void aCheckoutChangedBehindAPreparationIsNeverAnsweredPreparing() {
        QFETCH(bool, detach);
        QFETCH(int, changes);
        QFETCH(QString, clientId);
        QFETCH(QString, code);
        QFETCH(bool, fetchFails);
#ifdef Q_OS_WIN
        if (fetchFails)
            QSKIP("The fixture wraps Git with a POSIX shell script.");
#endif
        Fixture fixture;
        QVERIFY(fixture.open());
        const auto repo = fixture.directory.filePath("project");
        seedRepository(repo);
        std::optional<SteeredGit> steered;
        if (fetchFails) {
            steered.emplace();
            QVERIFY(steered->installed);
        }
        const auto created = create(fixture, repo, "Ship the cart");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 1, 20000);
        const auto initial = executionOf(fixture, leader);
        const QString leaderRef = branch(initial.worktreePath);
        QVERIFY(!leaderRef.isEmpty());
        if (steered)
            steered->set("fail-fetch");

        int abandoned = 0;
        CheckoutMover mover(
            fixture.host.get(),
            [&] {
                const QString checkout = checkoutOn(repo, leaderRef);
                if (detach)
                    git(checkout, {"checkout", "-q", "--detach"});
                else
                    git(checkout, {"switch", "-q", "-c", QString("left-%1").arg(++abandoned)});
            },
            changes);
        // A callback of the host's that is no preparation changes nothing.
        QMetaObject::invokeMethod(fixture.host.get(), [] {}, Qt::QueuedConnection);
        int answers = 0;
        QJsonObject answer;
        fixture.host->handleCommandDeferred(
            turnRequest(leader, "Check the checkout", initial.contextRevision), clientId,
            [&](const QJsonObject& result) {
                ++answers;
                answer = result;
            });
        QTRY_COMPARE_WITH_TIMEOUT(answers, 1, 30000);
        QVERIFY2(answer.value("error_code").toString() == code, qPrintable(text(answer)));
        QCOMPARE(answer.value("ok").toBool(), code.isEmpty());
        // The first preparation, and at most two more.
        QCOMPARE(mover.moves, changes > 1 ? 3 : 1);
        if (changes > 1) {
            if (clientId == "cloud-control-v2")
                QVERIFY(!text(answer).contains(fixture.directory.path()));
            else
                QVERIFY2(text(answer).contains("keeps changing"), qPrintable(text(answer)));
        }
        QTest::qWait(500);
        QCOMPARE(answers, 1);
    }

    // Two turns that waited for one preparation both go on to the next one.
    void turnsThatWaitTogetherEachGetOneAnswer() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const auto repo = fixture.directory.filePath("project");
        seedRepository(repo);
        const auto created = create(fixture, repo, "Ship the cart");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 1, 20000);
        const auto initial = executionOf(fixture, leader);

        CheckoutMover mover(
            fixture.host.get(), [&] { git(initial.worktreePath, {"switch", "-q", "-c", "left"}); },
            1);
        QList<QJsonObject> answers;
        for (const auto* prompt : {"First", "Second"})
            fixture.host->handleCommandDeferred(
                turnRequest(leader, prompt, initial.contextRevision), "desktop-test",
                [&](const QJsonObject& result) { answers.append(result); });
        QTRY_COMPARE_WITH_TIMEOUT(answers.size(), 2, 30000);
        QVERIFY2(answers.at(0).value("ok").toBool(), qPrintable(text(answers.at(0))));
        QCOMPARE(answers.at(1).value("error_code").toString(), QString("session_busy"));
        QTest::qWait(500);
        QCOMPARE(answers.size(), 2);
    }

    // The host may go away while a turn waits for its second preparation.
    void theHostMayCloseWhileATurnWaitsAgain() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const auto repo = fixture.directory.filePath("project");
        seedRepository(repo);
        const auto created = create(fixture, repo, "Ship the cart");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 1, 20000);
        const auto initial = executionOf(fixture, leader);

        CheckoutMover mover(
            fixture.host.get(), [&] { git(initial.worktreePath, {"switch", "-q", "-c", "left"}); },
            1);
        const auto reply = sendTurn(fixture, turnRequest(leader, "Check", initial.contextRevision));
        QTRY_COMPARE_WITH_TIMEOUT(mover.moves, 1, 20000);
        QVERIFY(!reply->has_value());
        fixture.host.reset();
        QCoreApplication::processEvents();
    }

    void aFetchThatWorksWhileAnotherNoticeStandsIsRemembered() {
#ifdef Q_OS_WIN
        QSKIP("The fixture wraps Git with a POSIX shell script.");
#else
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        const QString publisher = fixture.directory.filePath("publisher");
        seedRepository(repo);
        clonePublisher(repo, publisher);
        const SteeredGit steered;
        QVERIFY(steered.installed);
        const auto created = create(fixture, repo, "Ship the cart");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 1, 20000);
        const auto initial = executionOf(fixture, leader);
        const QString head = ref(initial.worktreePath, "HEAD");
        const QString mergeHead =
            QDir(initial.worktreePath)
                .absoluteFilePath(
                    output(initial.worktreePath, {"rev-parse", "--git-path", "MERGE_HEAD"})
                        .value_or(QString{})
                        .trimmed());
        commitFile(publisher, "merged", "merged");
        git(publisher, {"push", "-q", "origin", "release/team"});
        const auto failRemote = [&] {
            steered.set("fail-fetch");
            const auto failing = steered.runs("fetch") + 2;
            QTRY_VERIFY_WITH_TIMEOUT((syncIntegration(fixture), steered.runs("fetch") >= failing),
                                     20000);
            QTest::qWait(500);
        };
        const auto runTurn = [&](const int completed) {
            const auto ran = turn(fixture, leader, initial.contextRevision);
            QVERIFY2(ran.value("ok").toBool(), qPrintable(text(ran)));
            QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), completed, 20000);
        };
        failRemote();
        runTurn(2);
        QTRY_COMPARE(fixture.count(leader, "conversation.checkout_blocked"), 1);
        QFile merging(mergeHead);
        QVERIFY(merging.open(QIODevice::WriteOnly));
        merging.write(head.toUtf8() + '\n');
        merging.close();
        runTurn(3);
        QTRY_COMPARE(fixture.count(leader, "conversation.checkout_blocked"), 2);

        QVERIFY(QFile::remove(steered.directory.filePath("fail-fetch")));
        QTRY_COMPARE_WITH_TIMEOUT(
            (syncIntegration(fixture), fixture.count(leader, "conversation.checkout_fetched")), 1,
            20000);
        QCOMPARE(fixture.count(leader, "conversation.checkout_ready"), 0);

        fixture.restart();
        failRemote();
        QVERIFY(QFile::remove(mergeHead));
        runTurn(4);
        QTRY_COMPARE(fixture.count(leader, "conversation.checkout_blocked"), 3);
#endif
    }

    // Idle leaders of one repository take their turns at it, without a word, when one of them
    // holds it for long. A turn that arrives meanwhile does not wait for them.
    void idleLeadersOfOneRepositoryFollowWhileItIsBusy() {
#ifdef Q_OS_WIN
        QSKIP("The fixture wraps Git with a POSIX shell script.");
#else
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        const QString publisher = fixture.directory.filePath("publisher");
        seedRepository(repo);
        clonePublisher(repo, publisher);
        const SteeredGit steered;
        QVERIFY(steered.installed);
        QStringList leaders, checkouts;
        for (int i = 0; i < 3; ++i) {
            const auto created = create(fixture, repo, "Ship the cart");
            QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
            const QString leader = leaderOf(created);
            QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 1, 20000);
            leaders.append(leader);
            checkouts.append(executionOf(fixture, leader).worktreePath);
        }
        commitFile(publisher, "merged", "merged");
        git(publisher, {"push", "-q", "origin", "release/team"});

        steered.hold("write");
        syncIntegration(fixture);
        QTRY_VERIFY(steered.started("write"));
        // Well past what a turn waits for the repository.
        QTest::qWait(1000);
        for (const auto& leader : leaders)
            QCOMPARE(fixture.count(leader, "conversation.checkout_blocked"), 0);
        // A leader that is not the one writing now.
        const QString writing = steered.heldCommand("write");
        qsizetype waiting = 0;
        while (waiting < checkouts.size() && writing.contains(checkouts.at(waiting)))
            ++waiting;
        QVERIFY(waiting < checkouts.size());
        const auto reply = sendTurn(
            fixture, turnRequest(leaders.at(waiting), "Check the checkout",
                                 executionOf(fixture, leaders.at(waiting)).contextRevision));
        QTRY_VERIFY_WITH_TIMEOUT(reply->has_value(), 5000);
        QVERIFY2((*reply)->value("ok").toBool(), qPrintable(text(**reply)));
        QTRY_VERIFY(logText(fixture.claudeLog).contains("Another Git command"));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leaders.at(waiting), "turn.completed"), 2, 20000);

        steered.release("write");
        for (qsizetype i = 0; i < leaders.size(); ++i) {
            QTRY_COMPARE_WITH_TIMEOUT(ref(checkouts.at(i), "HEAD"), ref(publisher, "HEAD"), 20000);
            QCOMPARE(fixture.count(leaders.at(i), "conversation.checkout_blocked"), 0);
            QCOMPARE(fixture.count(leaders.at(i), "conversation.checkout_ready"), 0);
        }
        QVERIFY(!steered.overlapped());
#endif
    }

    // Idle leaders that hold every thread they are given leave a turn its own.
    void aTurnDoesNotQueueBehindIdleLeaders() {
#ifdef Q_OS_WIN
        QSKIP("The fixture wraps Git with a POSIX shell script.");
#else
        Fixture fixture;
        QVERIFY(fixture.open());
        const SteeredGit steered;
        QVERIFY(steered.installed);
        constexpr int held = 4;
        QStringList leaders, repositories, publishers;
        for (int i = 0; i <= held; ++i) {
            const QString repo = fixture.directory.filePath(QStringLiteral("project%1").arg(i));
            seedRepository(repo);
            repositories.append(repo);
            publishers.append(repo + "-publisher");
            clonePublisher(repo, publishers.last());
            const auto created = create(fixture, repo, "Ship the cart");
            QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
            leaders.append(leaderOf(created));
            QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leaders.last(), "turn.completed"), 1, 20000);
        }
        for (int i = 0; i < held; ++i) {
            commitFile(publishers.at(i), "merged", "merged");
            git(publishers.at(i), {"push", "-q", "origin", "release/team"});
            // Only the leader's copy is left to move.
            git(repositories.at(i), {"fetch", "-q", "origin"});
            git(repositories.at(i), {"branch", "-f", "release/team", "origin/release/team"});
        }

        steered.hold("write");
        const auto writes = steered.runs("write");
        syncIntegration(fixture);
        QTRY_COMPARE_WITH_TIMEOUT(steered.runs("write"), writes + held, 20000);
        const auto reply =
            sendTurn(fixture, turnRequest(leaders.last(), "Check the checkout",
                                          executionOf(fixture, leaders.last()).contextRevision));
        QTRY_VERIFY_WITH_TIMEOUT(reply->has_value(), 5000);
        QVERIFY2((*reply)->value("ok").toBool(), qPrintable(text(**reply)));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leaders.last(), "turn.completed"), 2, 20000);
        steered.release("write");
        for (int i = 0; i < held; ++i)
            QTRY_COMPARE_WITH_TIMEOUT(ref(executionOf(fixture, leaders.at(i)).worktreePath, "HEAD"),
                                      ref(publishers.at(i), "HEAD"), 20000);
#endif
    }

    // The leader's branch is right, but the team follows another integration branch now: that one
    // is fetched before the turn, and offline the turn is refused.
    void aNewIntegrationBranchIsFetchedBeforeTheTurn() {
#ifdef Q_OS_WIN
        QSKIP("The fixture wraps Git with a POSIX shell script.");
#else
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString repo = fixture.directory.filePath("project");
        const QString publisher = fixture.directory.filePath("publisher");
        seedRepository(repo);
        clonePublisher(repo, publisher);
        commitFile(publisher, "next-only", "next");
        git(publisher, {"push", "-q", "origin", "HEAD:refs/heads/release/next"});
        const SteeredGit steered;
        QVERIFY(steered.installed);
        const auto created = create(fixture, repo);
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString leader = leaderOf(created);
        QTRY_COMPARE(executionOf(fixture, leader).contextRevision, 2);
        const QString checkout = executionOf(fixture, leader).worktreePath;

        steered.set("fail-fetch");
        const auto updated = fixture.host->handleCommand(
            request("team.update",
                    {{"team_id", teamIdOf(created)}, {"integration_branch", "release/next"}}),
            "desktop-test");
        QVERIFY2(updated.value("ok").toBool(), qPrintable(text(updated)));
        const auto refused = turn(fixture, leader, 2);
        QCOMPARE(refused.value("error_code").toString(), QStringLiteral("team_checkout_blocked"));
        QCOMPARE(fixture.count(leader, "user.message"), 0);

        steered.hold("fetch");
        QVERIFY(QFile::remove(steered.directory.filePath("fail-fetch")));
        const auto reply = sendTurn(fixture, turnRequest(leader, "Check the checkout", 2));
        QTRY_VERIFY(steered.started("fetch"));
        QTest::qWait(1000);
        QVERIFY(!reply->has_value());
        steered.release("fetch");
        QTRY_VERIFY_WITH_TIMEOUT(reply->has_value(), 20000);
        QVERIFY2((*reply)->value("ok").toBool(), qPrintable(text(**reply)));
        QVERIFY(QFileInfo::exists(QDir(checkout).filePath("next-only")));
        QCOMPARE(upstreamOf(checkout, leaderBranchOf(created)),
                 QStringLiteral("origin/release/next"));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.completed"), 1, 20000);
        QVERIFY(!steered.overlapped());
#endif
    }

    void fetchingKeepsTheRepositorysSshCommand() {
#if defined(Q_OS_WIN)
        QSKIP("The fake ssh command is a shell script.");
#else
        // A remote reached over ssh, through the command the repository configures. The fake
        // ssh serves the request locally and records the options it was given.
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString repository = root.filePath("repo");
        seedRepository(repository);
        const QString log = root.filePath("ssh.log");
        const QString fakeSsh = root.filePath("fake-ssh");
        {
            QFile script(fakeSsh);
            QVERIFY(script.open(QIODevice::WriteOnly));
            script.write("#!/bin/sh\n"
                         "printf '%s\\n' \"$*\" >> \"$(dirname \"$0\")/ssh.log\"\n"
                         "for last; do :; done\n"
                         "exec sh -c \"$last\"\n");
            script.close();
            QVERIFY(script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                          QFileDevice::ExeOwner));
        }
        git(repository,
            {"remote", "set-url", "origin", "ssh://git@example.invalid" + repository + ".git"});
        git(repository, {"config", "core.sshCommand", fakeSsh + " -o IdentitiesOnly=yes"});

        faifocode::daemon::teams::Team team;
        team.repository = repository;
        team.integrationBranch = "release/team";
        QCOMPARE(faifocode::daemon::team_git::fetchIntegration(team),
                 faifocode::daemon::team_git::IntegrationFetch::fetched);
        QCOMPARE(ref(repository, "refs/remotes/origin/release/team"), ref(repository, "HEAD"));

        QFile recorded(log);
        QVERIFY(recorded.open(QIODevice::ReadOnly));
        const QString options = QString::fromUtf8(recorded.readAll());
        QVERIFY2(options.contains("-o IdentitiesOnly=yes"), qPrintable(options));
        QVERIFY2(options.contains("-o BatchMode=yes"), qPrintable(options));
#endif
    }
};

QTEST_GUILESS_MAIN(TeamLeaderCheckoutTest)
#include "TeamLeaderCheckoutTest.moc"
