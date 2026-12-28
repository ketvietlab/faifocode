// T-28: a team command is answered before its slow consequences run. The change is stored
// before the reply; pointing members at their worktrees and sending their messages follow
// it, in order, once, also across a restart. Git here is a wrapper that takes 2 s a call.
#include "AgentTestFixture.h"
#include "TeamReplyDiagnostics.h"
#include "TestPaths.h"
#include "storage/LocalJournal.h"
#include "teams/TeamCoordinator.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QStandardPaths>
#include <QTest>
#include <QTimer>

#include <algorithm>
#include <memory>
#include <utility>
#ifdef Q_OS_LINUX
#include <sys/statvfs.h>
#include <unistd.h>
#endif

using namespace faifocode;
using namespace faifocode::daemon;

namespace {

struct SlowGit final {
    QByteArray path = qgetenv("PATH");
    bool installed = false;

    // Two seconds by default. The session runtime gives up on a git call after two seconds,
    // so a worktree switch is only carried out with a shorter delay.
    explicit SlowGit(const QString& directory, const QByteArray& seconds = "2",
                     const QString& startedFile = {}) {
        const QString real = QStandardPaths::findExecutable(QStringLiteral("git"));
        QFile script(directory + QStringLiteral("/git"));
        if (real.isEmpty() || !QDir().mkpath(directory) || !script.open(QIODevice::WriteOnly))
            return;
        script.write("#!/bin/sh\n");
        if (!startedFile.isEmpty())
            script.write(": > '" + startedFile.toUtf8().replace("'", "'\\''") + "'\n");
        script.write("sleep " + seconds + "\nexec '" + real.toUtf8() + "' \"$@\"\n");
        script.close();
        installed = script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        qputenv("PATH", directory.toUtf8() + ':' + path);
    }
    ~SlowGit() { qputenv("PATH", path); }
    SlowGit(const SlowGit&) = delete;
    SlowGit& operator=(const SlowGit&) = delete;
};

// The budget shows that a slow git does not hold a reply. SlowGit is a POSIX shell script, so
// Windows runs the real git, and a tight budget there would only measure the runner's disk.
#ifdef Q_OS_WIN
constexpr qint64 replyBudgetMs = 60000;
#else
constexpr qint64 replyBudgetMs = 100;
#endif

// The budget is about git, not the disk: every reply waits for the journal's fsync, which takes
// longer than the whole budget while something else writes to the same disk. On Linux the
// fixtures go to memory where it can hold them and run the git wrapper.
void keepFixturesOffTheDisk() {
#ifdef Q_OS_LINUX
    const char* memory = "/dev/shm";
    struct statvfs info{};
    if (statvfs(memory, &info) == 0 && !(info.f_flag & ST_NOEXEC) &&
        quint64(info.f_bavail) * info.f_frsize > 256ULL * 1024 * 1024 &&
        access(memory, W_OK | X_OK) == 0)
        qputenv("TMPDIR", memory);
    qInfo("fixtures in %s", qPrintable(QDir::tempPath()));
#endif
}

} // namespace

class TeamReplyTest final : public QObject {
    Q_OBJECT

    std::unique_ptr<agent_test::Fixture> fixture_;
    QString teamId_;
    QString leader_;
    QStringList developers_;

    QJsonObject command(const QString& type, const QJsonObject& payload) {
        return fixture_->host->handleCommand(agent_test::request(type, payload), "desktop-test");
    }

    // Sends a command as the desktop does and measures until its reply.
    QJsonObject timed(const QString& type, const QJsonObject& payload, qint64* elapsed) {
        QJsonObject reply;
        QElapsedTimer clock;
        clock.start();
        fixture_->host->handleCommandDeferred(agent_test::request(type, payload), "desktop-test",
                                              [&](const QJsonObject& result) {
                                                  reply = result;
                                                  *elapsed = clock.elapsed();
                                              });
        if (reply.isEmpty())
            (void)QTest::qWaitFor([&] { return !reply.isEmpty(); }, 60000);
        return reply;
    }

    // Sends a command through the event loop, as a client's socket delivers it, and measures
    // the wait before it is handled and the time until its reply.
    QJsonObject queued(const QString& type, const QJsonObject& payload, qint64* waited,
                       qint64* total) {
        QJsonObject reply;
        QElapsedTimer clock;
        clock.start();
        QTimer::singleShot(0, [&] {
            *waited = clock.elapsed();
            fixture_->host->handleCommandDeferred(agent_test::request(type, payload),
                                                  "desktop-test", [&](const QJsonObject& result) {
                                                      reply = result;
                                                      *total = clock.elapsed();
                                                  });
        });
        (void)QTest::qWaitFor([&] { return !reply.isEmpty(); }, 60000);
        return reply;
    }

    static bool isAssignment(const AgentMessageRecord& message) {
        return message.kind == "assignment" || message.kind == "planning_assignment";
    }

    int assignments() const {
        int total = 0;
        for (const QString& developer : developers_)
            for (const auto& message : fixture_->journal->agentMessagesOf(developer, 1, 50))
                total += isAssignment(message) ? 1 : 0;
        return total;
    }

    void assignByTheLeader(const QString& taskId, const QString& developer) {
        QJsonObject reply;
        fixture_->host->handleAgentCommandDeferred(
            fixture_->host->agentToken(leader_), "agents.team_task_assign",
            {{"task_id", taskId}, {"owner", fixture_->number(developer)}},
            [&](const QJsonObject& result) { reply = result; });
        QTRY_VERIFY_WITH_TIMEOUT(!reply.isEmpty(), 30000);
        QVERIFY2(reply.value("ok").toBool(), qPrintable(agent_test::text(reply)));
    }

    // Where a conversation stands, and how many times it was switched, as the journal has it.
    std::pair<QString, qint64> standing(const QString& sessionId) const {
        const auto stored = fixture_->journal->readSessions();
        if (stored)
            for (const auto& session : *stored)
                if (session.id == sessionId)
                    return {QFileInfo(session.worktreePath).canonicalFilePath(),
                            session.contextRevision};
        return {};
    }

    QJsonObject team() {
        return command("team.get", {{"team_id", teamId_}}).value("team").toObject();
    }

    QByteArray failureMetadata(const QString& phase) {
        auto current = team();
        QJsonArray tasks;
        for (const auto& value : current.value("tasks").toArray()) {
            if (tasks.size() == 8)
                break;
            const auto summary = value.toObject();
            const auto page = command(
                "team.task.get",
                {{"team_id", teamId_}, {"task_id", summary.value("id")}, {"history_limit", 6}});
            auto task = page.value("ok").toBool() ? page.value("task").toObject() : summary;
            task.insert("history_read_ok", page.value("ok").toBool());
            task.insert("history_read_error_code", page.value("error_code"));
            tasks.append(task);
        }
        current.insert("tasks", tasks);
        QJsonArray owners;
        if (const auto stored = fixture_->journal->readSessions())
            for (const auto& session : *stored) {
                if (!developers_.contains(session.id))
                    continue;
                auto row = fixture_->host->handleCommand(
                    agent_test::request("session.pending_approvals", {}, session.id,
                                        session.generation),
                    "desktop-test");
                row.insert("id", session.id);
                row.insert("state", session.state);
                row.insert("adapter", session.adapter);
                row.insert("worktree", session.worktreePath);
                row.insert("generation", session.generation);
                row.insert("context_revision", session.contextRevision);
                row.insert("turn_sequence", session.currentTurnSequence);
                row.insert("completed_turns", fixture_->count(session.id, "turn.completed"));
                owners.append(row);
            }
        return QJsonDocument(team_reply_test::failureMetadata(phase, current, owners,
                                                              fixture_->directory.path()))
            .toJson(QJsonDocument::Compact);
    }

    // T-32: Start, then the first developer's conversation stands in T-1's worktree with its
    // assignment turn over. Returns that worktree.
    QString startedInItsWorktree() {
        const QString plan = openDecision("first_plan");
        if (!command("team.decision.answer",
                     {{"team_id", teamId_}, {"decision_id", plan}, {"choice", "Start"}})
                 .value("ok")
                 .toBool())
            return {};
        QString worktree;
        for (const QJsonValue& value : team().value("tasks").toArray())
            if (value.toObject().value("id").toString() == QStringLiteral("T-1"))
                worktree =
                    QFileInfo(value.toObject().value("worktree").toString()).canonicalFilePath();
        const QString developer = developers_.at(0);
        if (worktree.isEmpty() ||
            !QTest::qWaitFor([&] { return standing(developer).first == worktree; }, 30000) ||
            !QTest::qWaitFor(
                [&] { return fixture_->count(developer, QStringLiteral("turn.completed")) > 0; },
                30000))
            return {};
        QTest::qWait(200);
        return worktree;
    }

    QJsonObject handover(qint64* waited, qint64* total) {
        return queued("team.task.handover",
                      {{"team_id", teamId_},
                       {"task_id", "T-1"},
                       {"owner", developers_.at(1)},
                       {"reason", "Developer 1 is on the API"}},
                      waited, total);
    }

    // The task says nothing of a previous owner that could not leave.
    bool noWaitingMove() {
        const QJsonObject current = team();
        if (!current.value("relocations").toArray().isEmpty())
            return false;
        for (const QJsonValue& value : current.value("tasks").toArray())
            for (const QJsonValue& entry : value.toObject().value("history").toArray())
                if (entry.toObject().value("text").toString().contains("when its turn ends"))
                    return false;
        return true;
    }

    QString openDecision(const QString& kind) {
        const QJsonObject team =
            command("team.get", {{"team_id", teamId_}}).value("team").toObject();
        for (const QJsonValue& value : team.value("decisions").toArray())
            if (value.toObject().value("kind").toString() == kind &&
                value.toObject().value("state").toString() == QStringLiteral("open"))
                return value.toObject().value("id").toString();
        return {};
    }

  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        keepFixturesOffTheDisk();
    }

    // A team with two developers whose first plan (T-1, T-2) waits for the user's Start.
    void init() {
        fixture_ = std::make_unique<agent_test::Fixture>();
        QVERIFY(fixture_->open(true));
        const QString repository = fixture_->directory.filePath("shop");
        QVERIFY(QDir().mkpath(repository));
        for (const QStringList& arguments :
             {QStringList{"init", "-q", "-b", "integration"},
              QStringList{"-c", "user.email=t@example.com", "-c", "user.name=T", "commit", "-q",
                          "--allow-empty", "-m", "start"}}) {
            QProcess process;
            process.setWorkingDirectory(repository);
            process.start("git", arguments);
            QVERIFY(process.waitForFinished(15000) && process.exitCode() == 0);
        }
        const QJsonObject created = command(
            "team.create",
            {{"repository", repository},
             {"name", "Shop"},
             {"integration_branch", "integration"},
             {"plan", QJsonObject{{"leader", QJsonObject{{"provider", "claude"}}},
                                  {"developers", QJsonObject{{"count", 2}, {"provider", "claude"}}},
                                  {"reviewer", QJsonObject{{"provider", "claude"}}}}}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        const QJsonObject team = created.value("team").toObject();
        teamId_ = team.value("id").toString();
        const QJsonArray members = team.value("members").toArray();
        leader_ = members.at(0).toObject().value("session_id").toString();
        developers_ = {members.at(1).toObject().value("session_id").toString(),
                       members.at(2).toObject().value("session_id").toString()};
        for (const QString& title : {"Cart", "Api"})
            QVERIFY(command("team.task.create", {{"team_id", teamId_}, {"title", title}})
                        .value("ok")
                        .toBool());
        assignByTheLeader("T-1", developers_.at(0));
        assignByTheLeader("T-2", developers_.at(1));
        QCOMPARE(assignments(), 0);
        QVERIFY(!openDecision("first_plan").isEmpty());
        // Each worktree's setup is read after its assignment is answered. A slow git put on
        // PATH by a test would else be met by that read, before the command under test.
        QVERIFY(fixture_->host->waitForTeamGitForTest(30000));
    }

    void cleanup() { fixture_.reset(); }

    // Criteria 2 and 3: Start is answered at once, with the decision answered in the reply;
    // the assignments follow in their order.
    void startIsAnsweredBeforeTheAssignmentsAreSent() {
        FAIFOCODE_SKIP_ON_WINDOWS(
            "the fixture is a POSIX shell script (fake git/gh) that Windows cannot run");
        const QString plan = openDecision("first_plan");
        const QString gitStarted = fixture_->directory.filePath("start-git-started");
        const SlowGit slow(fixture_->directory.filePath("bin"), "0.5", gitStarted);
        QVERIFY(slow.installed);
        QJsonObject reply;
        int assignmentsAtReply = -1;
        bool gitStartedAtReply = true;
        fixture_->host->handleCommandDeferred(
            agent_test::request("team.decision.answer",
                                {{"team_id", teamId_}, {"decision_id", plan}, {"choice", "Start"}}),
            "desktop-test", [&](const QJsonObject& result) {
                assignmentsAtReply = assignments();
                gitStartedAtReply = QFileInfo::exists(gitStarted);
                reply = result;
            });
        QTRY_VERIFY_WITH_TIMEOUT(!reply.isEmpty(), 30000);
        QVERIFY2(reply.value("ok").toBool(), qPrintable(agent_test::text(reply)));
        // ADR 0114 promises reply-before-outbox ordering, independent of the time
        // needed to commit the decision or schedule this process on a shared runner.
        QCOMPARE(assignmentsAtReply, 0);
        QVERIFY2(!gitStartedAtReply, "Deferred Git ran before the Start reply.");
        const QJsonObject team = reply.value("team").toObject();
        QVERIFY(team.value("plan_approved").toBool());
        for (const QJsonValue& value : team.value("decisions").toArray())
            if (value.toObject().value("id").toString() == plan)
                QCOMPARE(value.toObject().value("state").toString(), QStringLiteral("answered"));
        QVERIFY(!team.contains("outbox"));
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(gitStarted), 30000);
        QTRY_COMPARE_WITH_TIMEOUT(assignments(), 2, 30000);
        QCOMPARE(fixture_->journal->agentMessagesOf(developers_.at(0), 1, 50)
                     .first()
                     .body.contains("T-1"),
                 true);
        QCOMPARE(fixture_->journal->agentMessagesOf(developers_.at(1), 1, 50)
                     .first()
                     .body.contains("T-2"),
                 true);
    }

    // Criterion 4: the daemon stops between the reply and the assignments. The next start
    // sends each of them once.
    void aRestartAfterTheReplySendsTheAssignmentsOnce() {
        const QString plan = openDecision("first_plan");
        qint64 elapsed = -1;
        const QJsonObject reply =
            timed("team.decision.answer",
                  {{"team_id", teamId_}, {"decision_id", plan}, {"choice", "Start"}}, &elapsed);
        QVERIFY(reply.value("ok").toBool());
        // No event has run since the reply: the consequences are only stored.
        fixture_->restart(true);
        QTRY_COMPARE_WITH_TIMEOUT(assignments(), 2, 30000);
        QTest::qWait(500);
        fixture_->restart(true);
        QTest::qWait(500);
        QCOMPARE(assignments(), 2);
    }

    void aPostedAssignmentLetsItsPrerequisiteAndAnswerThrough() {
        QVERIFY(!startedInItsWorktree().isEmpty());
        const QString developer = developers_.first();
        const QString prerequisite = "T-3";
        const QString followUp = "T-4";
        for (const QString& title : {"Lane prerequisite", "Lane follow-up"})
            QVERIFY(command("team.task.create", {{"team_id", teamId_}, {"title", title}})
                        .value("ok")
                        .toBool());
        const auto task = [&](const QString& id) {
            for (const auto& value : team().value("tasks").toArray())
                if (value.toObject().value("id") == id)
                    return value.toObject();
            return QJsonObject{};
        };
        const auto messages = [&](const QString& text, const QString& state) {
            int total = 0;
            for (const auto& message : fixture_->journal->agentMessagesOf(developer, 1, 50))
                total += message.body.contains(text) && message.state == state;
            return total;
        };
        const auto turns = [&] { return fixture_->count(developer, "turn.completed"); };
        const int initialTurns = turns();
        bool dependencyAdded = false;
        bool observedPosted = false;
        // The switch emits before the outbox posts. The queued callback runs after the
        // post, before the broker's delivery timer, so the dependency changes in that gap.
        const auto connection = connect(
            fixture_->host.get(), &SessionHost::eventReady, this, [&](const QJsonObject& event) {
                if (event.value("session_id") != developer ||
                    event.value("event_type") != "conversation.context_changed")
                    return;
                QTimer::singleShot(0, fixture_->host.get(), [&] {
                    observedPosted = messages("Lane follow-up", "queued") == 1;
                    dependencyAdded =
                        command("team.task.update", {{"team_id", teamId_},
                                                     {"task_id", followUp},
                                                     {"depends_on", QJsonArray{prerequisite}}})
                            .value("ok")
                            .toBool();
                });
            });
        assignByTheLeader(followUp, developer);
        QTRY_VERIFY_WITH_TIMEOUT(dependencyAdded, 15000);
        disconnect(connection);
        QVERIFY(observedPosted);
        QCOMPARE(turns(), initialTurns);
        assignByTheLeader(prerequisite, developer);
        QTRY_COMPARE_WITH_TIMEOUT(turns(), initialTurns + 1, 15000);
        QCOMPARE(messages("Lane prerequisite", "delivered"), 1);
        QCOMPARE(messages("Lane follow-up", "queued"), 1);
        const auto prerequisiteCheckout = standing(developer);
        QCOMPARE(prerequisiteCheckout.first,
                 QFileInfo(task(prerequisite).value("worktree").toString()).canonicalFilePath());
        QVERIFY(fixture_
                    ->agents(developer, "agents.team_task_update",
                             {{"task_id", prerequisite}, {"state", "in_progress"}})
                    .value("ok")
                    .toBool());
        fixture_->restart(true);
        QVERIFY(fixture_
                    ->agents(leader_, "agents.team_decision_raise",
                             {{"task_id", prerequisite},
                              {"question", "Continue the lane?"},
                              {"choices", QJsonArray{"Continue", "Wait"}}})
                    .value("ok")
                    .toBool());
        QVERIFY(command("team.decision.answer", {{"team_id", teamId_},
                                                 {"decision_id", openDecision("question")},
                                                 {"choice", "Continue"}})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(turns(), initialTurns + 2, 15000);
        QCOMPARE(messages("Continue the lane?", "delivered"), 1);
        QCOMPARE(standing(developer), prerequisiteCheckout);
        QVERIFY(command("team.task.move", {{"team_id", teamId_},
                                           {"task_id", followUp},
                                           {"state", "blocked"},
                                           {"note", "Awaiting the prerequisite"}})
                    .value("ok")
                    .toBool());

        const auto busy = fixture_->host->handleCommand(
            agent_test::request("session.start_turn",
                                {{"prompt", "needs-approval"},
                                 {"expected_context_revision", prerequisiteCheckout.second}},
                                developer, 1),
            "desktop-test");
        QVERIFY2(busy.value("ok").toBool(), qPrintable(agent_test::text(busy)));
        QVERIFY(command("team.task.move", {{"team_id", teamId_},
                                           {"task_id", prerequisite},
                                           {"state", "done"},
                                           {"user_override", true},
                                           {"note", "Prerequisite verified"}})
                    .value("ok")
                    .toBool());
        QTest::qWait(5500);
        QCOMPARE(standing(developer), prerequisiteCheckout);
        QCOMPARE(messages("Lane follow-up", "queued"), 1);
        QCOMPARE(messages("Lane follow-up", "delivered"), 0);

        fixture_->restart(true);
        QTRY_COMPARE_WITH_TIMEOUT(messages("Lane follow-up", "delivered"), 1, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(turns(), initialTurns + 3, 15000);
        QCOMPARE(standing(developer).first,
                 QFileInfo(task(followUp).value("worktree").toString()).canonicalFilePath());
        fixture_->restart(true);
        QTest::qWait(500);
        QCOMPARE(turns(), initialTurns + 3);
        QCOMPARE(messages("Lane follow-up", "delivered"), 1);
        QCOMPARE(messages("Lane follow-up", "queued"), 0);
        QCOMPARE(messages("The task's dependencies are now clear", "delivered"), 0);
    }

    void aDeliveredAssignmentStillInTheOutboxDoesNotSuppressResume() {
        const QString worktree = startedInItsWorktree();
        QVERIFY(!worktree.isEmpty());
        const QString developer = developers_.first();
        const auto queuedForTask = [&](const QString& kind) {
            const auto* coordinator = fixture_->host->findChild<teams::TeamCoordinator*>();
            const auto* current = coordinator->team(teamId_.toLongLong());
            return std::count_if(
                current->outbox.cbegin(), current->outbox.cend(), [&](const QJsonValue& value) {
                    const auto message = value.toObject();
                    return message.value("task_id") == "T-1" && message.value("kind") == kind;
                });
        };
        const auto deliveredResumes = [&] {
            const auto messages = fixture_->journal->agentMessagesOf(developer, 1, 50);
            return std::count_if(messages.cbegin(), messages.cend(), [](const auto& message) {
                return message.state == "delivered" &&
                       message.body.contains("The task's dependencies are now clear");
            });
        };
        const auto setDependencies = [&](const QJsonArray& dependencies) {
            return command("team.task.update",
                           {{"team_id", teamId_}, {"task_id", "T-1"}, {"depends_on", dependencies}})
                .value("ok")
                .toBool();
        };
        QVERIFY(setDependencies(QJsonArray{"T-2"}));
        QVERIFY(command("team.task.move", {{"team_id", teamId_},
                                           {"task_id", "T-1"},
                                           {"state", "blocked"},
                                           {"note", "Waiting for T-2"}})
                    .value("ok")
                    .toBool());
        QCOMPARE(queuedForTask("assignment"), 1);
        QCOMPARE(deliveredResumes(), 0);
        QVERIFY(setDependencies(QJsonArray{}));
        QCOMPARE(queuedForTask("dependency_resume"), 1);
        fixture_->restart(true);
        QTRY_COMPARE_WITH_TIMEOUT(deliveredResumes(), 1, 15000);
        QCOMPARE(standing(developer).first, worktree);
        fixture_->restart(true);
        QTRY_COMPARE_WITH_TIMEOUT(queuedForTask("dependency_resume"), 0, 8000);
        QCOMPARE(deliveredResumes(), 1);
    }

    void aDeletingTeamKeepsItsAssignmentsQueuedUntilDeletionEnds() {
        const auto developer = developers_.first();
        const auto before = standing(developer);
        const int turns = fixture_->count(developer, "turn.started");
        qint64 elapsed = -1;
        QVERIFY(timed("team.decision.answer",
                      {{"team_id", teamId_},
                       {"decision_id", openDecision("first_plan")},
                       {"choice", "Start"}},
                      &elapsed)
                    .value("ok")
                    .toBool());
        auto* coordinator = fixture_->host->findChild<teams::TeamCoordinator*>();
        QVERIFY(coordinator);
        const qint64 id = teamId_.toLongLong();
        coordinator->beginDeletion(id);
        QTest::qWait(500);
        QCOMPARE(standing(developer), before);
        QCOMPARE(fixture_->count(developer, "turn.started"), turns);
        QCOMPARE(assignments(), 0);
        coordinator->endDeletion(id);
        QTRY_COMPARE_WITH_TIMEOUT(fixture_->count(developer, "turn.completed"), 1, 30000);
        QVERIFY(standing(developer).first != before.first);
        fixture_->restart(true);
        QTest::qWait(500);
        QCOMPARE(fixture_->count(developer, "turn.completed"), 1);
        int delivered = 0;
        for (const auto& message : fixture_->journal->agentMessagesOf(developer, 1, 50))
            delivered += message.state == "delivered" && isAssignment(message);
        QCOMPARE(delivered, 1);
    }

    // Criterion 5: a pause sent while the assignments are still out is answered at once; what
    // Start released before it is still sent, and refusals are decided before the reply.
    void aSecondCommandIsAnsweredWithoutWaiting() {
        FAIFOCODE_SKIP_ON_WINDOWS(
            "the fixture is a POSIX shell script (fake git/gh) that Windows cannot run");
        const QString plan = openDecision("first_plan");
        const QString gitStarted = fixture_->directory.filePath("second-command-git-started");
        const SlowGit slow(fixture_->directory.filePath("bin"), "0.5", gitStarted);
        QVERIFY(slow.installed);
        QJsonObject started;
        QJsonObject paused;
        QJsonObject again;
        bool pauseBeforeOutbox = false;
        bool refusalBeforeOutbox = false;
        // Send the next command from the preceding reply callback: the event loop
        // has not yet released Start's deferred Git or assignment messages.
        fixture_->host->handleCommandDeferred(
            agent_test::request("team.decision.answer",
                                {{"team_id", teamId_}, {"decision_id", plan}, {"choice", "Start"}}),
            "desktop-test", [&](const QJsonObject& result) {
                started = result;
                fixture_->host->handleCommandDeferred(
                    agent_test::request("team.update", {{"team_id", teamId_}, {"paused", true}}),
                    "desktop-test", [&](const QJsonObject& result) {
                        paused = result;
                        pauseBeforeOutbox = assignments() == 0 && !QFileInfo::exists(gitStarted);
                        fixture_->host->handleCommandDeferred(
                            agent_test::request(
                                "team.decision.answer",
                                {{"team_id", teamId_}, {"decision_id", plan}, {"choice", "Start"}}),
                            "desktop-test", [&](const QJsonObject& result) {
                                again = result;
                                refusalBeforeOutbox =
                                    assignments() == 0 && !QFileInfo::exists(gitStarted);
                            });
                    });
            });
        QTRY_VERIFY_WITH_TIMEOUT(!again.isEmpty(), 30000);
        QVERIFY2(started.value("ok").toBool(), qPrintable(agent_test::text(started)));
        QVERIFY2(paused.value("ok").toBool(), qPrintable(agent_test::text(paused)));
        QVERIFY(paused.value("team").toObject().value("paused").toBool());
        QVERIFY2(pauseBeforeOutbox, "Pause waited for Start's deferred work.");
        QCOMPARE(again.value("error_code").toString(), QStringLiteral("decision_closed"));
        QVERIFY2(refusalBeforeOutbox, "The closed-decision reply waited for deferred work.");
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(gitStarted), 30000);
        QTRY_COMPARE_WITH_TIMEOUT(assignments(), 2, 30000);
        // Resuming releases nothing that was sent already. Observe its reply before
        // the next event-loop checkpoint, not against the runner's wall clock.
        QJsonObject resumed;
        int assignmentsAtResume = -1;
        bool checkpoint = false;
        bool resumeBeforeCheckpoint = false;
        QTimer::singleShot(0, [&] { checkpoint = true; });
        fixture_->host->handleCommandDeferred(
            agent_test::request("team.update", {{"team_id", teamId_}, {"paused", false}}),
            "desktop-test", [&](const QJsonObject& result) {
                resumed = result;
                assignmentsAtResume = assignments();
                resumeBeforeCheckpoint = !checkpoint;
            });
        QTRY_VERIFY_WITH_TIMEOUT(!resumed.isEmpty(), 30000);
        QVERIFY(resumed.value("ok").toBool());
        QVERIFY(!resumed.value("team").toObject().value("paused").toBool());
        QVERIFY2(resumeBeforeCheckpoint, "Resume waited for deferred event-loop work.");
        QCOMPARE(assignmentsAtResume, 2);
        QTRY_VERIFY_WITH_TIMEOUT(checkpoint, 30000);
        QTest::qWait(500);
        QCOMPARE(assignments(), 2);
    }

    // Criteria 5 and 6: once the outbox has started a member's worktree switch, its git runs
    // off the daemon's thread: the event loop keeps turning, a next command is answered at
    // once, and the assignments still arrive in their order, each once.
    void theOutboxGitHoldsUpNothing() {
        const QString plan = openDecision("first_plan");
        // Half a second per call: a switch's two calls block a synchronous daemon for a second,
        // and stay well inside the runtime's two-second git limit on a busy machine.
        const SlowGit slow(fixture_->directory.filePath("bin"), "0.5");
        QVERIFY(slow.installed);
        qint64 elapsed = -1;
        QVERIFY(timed("team.decision.answer",
                      {{"team_id", teamId_}, {"decision_id", plan}, {"choice", "Start"}}, &elapsed)
                    .value("ok")
                    .toBool());
        QElapsedTimer loop;
        loop.start();
        QTest::qWait(50); // The outbox starts its first switch here.
        qInfo("event loop: 50 ms wait took %lld ms while the outbox's git runs", loop.elapsed());
        QVERIFY2(loop.elapsed() < 400, qPrintable(QString::number(loop.elapsed())));
        QCOMPARE(assignments(), 0);
        // Commands sent through the event loop while the switches' git runs (two entries of
        // two calls of half a second each), with the members' turns that Start set off.
        for (int index = 0; index < 5; ++index) {
            qint64 waited = -1;
            qint64 total = -1;
            const QJsonObject created =
                queued("team.task.create",
                       {{"team_id", teamId_}, {"title", QStringLiteral("Search %1").arg(index)}},
                       &waited, &total);
            QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
            qInfo("team.task.create %d during the outbox's git: waited %lld ms, replied after "
                  "%lld ms, %d assignments sent",
                  index, waited, total, assignments());
            QVERIFY2(total < replyBudgetMs, qPrintable(QString::number(total)));
            QTest::qWait(100);
        }
        QTRY_COMPARE_WITH_TIMEOUT(assignments(), 2, 60000);
        const auto first = fixture_->journal->agentMessagesOf(developers_.at(0), 1, 50);
        const auto second = fixture_->journal->agentMessagesOf(developers_.at(1), 1, 50);
        QString t1;
        QString t2;
        for (const auto& message : first)
            if (isAssignment(message))
                t1 = message.createdAt;
        for (const auto& message : second)
            if (isAssignment(message))
                t2 = message.createdAt;
        QVERIFY2(!t1.isEmpty() && t1 <= t2, qPrintable(t1 + " " + t2));
        // Each owner's conversation stands in its task's worktree.
        const QJsonObject team =
            command("team.get", {{"team_id", teamId_}}).value("team").toObject();
        const auto stored = fixture_->journal->readSessions();
        QVERIFY(stored);
        int pointed = 0;
        for (const QJsonValue& value : team.value("tasks").toArray()) {
            const QJsonObject task = value.toObject();
            for (const auto& session : *stored)
                if (session.id == task.value("owner").toString() &&
                    !task.value("worktree").toString().isEmpty() &&
                    QFileInfo(session.worktreePath).canonicalFilePath() ==
                        QFileInfo(task.value("worktree").toString()).canonicalFilePath())
                    ++pointed;
        }
        QVERIFY2(pointed == 2, failureMetadata("outbox-owner-worktrees").constData());
        QTest::qWait(500);
        QCOMPARE(assignments(), 2);
    }

    // T-32, criteria 1 to 3: the previous owner stands in the handed-over worktree. The reply
    // comes before its switch out asks git; meanwhile the event loop turns and a next command
    // is answered at once; then it stands in the repository, switched once.
    void aHandoverIsAnsweredBeforeThePreviousOwnerLeaves() {
        const QString worktree = startedInItsWorktree();
        QVERIFY(!worktree.isEmpty());
        const QString previous = developers_.at(0);
        const qint64 revision = standing(previous).second;
        // Half a second a call: the synchronous switch held the reply for a second.
        const SlowGit slow(fixture_->directory.filePath("bin"), "0.5");
        QVERIFY(slow.installed);
        qint64 waited = -1;
        qint64 total = -1;
        const QJsonObject reply = handover(&waited, &total);
        QVERIFY2(reply.value("ok").toBool(), qPrintable(agent_test::text(reply)));
        qInfo("team.task.handover: waited %lld ms, replied after %lld ms", waited, total);
        QVERIFY2(total < replyBudgetMs, qPrintable(QString::number(total)));
        QCOMPARE(standing(previous).first, worktree);
        QElapsedTimer loop;
        loop.start();
        QTest::qWait(50);
        qInfo("event loop: 50 ms wait took %lld ms while the switch's git runs", loop.elapsed());
        QVERIFY2(loop.elapsed() < 400, qPrintable(QString::number(loop.elapsed())));
        const QJsonObject created = queued(
            "team.task.create", {{"team_id", teamId_}, {"title", "Search"}}, &waited, &total);
        QVERIFY(created.value("ok").toBool());
        qInfo("team.task.create during the switch's git: waited %lld ms, replied after %lld ms",
              waited, total);
        QVERIFY2(total < replyBudgetMs, qPrintable(QString::number(total)));
        const QString repository =
            QFileInfo(fixture_->directory.filePath("shop")).canonicalFilePath();
        QTRY_COMPARE_WITH_TIMEOUT(standing(previous).first, repository, 30000);
        QTRY_VERIFY_WITH_TIMEOUT(noWaitingMove(), 10000);
        // The new owner stands in the worktree, and the old one was switched once.
        QTRY_COMPARE_WITH_TIMEOUT(standing(developers_.at(1)).first, worktree, 30000);
        QTest::qWait(500);
        QCOMPARE(standing(previous).second, revision + 1);
    }

    // T-32, criterion 3: the daemon stops between the reply and the switch out. The next
    // start carries out the stored move, once.
    void aRestartBeforeThePreviousOwnerLeftMovesItOnce() {
        const QString worktree = startedInItsWorktree();
        QVERIFY(!worktree.isEmpty());
        const QString previous = developers_.at(0);
        const qint64 revision = standing(previous).second;
        qint64 waited = -1;
        qint64 total = -1;
        {
            const SlowGit slow(fixture_->directory.filePath("bin"), "0.5");
            QVERIFY(slow.installed);
            QVERIFY(handover(&waited, &total).value("ok").toBool());
            QCOMPARE(team().value("relocations").toArray().size(), 1);
            // No switch has been stored since the reply: the move is only stored.
            fixture_->restart(true);
        }
        QCOMPARE(standing(previous).first, worktree);
        const QString repository =
            QFileInfo(fixture_->directory.filePath("shop")).canonicalFilePath();
        QTRY_COMPARE_WITH_TIMEOUT(standing(previous).first, repository, 30000);
        QTRY_VERIFY_WITH_TIMEOUT(noWaitingMove(), 10000);
        fixture_->restart(true);
        QTest::qWait(500);
        QCOMPARE(standing(previous).first, repository);
        QCOMPARE(standing(previous).second, revision + 1);
    }

    // A message held while the team was paused is released by resume after the reply.
    void resumeIsAnsweredBeforeTheHeldMessagesAreSent() {
        FAIFOCODE_SKIP_ON_WINDOWS(
            "the fixture is a POSIX shell script (fake git/gh) that Windows cannot run");
        qint64 elapsed = -1;
        QVERIFY(timed("team.decision.answer",
                      {{"team_id", teamId_},
                       {"decision_id", openDecision("first_plan")},
                       {"choice", "Start"}},
                      &elapsed)
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(assignments(), 2, 30000);
        // Message delivery precedes the fake agent finishing its turn. A busy
        // conversation can refuse the later worktree switch before Git is called.
        for (const QString& developer : developers_)
            QTRY_VERIFY_WITH_TIMEOUT(
                fixture_->count(developer, QStringLiteral("turn.completed")) > 0, 30000);
        QVERIFY(
            command("team.update", {{"team_id", teamId_}, {"paused", true}}).value("ok").toBool());
        QVERIFY(command("team.task.create", {{"team_id", teamId_}, {"title", "Docs"}})
                    .value("ok")
                    .toBool());
        assignByTheLeader("T-3", developers_.at(0));
        QCOMPARE(assignments(), 2);
        QVERIFY(fixture_->host->waitForTeamGitForTest(30000));
        const QString gitStarted = fixture_->directory.filePath("resume-git-started");
        const SlowGit slow(fixture_->directory.filePath("bin"), "0.5", gitStarted);
        QVERIFY(slow.installed);
        QJsonObject resumed;
        int assignmentsAtReply = -1;
        bool gitStartedAtReply = true;
        fixture_->host->handleCommandDeferred(
            agent_test::request("team.update", {{"team_id", teamId_}, {"paused", false}}),
            "desktop-test", [&](const QJsonObject& result) {
                assignmentsAtReply = assignments();
                gitStartedAtReply = QFileInfo::exists(gitStarted);
                resumed = result;
            });
        QTRY_VERIFY_WITH_TIMEOUT(!resumed.isEmpty(), 30000);
        QVERIFY2(resumed.value("ok").toBool(), qPrintable(agent_test::text(resumed)));
        // ADR 0114 orders the reply before deferred Git and message delivery. Wall time
        // also includes the journal commit and scheduler delays, so observe that order.
        QCOMPARE(assignmentsAtReply, 2);
        QVERIFY2(!gitStartedAtReply, "Deferred Git ran before the resume reply.");
        QVERIFY(!resumed.value("team").toObject().value("paused").toBool());
        QTRY_VERIFY2_WITH_TIMEOUT(QFileInfo::exists(gitStarted),
                                  failureMetadata("resume-git-start").constData(), 30000);
        QTRY_COMPARE_WITH_TIMEOUT(assignments(), 3, 30000);
    }

    void diagnosticsExcludeInputsAndBoundHistory() {
        const QString sentinel = "synthetic-sensitive-input";
        QJsonArray history;
        for (int index = 0; index < 20; ++index)
            history.append(QJsonObject{
                {"kind", "worktree"}, {"text", "synthetic switch refused"}, {"token", sentinel}});
        const QJsonObject task{
            {"id", "T-1"},         {"owner", "fixture-owner"}, {"history", history},
            {"history_total", 20}, {"history_read_ok", true},  {"description", sentinel}};
        const QJsonObject approval{{"kind", "permission"},
                                   {"method", "fixture-method"},
                                   {"arguments", sentinel},
                                   {"token", sentinel}};
        const QJsonObject owner{{"id", "fixture-owner"},
                                {"state", "starting"},
                                {"pending_approvals", QJsonArray{approval}},
                                {"auth", sentinel}};
        const auto metadata =
            team_reply_test::failureMetadata("fixture-control", {{"tasks", QJsonArray{task}}},
                                             QJsonArray{owner}, fixture_->directory.path());
        const auto encoded = QJsonDocument(metadata).toJson(QJsonDocument::Compact);
        QVERIFY(!encoded.contains(sentinel.toUtf8()));
        const auto projected = metadata.value("tasks").toArray().first().toObject();
        QCOMPARE(projected.value("history_total"), 20);
        QCOMPARE(projected.value("history").toArray().size(), 6);
        QVERIFY(encoded.contains("synthetic switch refused"));
        QCOMPARE(metadata.value("owners").toArray().first().toObject().value("state"), "starting");
        QVERIFY(encoded.size() < 4096);
        const auto unread =
            team_reply_test::failureMetadata(
                "read-failed",
                {{"tasks",
                  QJsonArray{QJsonObject{{"id", "T-1"},
                                         {"history_read_ok", false},
                                         {"history_read_error_code", "synthetic_read_denied"}}}}},
                {}, fixture_->directory.path())
                .value("tasks")
                .toArray()
                .first()
                .toObject();
        QCOMPARE(unread.value("history_total").toInteger(), -1);
        QVERIFY(!unread.value("history_read_ok").toBool());
        QCOMPARE(unread.value("history_read_error_code"), "synthetic_read_denied");
        // Exercise the actual read-only collector too: an unread approval page must
        // not masquerade as an empty one in a failure diagnostic.
        const auto live = QJsonDocument::fromJson(failureMetadata("collector-control")).object();
        QCOMPARE(live.value("owners").toArray().size(), developers_.size());
        for (const auto& value : live.value("owners").toArray()) {
            const auto row = value.toObject();
            QVERIFY(!row.value("state").toString().isEmpty());
            QVERIFY(row.value("pending_approvals_read_ok").toBool());
        }
    }

    void collectorReadsRealWorktreeFailureHistory() {
        // Force a page whose total differs from its length. team.get intentionally
        // returns summaries without history; the collector must use team.task.get.
        for (int index = 0; index < 8; ++index)
            QVERIFY(command("team.task.update",
                            {{"team_id", teamId_},
                             {"task_id", "T-1"},
                             {"note", QStringLiteral("Synthetic note %1").arg(index)}})
                        .value("ok")
                        .toBool());
        const auto readTask = [&] {
            return command("team.task.get",
                           {{"team_id", teamId_}, {"task_id", "T-1"}, {"history_limit", 6}})
                .value("task")
                .toObject();
        };
        const auto checkout = readTask().value("worktree").toString();
        QVERIFY(!checkout.isEmpty());
        QVERIFY(QDir().rename(checkout, checkout + ".moved"));
        QVERIFY(QDir().mkpath(checkout));
        qint64 elapsed = -1;
        QVERIFY(timed("team.decision.answer",
                      {{"team_id", teamId_},
                       {"decision_id", openDecision("first_plan")},
                       {"choice", "Start"}},
                      &elapsed)
                    .value("ok")
                    .toBool());
        const auto worktreeError = [](const QJsonObject& page) {
            for (const auto& entry : page.value("history").toArray())
                if (entry.toObject().value("kind") == "worktree")
                    return entry.toObject().value("text").toString();
            return QString{};
        };
        QTRY_VERIFY_WITH_TIMEOUT(worktreeError(readTask()).contains("must be a Git worktree"),
                                 30000);
        QTRY_COMPARE_WITH_TIMEOUT(assignments(), 1, 30000);
        const auto owner = developers_.first();
        QCOMPARE(fixture_->start("claude", "needs-approval", owner,
                                 fixture_->directory.filePath("shop")),
                 owner);
        const auto pending = [&] {
            return fixture_->host
                ->handleCommand(agent_test::request("session.pending_approvals", {}, owner, 1),
                                "desktop-test")
                .value("pending_approvals")
                .toArray();
        };
        QTRY_VERIFY_WITH_TIMEOUT(!pending().isEmpty(), 10000);
        const auto page = readTask();
        QVERIFY(page.value("history_total").toInteger() > 6);
        QString expected = worktreeError(page);
        QVERIFY(expected.contains("must be a Git worktree"));
        expected.replace(fixture_->directory.path(), "<fixture>");
        const auto captured =
            QJsonDocument::fromJson(failureMetadata("worktree-error-control")).object();
        QJsonObject projected;
        for (const auto& task : captured.value("tasks").toArray())
            if (task.toObject().value("id") == "T-1")
                projected = task.toObject();
        QVERIFY(projected.value("history_read_ok").toBool());
        QCOMPARE(projected.value("history_total"), page.value("history_total"));
        QCOMPARE(projected.value("history").toArray().size(), 6);
        QString actual;
        for (const auto& entry : projected.value("history").toArray())
            if (entry.toObject().value("kind") == "worktree")
                actual = entry.toObject().value("worktree_error").toString();
        QCOMPARE(actual, expected.left(384));
        for (const auto& value : captured.value("owners").toArray())
            if (value.toObject().value("id") == owner) {
                QVERIFY(value.toObject().value("pending_approvals_read_ok").toBool());
                QCOMPARE(value.toObject().value("pending_approvals").toArray().size(), 1);
            }
    }
};

QTEST_GUILESS_MAIN(TeamReplyTest)
#include "TeamReplyTest.moc"
