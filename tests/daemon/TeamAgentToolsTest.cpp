// ADR 0114: the team_* tools per role, addressing by role and the role instructions, with
// the scripted fake providers. No real provider is started.
#include "AgentTestFixture.h"
#include "TestPaths.h"
#include "agents/AgentBroker.h"
#include "agents/AgentInstructions.h"
#include "agents/AgentMcpServer.h"
#include "teams/TeamRules.h"

#include <QFileInfo>
#include <QProcess>
#include <QScopeGuard>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTest>

using namespace agent_test;

namespace {

void git(const QString& directory, const QStringList& arguments) {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start("git", arguments);
    QVERIFY(process.waitForFinished(15000));
    QVERIFY2(process.exitCode() == 0, process.readAllStandardError().constData());
}

bool touch(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly);
}

QString state(const Fixture& fixture, const QString& sessionId) {
    for (const StoredSession& session : fixture.journal->sessions())
        if (session.id == sessionId)
            return session.state;
    return {};
}

// Why the wakes of the conversation's background jobs are held; empty when they are not.
QStringList heldWakes(const Fixture& fixture, const QString& sessionId) {
    const QString name = QUuid::createUuid().toString();
    QStringList reasons;
    {
        QSqlDatabase database = QSqlDatabase::addDatabase("QSQLITE", name);
        database.setDatabaseName(fixture.directory.filePath("journal.sqlite3"));
        if (!database.open())
            return {"unreadable"};
        QSqlQuery query(database);
        query.prepare("SELECT reason FROM managed_job_owner_fences WHERE owner_session_id=?");
        query.addBindValue(sessionId);
        if (!query.exec())
            return {"unreadable"};
        while (query.next())
            reasons << query.value(0).toString();
    }
    QSqlDatabase::removeDatabase(name);
    return reasons;
}

struct Team final {
    QString id;
    QString leader;
    QString developer;
    QString second;
    QString reviewer;
};

} // namespace

class TeamAgentToolsTest final : public QObject {
    Q_OBJECT

  private:
    // The answer of the last create(), for a refusal.
    QJsonObject lastCreated_;

    QJsonObject command(Fixture& fixture, const QString& type, const QJsonObject& payload) {
        return fixture.host->handleCommand(request(type, payload), "desktop-test");
    }

    Team create(Fixture& fixture, const QString& goal = {},
                const QString& name = QStringLiteral("Shop"),
                const QString& provider = QStringLiteral("claude"),
                const QString& developerProvider = QStringLiteral("codex")) {
        const QString repository = fixture.directory.filePath(name.toLower());
        QDir().mkpath(repository);
        git(repository, {"init", "-q", "-b", "integration"});
        git(repository, {"-c", "user.email=t@example.com", "-c", "user.name=T", "commit", "-q",
                         "--allow-empty", "-m", "start"});
        const QJsonObject created = command(
            fixture, "team.create",
            {{"repository", repository},
             {"name", name},
             {"goal", goal},
             {"integration_branch", "integration"},
             {"plan",
              QJsonObject{{"leader", QJsonObject{{"provider", provider}}},
                          {"developers",
                           QJsonObject{{"count", 2},
                                       {"provider", developerProvider},
                                       {"members", QJsonArray{QJsonObject{{"lane", "Web"}},
                                                              QJsonObject{{"lane", "Api"}}}}}},
                          {"reviewer", QJsonObject{{"provider", "claude"}}}}}});
        lastCreated_ = created;
        const QJsonArray members = created.value("team").toObject().value("members").toArray();
        if (members.size() != 4)
            return {};
        return {.id = created.value("team").toObject().value("id").toString(),
                .leader = members.at(0).toObject().value("session_id").toString(),
                .developer = members.at(1).toObject().value("session_id").toString(),
                .second = members.at(2).toObject().value("session_id").toString(),
                .reviewer = members.at(3).toObject().value("session_id").toString()};
    }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    // ADR 2026-12-09: the leader gives a task steps, adds a follow-up step, folds a To do task
    // into it and removes a step; a developer may do none of it.
    void theLeaderPlansStepsAndFoldsTasks() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture);
        QVERIFY(!team.id.isEmpty());
        const QJsonObject created = fixture.agents(
            team.leader, "agents.team_task_create",
            {{"title", "Checkout"},
             {"lane", "Web"},
             {"steps", QJsonArray{QJsonObject{{"title", "Build"}, {"criteria", QJsonArray{"Pays"}}},
                                  QJsonObject{{"title", "Check"},
                                              {"kind", "verify"},
                                              {"criteria", QJsonArray{"Tests pass"}}}}}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        QVERIFY(fixture
                    .agents(team.leader, "agents.team_task_create",
                            {{"title", "Receipt"}, {"criteria", QJsonArray{"Sends it"}}})
                    .value("ok")
                    .toBool());
        for (const auto& [tool, input] : QList<std::pair<QString, QJsonObject>>{
                 {"agents.team_task_step_add",
                  {{"task_id", "T-1"}, {"title", "Mine"}, {"criteria", QJsonArray{"A"}}}},
                 {"agents.team_task_step_remove", {{"task_id", "T-1"}, {"step", 1}}},
                 {"agents.team_task_fold", {{"task_id", "T-2"}, {"into", "T-1"}}}})
            QCOMPARE(fixture.agents(team.developer, tool, input).value("error_code").toString(),
                     QStringLiteral("role_forbidden"));
        const QJsonObject added = fixture.agents(team.leader, "agents.team_task_step_add",
                                                 {{"task_id", "T-1"},
                                                  {"title", "Fix the finding"},
                                                  {"kind", "follow_up"},
                                                  {"criteria", QJsonArray{"Finding closed"}}});
        QVERIFY2(added.value("ok").toBool(), qPrintable(text(added)));
        const QJsonObject folded = fixture.agents(team.leader, "agents.team_task_fold",
                                                  {{"task_id", "T-2"}, {"into", "T-1"}});
        QVERIFY2(folded.value("ok").toBool(), qPrintable(text(folded)));
        const QJsonObject task =
            command(fixture, "team.task.get", {{"team_id", team.id}, {"task_id", "T-1"}})
                .value("task")
                .toObject();
        QCOMPARE(task.value("steps").toArray().size(), 4);
        QCOMPARE(task.value("steps").toArray().at(2).toObject().value("kind").toString(),
                 QStringLiteral("follow_up"));
        QCOMPARE(task.value("steps").toArray().at(3).toObject().value("origin").toString(),
                 QStringLiteral("T-2"));
        QCOMPARE(task.value("criteria").toArray().at(3).toObject().value("step").toInt(), 3);
        QVERIFY(!command(fixture, "team.task.get", {{"team_id", team.id}, {"task_id", "T-2"}})
                     .value("ok")
                     .toBool());
        // The leader removes the follow-up by its number, from 1; the user removes the first
        // step by its index, from 0.
        const QJsonObject removed = fixture.agents(team.leader, "agents.team_task_step_remove",
                                                   {{"task_id", "T-1"}, {"step", 3}});
        QVERIFY2(removed.value("ok").toBool(), qPrintable(text(removed)));
        QCOMPARE(fixture
                     .agents(team.leader, "agents.team_task_step_remove",
                             {{"task_id", "T-1"}, {"step", 4}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("invalid_payload"));
        QVERIFY(command(fixture, "team.task.step.remove",
                        {{"team_id", team.id}, {"task_id", "T-1"}, {"step", 0}})
                    .value("ok")
                    .toBool());
        const QJsonObject left =
            command(fixture, "team.task.get", {{"team_id", team.id}, {"task_id", "T-1"}})
                .value("task")
                .toObject();
        QCOMPARE(left.value("steps").toArray().size(), 2);
        QCOMPARE(left.value("steps").toArray().at(0).toObject().value("title").toString(),
                 QStringLiteral("Check"));
        QCOMPARE(left.value("steps").toArray().at(1).toObject().value("origin").toString(),
                 QStringLiteral("T-2"));
        QCOMPARE(left.value("criteria").toArray().size(), 2);
        QCOMPARE(left.value("criteria").toArray().at(1).toObject().value("step").toInt(), 1);
        // The leader's list shows the progress of a task with steps.
        const QJsonArray rows =
            fixture.agents(team.leader, "agents.team_tasks").value("tasks").toArray();
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().toObject().value("steps").toString(), QStringLiteral("0/2"));
    }

    void eachRoleMayDoOnlyItsRow() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture);
        QVERIFY(!team.id.isEmpty());
        // Everyone reads the team.
        for (const QString& member : {team.leader, team.developer, team.reviewer}) {
            QVERIFY(fixture.agents(member, "agents.team_get").value("ok").toBool());
            QVERIFY(fixture.agents(member, "agents.team_tasks").value("ok").toBool());
        }
        QCOMPARE(fixture.agents(team.leader, "agents.team_get")
                     .value("you")
                     .toObject()
                     .value("role")
                     .toString(),
                 QStringLiteral("leader"));
        // The leader plans; developers and the reviewer may not.
        for (const QString& member : {team.developer, team.reviewer}) {
            const QJsonObject refused =
                fixture.agents(member, "agents.team_task_create", {{"title", "Mine"}});
            QCOMPARE(refused.value("error_code").toString(), QStringLiteral("role_forbidden"));
            QVERIFY(refused.value("error_message").toString().contains("leader"));
        }
        QJsonObject created = fixture.agents(
            team.leader, "agents.team_task_create",
            {{"title", "Cart"}, {"lane", "Web"}, {"criteria", QJsonArray{"Adds an item"}}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        QCOMPARE(created.value("task").toObject().value("id").toString(), QStringLiteral("T-1"));
        const QString developerNumber = fixture.number(team.developer);
        QCOMPARE(fixture
                     .agents(team.developer, "agents.team_task_assign",
                             {{"task_id", "T-1"}, {"owner", developerNumber}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("role_forbidden"));
        QCOMPARE(fixture
                     .agents(team.developer, "agents.team_task_criteria",
                             {{"task_id", "T-1"}, {"criteria", QJsonArray{"Changed"}}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("role_forbidden"));
        QCOMPARE(fixture
                     .agents(team.developer, "agents.team_lane_set",
                             {{"developer", developerNumber}, {"lane", "x"}, {"reason", "mine"}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("role_forbidden"));
        QCOMPARE(fixture.agents(team.developer, "agents.team_decision_raise", {{"question", "?"}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("role_forbidden"));
        // Nothing changed.
        QJsonObject task =
            command(fixture, "team.task.get", {{"team_id", team.id}, {"task_id", "T-1"}})
                .value("task")
                .toObject();
        QVERIFY(task.value("owner").toString().isEmpty());
        QCOMPARE(task.value("criteria").toArray().first().toObject().value("text").toString(),
                 QStringLiteral("Adds an item"));
        QVERIFY(fixture
                    .agents(team.leader, "agents.team_task_assign",
                            {{"task_id", "T-1"}, {"owner", "#" + developerNumber}})
                    .value("ok")
                    .toBool());
        // The leader edits and notes any task but does not move it or mark its criteria; the
        // reviewer reports on no task, and another developer cannot either.
        QVERIFY(fixture
                    .agents(team.leader, "agents.team_task_update",
                            {{"task_id", "T-1"},
                             {"note", "x"},
                             {"description", "Narrowed by the leader."},
                             {"depends_on", QJsonArray{}}})
                    .value("ok")
                    .toBool());
        for (const QJsonObject& owners :
             {QJsonObject{{"task_id", "T-1"}, {"state", "in_progress"}},
              QJsonObject{{"task_id", "T-1"},
                          {"met", QJsonArray{QJsonObject{{"index", 0}, {"met", true}}}}}})
            QCOMPARE(fixture.agents(team.leader, "agents.team_task_update", owners)
                         .value("error_code")
                         .toString(),
                     QStringLiteral("role_forbidden"));
        QCOMPARE(fixture
                     .agents(team.reviewer, "agents.team_task_update",
                             {{"task_id", "T-1"}, {"state", "in_progress"}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("role_forbidden"));
        QCOMPARE(fixture
                     .agents(team.second, "agents.team_task_update",
                             {{"task_id", "T-1"}, {"state", "in_progress"}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("not_owner"));
        QJsonObject updated =
            fixture.agents(team.developer, "agents.team_task_update",
                           {{"task_id", "T-1"},
                            {"state", "in_progress"},
                            {"note", "Started"},
                            {"met", QJsonArray{QJsonObject{{"index", 0}, {"met", true}}}}});
        QVERIFY2(updated.value("ok").toBool(), qPrintable(text(updated)));
        QCOMPARE(updated.value("task").toObject().value("state").toString(),
                 QStringLiteral("in_progress"));
        QCOMPARE(updated.value("task").toObject().value("criteria_met").toInt(), 1);
        // The leader renames a lane with a reason.
        QVERIFY(fixture
                    .agents(team.leader, "agents.team_lane_set",
                            {{"developer", developerNumber},
                             {"lane", "Storefront"},
                             {"reason", "docs too"}})
                    .value("ok")
                    .toBool());
        // T-19: only the leader voids a review round or accepts a review; T-1 has neither.
        for (const QString& member : {team.developer, team.reviewer})
            for (const char* operation : {"agents.team_review_void", "agents.team_review_decide"})
                QCOMPARE(fixture
                             .agents(member, operation,
                                     {{"task_id", "T-1"}, {"reason", "x"}, {"evidence", "y"}})
                             .value("error_code")
                             .toString(),
                         QStringLiteral("role_forbidden"));
        for (const char* operation : {"agents.team_review_void", "agents.team_review_decide"})
            QCOMPARE(fixture
                         .agents(team.leader, operation,
                                 {{"task_id", "T-1"}, {"reason", "x"}, {"evidence", "y"}})
                         .value("error_code")
                         .toString(),
                     QStringLiteral("invalid_transition"));
        // A conversation on no team has no team tools.
        const QString loner = fixture.start("codex", "alone");
        QCOMPARE(fixture.agents(loner, "agents.team_get").value("error_code").toString(),
                 QStringLiteral("not_on_team"));
    }

    void teamStatusReadsTheBoardAndWaitWithoutChangingIt() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture);
        QVERIFY(!team.id.isEmpty());

        for (const QString& title : QStringList{"First", "Second"}) {
            const auto created =
                fixture.agents(team.leader, "agents.team_task_create",
                               {{"title", title}, {"criteria", QJsonArray{"Done"}}});
            QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        }
        const auto assigned =
            fixture.agents(team.leader, "agents.team_task_assign",
                           {{"task_id", "T-1"}, {"owner", "#" + fixture.number(team.developer)}});
        QVERIFY2(assigned.value("ok").toBool(), qPrintable(text(assigned)));
        const auto started = fixture.agents(team.developer, "agents.team_task_update",
                                            {{"task_id", "T-1"}, {"state", "in_progress"}});
        QVERIFY2(started.value("ok").toBool(), qPrintable(text(started)));
        const auto wait = fixture.agents(team.developer, "agents.team_wait",
                                         {{"task_id", "T-1"}, {"reason", "CI"}, {"minutes", 5}});
        QVERIFY2(wait.value("ok").toBool(), qPrintable(text(wait)));

        const auto read = [&](const QString& member, const QJsonObject& args) {
            const auto response = agent_mcp::handleMessage(
                {{"jsonrpc", "2.0"},
                 {"id", 1},
                 {"method", "tools/call"},
                 {"params", QJsonObject{{"name", "team_status"}, {"arguments", args}}}},
                [&](const QString& operation, const QJsonObject& parameters) {
                    return fixture.agents(member, operation, parameters);
                });
            const auto content = response.value("result").toObject().value("content").toArray();
            return QJsonDocument::fromJson(
                       content.first().toObject().value("text").toString().toUtf8())
                .object();
        };
        const auto page = read(team.leader, {{"limit", 1}});
        QVERIFY2(page.contains("tasks"), qPrintable(text(page)));
        QCOMPARE(page.value("next_offset").toInt(), 1);
        QCOMPARE(page.value("counts").toObject().value("in_progress").toInt(), 1);
        const auto task = page.value("tasks").toArray().first().toObject();
        QCOMPARE(task.value("id").toString(), "T-1");
        QCOMPARE(task.value("owner").toObject().value("number").toString(),
                 fixture.number(team.developer));
        QCOMPARE(task.value("owner").toObject().value("activity").toString(), "waiting");
        QCOMPARE(task.value("owner").toObject().value("wait_reason").toString(), "CI");
        QVERIFY(!task.value("last_update_at").toString().isEmpty());
        QVERIFY(!task.contains("history"));
        const auto next = read(team.reviewer, {{"offset", 1}});
        QCOMPARE(next.value("revision"), page.value("revision"));
        QCOMPARE(next.value("tasks").toArray().first().toObject().value("id").toString(), "T-2");
        QVERIFY(!next.contains("next_offset"));
        // ADR 2026-12-21: what a digest summed up opens again, for the leader alone.
        const auto updates = read(team.leader, {{"updates_before", 0}, {"limit", 1}});
        QCOMPARE(updates.value("updates").toArray().size(), 1);
        QVERIFY(!updates.contains("tasks"));
        const qint64 cursor = updates.value("next_updates_before").toInteger();
        QCOMPARE(cursor,
                 updates.value("updates").toArray().first().toObject().value("id").toInteger());
        const auto older = read(team.leader, {{"updates_before", cursor}, {"limit", 20}});
        QVERIFY(!older.value("updates").toArray().isEmpty());
        QCOMPARE(fixture.agents(team.developer, "agents.team_status", {{"updates_before", 0}})
                     .value("error_code")
                     .toString(),
                 "role_forbidden");
        const QString outsider = fixture.start("codex", "alone");
        QCOMPARE(fixture.agents(outsider, "agents.team_status", {{"updates_before", 0}})
                     .value("error_code")
                     .toString(),
                 "not_on_team");
        QCOMPARE(fixture.agents(outsider, "agents.team_status").value("error_code").toString(),
                 "not_on_team");
    }

    void developerWaitNotifiesAnIdleLeaderThroughTheAgentTool() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture);
        QVERIFY(!team.id.isEmpty());
        QCOMPARE(fixture
                     .agents(team.developer, "agents.team_wait",
                             {{"reason", "CI"}, {"minutes", 5}, {"waiting_on", 1}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("invalid_payload"));
        QCOMPARE(fixture
                     .agents(team.leader, "agents.team_wait",
                             {{"reason", "CI"}, {"minutes", 5}, {"waiting_on", "leader"}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("not_allowed"));
        const QJsonObject args{
            {"reason", "merge the PR"}, {"minutes", 5}, {"waiting_on", "leader"}};
        QVERIFY(fixture.agents(team.developer, "agents.team_wait", args).value("ok").toBool());
        QVERIFY(fixture.agents(team.developer, "agents.team_wait", args).value("ok").toBool());
        const auto notices = [&] {
            int count = 0;
            for (const AgentMessageRecord& message :
                 fixture.journal->agentMessagesOf(team.leader, 1, 20))
                if (message.kind == QStringLiteral("waiting_for_leader") &&
                    message.body.contains(QStringLiteral("merge the PR")))
                    ++count;
            return count;
        };
        QTRY_COMPARE_WITH_TIMEOUT(notices(), 1, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(team.leader, "turn.completed"), 1, 5000);
        QCOMPARE(notices(), 1);
    }

    // ADR 0114 §8: a member says what it waits for; a message it sent outside the team that
    // failed comes back to it as a turn.
    void aMemberWaitsAndHearsOfAFailedOutsideMessage() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture);
        QVERIFY(!team.id.isEmpty());
        QCOMPARE(
            fixture.agents(team.reviewer, "agents.team_wait", {{"reason", "CI"}, {"minutes", 5}})
                .value("error_code")
                .toString(),
            QStringLiteral("role_forbidden"));
        QCOMPARE(fixture.agents(team.developer, "agents.team_wait", {{"reason", "CI"}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("invalid_payload"));
        const QJsonObject waiting =
            fixture.agents(team.developer, "agents.team_wait", {{"reason", "CI"}, {"minutes", 5}});
        QVERIFY2(waiting.value("ok").toBool(), qPrintable(text(waiting)));
        QCOMPARE(waiting.value("wakes_in_minutes").toInt(), 5);

        // The outside conversation's turn cannot start, so no answer will ever arrive.
        const QString outside = fixture.start("claude", "outside");
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(outside, "turn.completed"), 1, 5000);
        const auto failed = [&] {
            for (const AgentMessageRecord& message :
                 fixture.journal->agentMessagesOf(team.leader, 1, 20))
                if (message.kind == QStringLiteral("message_failed"))
                    return message.body;
            return QString{};
        };
        QVERIFY(failed().isEmpty());
        const QJsonObject sent = fixture.agents(team.leader, "agents.send",
                                                {{"to", "#" + fixture.number(outside)},
                                                 {"text", "fail-start"},
                                                 {"expect_reply", true}});
        QVERIFY2(sent.value("ok").toBool(), qPrintable(text(sent)));
        QTRY_VERIFY_WITH_TIMEOUT(!failed().isEmpty(), 5000);
        QVERIFY(failed().contains("#" + fixture.number(outside)));
        const auto request = fixture.journal->agentMessage(sent.value("message_id").toString());
        QCOMPARE(request->state, QStringLiteral("failed"));
        QCOMPARE(request->error, QStringLiteral("turn_failed"));
    }

    // T-23: more reviewers are added in the settings; "reviewer" then names the one of the
    // sender's work, and a sender with no such work is told to use a number.
    void severalReviewersAreAddressedByTheirWork() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture);
        QVERIFY(!team.id.isEmpty());
        QCOMPARE(command(fixture, "team.member.add",
                         {{"team_id", team.id}, {"role", "reviewer"}, {"provider", "codex"}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("reviewer_unsupported"));
        const QJsonObject added =
            command(fixture, "team.member.add",
                    {{"team_id", team.id}, {"role", "reviewer"}, {"provider", "claude"}});
        QVERIFY2(added.value("ok").toBool(), qPrintable(text(added)));
        const QJsonArray members = added.value("team").toObject().value("members").toArray();
        QCOMPARE(members.size(), 5);
        const QJsonObject second = members.last().toObject();
        QCOMPARE(second.value("role").toString(), QStringLiteral("reviewer"));
        QCOMPARE(second.value("name").toString(), QStringLiteral("Reviewer 2"));
        const QString secondReviewer = second.value("session_id").toString();
        const QJsonObject third =
            command(fixture, "team.member.add",
                    {{"team_id", team.id}, {"role", "reviewer"}, {"provider", "claude"}});
        QVERIFY2(third.value("ok").toBool(), qPrintable(text(third)));
        const QJsonObject thirdMember =
            third.value("team").toObject().value("members").toArray().last().toObject();
        QCOMPARE(thirdMember.value("name").toString(), QStringLiteral("Reviewer 3"));
        const QString thirdReviewer = thirdMember.value("session_id").toString();
        QCOMPARE(command(fixture, "team.member.add",
                         {{"team_id", team.id}, {"role", "reviewer"}, {"provider", "claude"}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("role_taken"));
        // The team's description lists them all.
        const QJsonArray reviewers = fixture.agents(team.developer, "agents.whoami")
                                         .value("team")
                                         .toObject()
                                         .value("reviewers")
                                         .toArray();
        QCOMPARE(reviewers.size(), 3);
        QCOMPARE(reviewers.at(1).toObject().value("number").toString(),
                 fixture.number(secondReviewer));
        QCOMPARE(reviewers.at(2).toObject().value("number").toString(),
                 fixture.number(thirdReviewer));
        // No task of the developer is with either: it is told to use a number.
        const QJsonObject unclear = fixture.agents(team.developer, "agents.send",
                                                   {{"to", "reviewer"}, {"text", "Which one?"}});
        QCOMPARE(unclear.value("error_code").toString(), QStringLiteral("ambiguous_role"));
        const QString message = unclear.value("error_message").toString();
        QVERIFY2(message.contains("has 3 reviewers") &&
                     message.contains("#" + fixture.number(team.reviewer)) &&
                     message.contains("#" + fixture.number(secondReviewer)) &&
                     message.contains("#" + fixture.number(thirdReviewer)),
                 qPrintable(text(unclear)));
        // Removing one of several is allowed, and so is the last one: the Claude leader reviews.
        for (const QString& reviewer : {thirdReviewer, secondReviewer})
            QVERIFY(command(fixture, "team.member.remove",
                            {{"team_id", team.id}, {"session_id", reviewer}})
                        .value("ok")
                        .toBool());
        QVERIFY(command(fixture, "team.member.remove",
                        {{"team_id", team.id}, {"session_id", team.reviewer}})
                    .value("ok")
                    .toBool());
    }

    void rolesAreAddressesInsideATeam() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture);
        QVERIFY(!team.id.isEmpty());
        const QJsonObject sent = fixture.agents(
            team.developer, "agents.send", {{"to", "reviewer"}, {"text", "Ready for a look?"}});
        QVERIFY2(sent.value("ok").toBool(), qPrintable(text(sent)));
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.journal->agentMessagesOf(team.reviewer, 1, 5).isEmpty(),
                                 5000);
        QCOMPARE(fixture.journal->agentMessagesOf(team.reviewer, 1, 5).first().toSession,
                 team.reviewer);
        QVERIFY(fixture.agents(team.reviewer, "agents.send", {{"to", "Leader"}, {"text", "Hi"}})
                    .value("ok")
                    .toBool());
        const QString loner = fixture.start("codex", "alone");
        const QJsonObject refused =
            fixture.agents(loner, "agents.send", {{"to", "reviewer"}, {"text", "Hello"}});
        QCOMPARE(refused.value("error_code").toString(), QStringLiteral("not_on_team"));
        // agents_list and agents_whoami show the role and lane.
        const QJsonObject whoami = fixture.agents(team.developer, "agents.whoami");
        QCOMPARE(whoami.value("team").toObject().value("role").toString(),
                 QStringLiteral("developer"));
        QCOMPARE(whoami.value("team").toObject().value("reviewer_number").toString(),
                 fixture.number(team.reviewer));
        bool listed = false;
        for (const auto& value :
             fixture.agents(loner, "agents.list").value("conversations").toArray())
            if (value.toObject().value("number").toString() == fixture.number(team.developer)) {
                listed = value.toObject().value("role").toString() == "developer" &&
                         value.toObject().value("lane").toString() == "Web";
            }
        QVERIFY(listed);
        // Leaving the team removes the role and the tools.
        QVERIFY(command(fixture, "team.member.remove",
                        {{"team_id", team.id}, {"session_id", team.second}})
                    .value("ok")
                    .toBool());
        QVERIFY(!fixture.agents(team.second, "agents.whoami").contains("team"));
        QCOMPARE(fixture.agents(team.second, "agents.team_get").value("error_code").toString(),
                 QStringLiteral("not_on_team"));
    }

    void instructionsFollowTheRole() {
        using agent_messaging::conversationContext;
        using agent_messaging::teamInstructions;
        const QString leader = teamInstructions("leader");
        QVERIFY(leader.contains("Answer explanation, advice, synthesis and coordination directly"));
        QVERIFY(leader.contains("developer_leader"));
        QVERIFY(leader.contains("developer_reviewer"));
        QVERIFY(leader.contains("Confidence above 90 is only supplementary"));
        QVERIFY(!leader.contains("reviewer reviews each task"));
        QVERIFY(leader.contains("Never approve a permission request"));
        QVERIFY(conversationContext("79461", {.role = "leader", .integrationBranch = "integration"})
                    .contains("You merge each Ready task into integration"));
        QVERIFY(conversationContext(
                    "79461", {.role = "leader", .mergePolicy = "user", .integrationBranch = "i"})
                    .contains("The user merges reviewed tasks"));
        QVERIFY(conversationContext("79461",
                                    {.role = "leader", .integrationBranch = "i", .planning = true})
                    .contains("team_task_create is refused until the user ends planning"));
        QVERIFY(!conversationContext("79461", {.role = "leader", .integrationBranch = "i"})
                     .contains("ends planning"));
        const QString developer = teamInstructions("developer");
        QVERIFY(conversationContext("79461", {.role = "developer", .lane = "Web"})
                    .contains("Your lane is \"Web\"."));
        QVERIFY(!developer.contains("paths"));
        QVERIFY(!developer.contains("outside the lane"));
        QVERIFY(!leader.contains("team_paths_allow"));
        QVERIFY(!leader.contains("paths"));
        QVERIFY(developer.contains("Call team_get"));
        QVERIFY(developer.contains("Report through the task"));
        QVERIFY(developer.contains("Its worktree is the default"));
        QVERIFY(developer.contains("requires steps outside it and your permissions allow them"));
        QVERIFY(!developer.contains("the task assigned to you, in its worktree"));
        QVERIFY(developer.contains("Do not merge."));
        QVERIFY(developer.contains("submit evidence once"));
        QVERIFY(developer.contains("chosen route requires review"));
        QVERIFY(developer.contains("team_task_places"));
        QVERIFY(
            leader.contains("Do not ask the user to approve again an action already authorized"));
        const QString reviewer = teamInstructions("reviewer");
        QVERIFY(reviewer.contains("Call team_get"));
        QVERIFY(reviewer.contains("Verdict: no findings"));
        QVERIFY(reviewer.contains("read-only"));
        QVERIFY(reviewer.contains("team_task_places"));
        // T-62: members run related tests; the full suite runs once, at the end: on the
        // repository's promotion pull request when its instructions say so, else by the leader.
        QVERIFY(leader.contains("never ask for the full test suite in task criteria"));
        QVERIFY(leader.contains("once when the team runs out of work"));
        QVERIFY(leader.contains("leave it to a promotion pull request from the integration "
                                "branch, follow that process and do not run the suite yourself"));
        QVERIFY(leader.contains("if one fails close it, fix through the integration branch"));
        QVERIFY(leader.contains("merging it is the user's. Otherwise run the suite yourself"));
        QVERIFY(leader.contains("on the integration branch with every merge"));
        QVERIFY(leader.contains("give new ones to a member as a new task"));
        QVERIFY(leader.contains("rerun only the failed tests and those related to the fix"));
        QVERIFY(leader.contains("skip related tests"));
        QVERIFY(!leader.contains("instead of the required full matrix"));
        QVERIFY(developer.contains("never the full test suite unless the user asks"));
        QVERIFY(developer.contains("left to the team's final run"));
        QVERIFY(reviewer.contains("never the full test suite unless the user asks"));
        QVERIFY(reviewer.contains("without a full-suite run is not a finding"));
        QVERIFY(reviewer.contains("Missing related tests are still a finding"));
        QVERIFY(reviewer.contains("name the tests you ran or relied on"));
        QVERIFY(reviewer.contains("full suite is left to the team's final run"));
        for (const auto& role : {leader, developer}) {
            QVERIFY(role.contains("kind github"));
            QVERIFY(role.contains("pull_request and head_commit"));
        }
    }

    void memberIdentityDoesNotChangeHostPrefix_data() {
        QTest::addColumn<QString>("provider");
        for (const auto* provider : {"claude", "codex", "cursor"})
            QTest::newRow(provider) << QString::fromLatin1(provider);
    }

    void memberIdentityDoesNotChangeHostPrefix() {
        QFETCH(QString, provider);
        const auto oldInputLog = qgetenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT");
        qputenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT", "1");
        const auto restoreInputLog = qScopeGuard([oldInputLog] {
            if (oldInputLog.isNull())
                qunsetenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT");
            else
                qputenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT", oldInputLog);
        });
        Fixture fixture;
        QVERIFY(fixture.open(true));
        const QString log = provider == "claude"  ? fixture.claudeLog
                            : provider == "codex" ? fixture.codexLog
                                                  : fixture.cursorLog;
        const auto rows = [&](const QByteArray& prefix) {
            QList<QJsonObject> matches;
            for (const auto& line : logText(log).split('\n'))
                if (line.startsWith(prefix))
                    matches.append(QJsonDocument::fromJson(line.mid(prefix.size())).object());
            return matches;
        };
        const Team first = create(fixture, "Ship the cart", "Shop", provider);
        QVERIFY(!first.id.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(first.leader, "turn.completed"), 1, 8000);
        const Team second = create(fixture, "Count stock", "Warehouse", provider);
        QVERIFY(!second.id.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(second.leader, "turn.completed"), 1, 8000);
        const QString firstNumber = fixture.number(first.leader);
        const QString secondNumber = fixture.number(second.leader);
        QVERIFY(!firstNumber.isEmpty());
        QVERIFY(!secondNumber.isEmpty());
        QVERIFY(firstNumber != secondNumber);

        const bool codex = provider == "codex";
        const auto policy = rows(codex ? "setup:" : "policy:");
        QCOMPARE(policy.size(), 2);
        const QString instructionKey = codex ? "developerInstructions" : "instructions";
        const QByteArray instructions = policy.first().value(instructionKey).toString().toUtf8();
        QVERIFY(instructions.contains("Your team role is leader."));
        QVERIFY(instructions.contains("Call team_get"));
        QCOMPARE(instructions, policy.last().value(instructionKey).toString().toUtf8());

        // Compare the server declarations the fake provider received, excluding launch-only env.
        const auto setups = rows(provider == "cursor" ? "browser:" : "setup:");
        QCOMPARE(setups.size(), 2);
        const auto servers = [&](const QJsonObject& setup) {
            QJsonObject declarations;
            QJsonArray acpServers;
            if (codex) {
                const auto config = setup.value("config").toObject();
                for (auto it = config.begin(); it != config.end(); ++it)
                    if (it.key().startsWith("mcp_servers.") && !it.key().endsWith(".env"))
                        declarations.insert(it.key(), it.value());
            } else if (provider == "claude") {
                const auto mcp = setup.value("mcpServers").toObject();
                for (auto it = mcp.begin(); it != mcp.end(); ++it) {
                    auto server = it.value().toObject();
                    server.remove("env");
                    declarations.insert(it.key(), server);
                }
            } else {
                for (const auto& value : setup.value("mcpServers").toArray()) {
                    auto server = value.toObject();
                    server.remove("env");
                    acpServers.append(server);
                }
                declarations.insert("servers", acpServers);
            }
            return QJsonDocument(declarations).toJson(QJsonDocument::Compact);
        };
        const QByteArray serverBytes = servers(setups.first());
        QVERIFY(serverBytes.contains("faifocode_agents"));
        QCOMPARE(serverBytes, servers(setups.last()));

        const auto listedTools = [&](const QString& session) {
            return QJsonDocument(agent_mcp::handleMessage(
                                     {{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/list"}},
                                     [&](const QString& method, const QJsonObject& params) {
                                         return fixture.agents(session, method, params);
                                     }))
                .toJson(QJsonDocument::Compact);
        };
        const auto firstIdentity = fixture.agents(first.leader, "agents.whoami");
        const auto secondIdentity = fixture.agents(second.leader, "agents.whoami");
        QCOMPARE(firstIdentity.value("number").toString(), firstNumber);
        QCOMPARE(secondIdentity.value("number").toString(), secondNumber);
        QCOMPARE(firstIdentity.value("team").toObject().value("name").toString(), "Shop");
        QCOMPARE(secondIdentity.value("team").toObject().value("name").toString(), "Warehouse");
        // Each leader works in its own copy of the integration branch beside the repository.
        const QDir root(QFileInfo(fixture.directory.path()).canonicalFilePath());
        QCOMPARE(firstIdentity.value("worktree").toString(),
                 root.filePath("shop-team-" + first.id + "-leader"));
        QCOMPARE(secondIdentity.value("worktree").toString(),
                 root.filePath("warehouse-team-" + second.id + "-leader"));
        const QByteArray tools = listedTools(first.leader);
        QVERIFY(tools.contains("team_get"));
        QVERIFY(tools.contains("team_status"));
        QCOMPARE(tools, listedTools(second.leader));
        for (const auto& bytes : {instructions, serverBytes, tools}) {
            QVERIFY(!bytes.contains("Ship the cart"));
            QVERIFY(!bytes.contains("Count stock"));
            QVERIFY(!bytes.contains(fixture.directory.path().toUtf8()));
            QVERIFY(!bytes.contains(("@agent/" + firstNumber).toUtf8()));
            QVERIFY(!bytes.contains(("@agent/" + secondNumber).toUtf8()));
        }
        QList<QByteArray> inputs;
        for (const auto& line : logText(log).split('\n'))
            if (line.startsWith(codex ? "input:" : "policy:"))
                inputs.append(line);
        QCOMPARE(inputs.size(), 2);
        QVERIFY(inputs.first().contains("Ship the cart"));
        QVERIFY(inputs.last().contains("Count stock"));
        QVERIFY(inputs.first().contains(("@agent/" + firstNumber).toUtf8()));
        QVERIFY(inputs.last().contains(("@agent/" + secondNumber).toUtf8()));
    }

    void routingPromptFixturesStayConservative() {
        QFile file(QFINDTESTDATA("fixtures/team-routing-prompts-v1.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto fixtures = QJsonDocument::fromJson(file.readAll()).array();
        QCOMPARE(fixtures.size(), 3);
        const QString leader = agent_messaging::teamInstructions("leader");
        for (const auto& value : fixtures) {
            const auto scenario = value.toObject();
            QVERIFY(!scenario.value("synthetic_prompt").toString().isEmpty());
            QVERIFY(leader.contains(scenario.value("route").toString()));
            QVERIFY2(leader.contains(scenario.value("required_guidance").toString()),
                     qPrintable(scenario.value("name").toString()));
            QVERIFY(!leader.contains("reviewer reviews each task"));
            QVERIFY(!leader.contains("quota-consuming live tests"));
        }
    }

    void theLeadersFirstTurnCarriesTheGoalAndItsInstructions() {
        Fixture fixture;
        QVERIFY(fixture.open(true));
        const Team team = create(fixture, "Ship the cart");
        QVERIFY(!team.id.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(team.leader, "turn.completed"), 1, 8000);
        const QByteArray log = logText(fixture.claudeLog);
        QJsonObject policy;
        for (const auto& line : log.split('\n')) {
            if (line.startsWith("policy:")) {
                policy = QJsonDocument::fromJson(line.mid(7)).object();
                break;
            }
        }
        const QString instructions = policy.value("instructions").toString();
        QVERIFY(instructions.contains("[FaifoCode team]"));
        QVERIFY(instructions.contains("Your team role is leader."));
        QVERIFY(!instructions.contains("Ship the cart"));
        QVERIFY(!instructions.contains("This conversation is #"));
        const QString prompt = policy.value("prompt").toString();
        QVERIFY(prompt.contains("[FaifoCode conversation context]"));
        QVERIFY(prompt.contains("You are the leader of team"));
        QVERIFY(prompt.contains("Ship the cart"));
        // Developers and the reviewer wait for work.
        QCOMPARE(fixture.count(team.developer, "user.message"), 0);
        QCOMPARE(fixture.count(team.reviewer, "user.message"), 0);
    }

    // ADR 0114 §9: the longest goal of multi-byte text reaches the leader through the broker
    // whole, in one message: nothing is shortened.
    void aLongNonAsciiGoalReachesTheLeaderThroughTheBrokerWhole() {
        Fixture fixture;
        QVERIFY(fixture.open(true));
        const QString phrase = QStringLiteral("Thuế hoá đơn — giỏ hàng ✓ đồng bộ ✓ 購物 ");
        QString goal = QStringLiteral("Hỏi @agent/8213 trước.\n");
        while (goal.toUtf8().size() + phrase.toUtf8().size() <= teams::rules::maximumGoalBytes)
            goal += phrase;
        QVERIFY(goal.size() < teams::rules::maximumGoalCharacters);
        const Team team = create(fixture, goal);
        QVERIFY(!team.id.isEmpty());
        QString body;
        QTRY_VERIFY_WITH_TIMEOUT(
            [&] {
                for (const auto& message : fixture.journal->agentMessagesOf(team.leader, 1, 20))
                    if (message.kind == QStringLiteral("team"))
                        body = message.body;
                return !body.isEmpty();
            }(),
            8000);
        QVERIFY(body.contains(QStringLiteral("Goal: ") + goal.trimmed() + QLatin1Char('\n')));
        QVERIFY(!body.contains(QStringLiteral("(shortened)")));
        QVERIFY(body.toUtf8().size() <= AgentBroker::maximumBodyBytes);

        // Fewer than 16,000 characters but more than one message holds: refused, not cut.
        const QString over(12000, QChar(0x8CFC)); // 購, three bytes in UTF-8
        QVERIFY(over.toUtf8().size() > AgentBroker::maximumBodyBytes);
        QVERIFY(create(fixture, over).id.isEmpty());
        const QJsonObject refused = lastCreated_;
        QCOMPARE(refused.value("error_code").toString(), QStringLiteral("invalid_payload"));
        QVERIFY(refused.value("error_message").toString().contains("bytes"));
    }

    void claudeSidecarReceivesRoleAndDeveloperOnlyPreload() {
        Fixture fixture;
        QVERIFY(fixture.open(true));
        const Team team = create(fixture, "Ship the cart", "Shop", "claude", "claude");
        QVERIFY(!team.id.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(team.leader, "turn.completed"), 1, 8000);
        QHash<QString, QString> worktrees;
        for (const auto& session : fixture.journal->sessions())
            worktrees.insert(session.id, session.worktreePath);
        for (const auto& session : {team.developer, team.reviewer}) {
            QVERIFY(!worktrees.value(session).isEmpty());
            QCOMPARE(fixture.start("claude", "Member fixture", session, worktrees.value(session)),
                     session);
            QTRY_COMPARE_WITH_TIMEOUT(fixture.count(session, "turn.completed"), 1, 8000);
        }

        QHash<QString, QJsonObject> setups;
        for (const auto& line : logText(fixture.claudeLog).split('\n')) {
            if (line.startsWith("setup:")) {
                const auto setup = QJsonDocument::fromJson(line.mid(6)).object();
                setups.insert(setup.value("sessionId").toString(), setup);
            }
        }
        for (const auto& [session, role] : {std::pair{team.leader, QStringLiteral("leader")},
                                            std::pair{team.developer, QStringLiteral("developer")},
                                            std::pair{team.reviewer, QStringLiteral("reviewer")}}) {
            const auto setup = setups.value(session);
            QCOMPARE(setup.value("teamRole").toString(), role);
            const auto server =
                setup.value("mcpServers").toObject().value("faifocode_agents").toObject();
            QVERIFY(!server.isEmpty());
            QVERIFY(server.value("alwaysLoad").toBool());
            QVERIFY(
                server.value("env").toObject().contains("FAIFOCODE_AGENT_PRELOAD_DEVELOPER_TOOLS"));
        }
    }

    void claudeDeveloperEagerToolsPreserveTheAdvertisedToolList() {
        const auto list = [](bool preload) {
            const auto response = agent_mcp::handleMessage(
                {{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/list"}},
                [](const QString&, const QJsonObject&) {
                    return QJsonObject{{"team", QJsonObject{{"role", "developer"}}}};
                },
                false, preload);
            return response.value("result").toObject().value("tools").toArray();
        };
        const auto regular = list(false);
        const auto eager = list(true);
        QCOMPARE(eager.size(), regular.size());
        QStringList eagerNames;
        for (qsizetype i = 0; i < eager.size(); ++i) {
            auto tool = eager.at(i).toObject();
            const auto metadata = tool.take("_meta").toObject();
            QVERIFY(metadata.value("anthropic/alwaysLoad").isBool());
            if (metadata.value("anthropic/alwaysLoad").toBool())
                eagerNames.append(tool.value("name").toString());
            QCOMPARE(tool, regular.at(i).toObject());
        }
        eagerNames.sort();
        QCOMPARE(eagerNames, (QStringList{"agents_inbox", "agents_send", "team_task_update",
                                          "team_tasks", "team_wait"}));
    }

    // ADR 0106: the team board records a developer's and a reviewer's tasks, so only the leader
    // keeps a work report.
    void onlyTheLeaderKeepsAWorkReport() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture);
        QVERIFY(!team.id.isEmpty());
        const QJsonObject report{
            {"items", QJsonArray{QJsonObject{
                          {"key", "a"}, {"title", "A"}, {"group", "G"}, {"status", "active"}}}}};
        for (const QString& member : {team.leader, team.developer, team.reviewer}) {
            const bool keeps = member == team.leader;
            const auto written = fixture.agents(member, "agents.work_report", report);
            const auto read = fixture.agents(member, "agents.work_report_read");
            QCOMPARE(written.value("ok").toBool(), keeps);
            QCOMPARE(read.value("ok").toBool(), keeps);
            if (!keeps) {
                QCOMPARE(written.value("error_code").toString(), QStringLiteral("role_forbidden"));
                QCOMPARE(read.value("error_code").toString(), QStringLiteral("role_forbidden"));
                QVERIFY(fixture.journal->workReport(member, 1).isEmpty());
            }
        }
        for (const QString& role : {"leader", "developer", "reviewer"}) {
            const auto response = agent_mcp::handleMessage(
                {{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/list"}},
                [&role](const QString&, const QJsonObject&) {
                    return QJsonObject{{"team", QJsonObject{{"role", role}}}};
                },
                false, true);
            int found = 0;
            for (const auto& tool : response.value("result").toObject().value("tools").toArray())
                found += tool.toObject().value("name").toString().startsWith("work_report");
            QCOMPARE(found, role == "leader" ? 2 : 0);
        }
    }

    // ADR 0114 §11: only the leader interrupts, and only a member of a running team.
    void leaderInterruptIsRefusedForEveryoneElse() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture);
        QVERIFY(!team.id.isEmpty());
        const auto interrupt = [&](const QString& caller, const QString& member) {
            return fixture.agents(caller, "agents.team_member_interrupt",
                                  {{"member", member}, {"text", "Stop"}, {"reason", "wrong_way"}});
        };
        for (const QString& caller : {team.developer, team.reviewer})
            QCOMPARE(interrupt(caller, fixture.number(team.second)).value("error_code").toString(),
                     QStringLiteral("role_forbidden"));
        QCOMPARE(interrupt(team.leader, fixture.number(team.leader)).value("error_code").toString(),
                 QStringLiteral("not_allowed"));
        const QString outsider = fixture.start("claude", "hello");
        QVERIFY(!outsider.isEmpty());
        QCOMPARE(interrupt(team.leader, fixture.number(outsider)).value("error_code").toString(),
                 QStringLiteral("not_member"));
        QCOMPARE(interrupt(team.leader, "nobody").value("error_code").toString(),
                 QStringLiteral("not_member"));
        QVERIFY(command(fixture, "team.update", {{"team_id", team.id}, {"paused", true}})
                    .value("ok")
                    .toBool());
        QCOMPARE(interrupt(team.leader, fixture.number(team.second)).value("error_code").toString(),
                 QStringLiteral("team_paused"));
        QVERIFY(
            fixture.journal->agentMessagesTo(team.second, 1, {QStringLiteral("queued")}).isEmpty());
    }

    void leaderInterruptStopsARunningTurnAndGoesFirst() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture, {}, "Shop", "claude", "claude");
        QVERIFY(!team.id.isEmpty());
        QCOMPARE(
            fixture.start("claude", "hang", team.developer, fixture.directory.filePath("shop")),
            team.developer);
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(team.developer, "turn.started") >= 1, 5000);
        const int completed = fixture.count(team.developer, "turn.completed");
        // A normal message waits for the end of the running turn.
        QVERIFY(fixture
                    .agents(team.leader, "agents.send",
                            {{"to", fixture.number(team.developer)}, {"text", "queued earlier"}})
                    .value("ok")
                    .toBool());
        const QJsonObject receipt = fixture.agents(team.leader, "agents.team_member_interrupt",
                                                   {{"member", fixture.number(team.developer)},
                                                    {"text", "Use the new API instead"},
                                                    {"reason", "wrong_way"}});
        QVERIFY2(receipt.value("ok").toBool(), qPrintable(text(receipt)));
        QVERIFY(receipt.value("interrupted").toBool());
        QVERIFY(!receipt.value("message_id").toString().isEmpty());
        QCOMPARE(receipt.value("delivery").toString(), QStringLiteral("starting"));
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(team.developer, "turn.completed") > completed, 5000);
        // The leader's stop is not the user's Stop.
        const QJsonObject ended = fixture.payloads(team.developer, "turn.completed").at(completed);
        QCOMPARE(ended.value("status").toString(), QStringLiteral("interrupted"));
        QCOMPARE(ended.value("stopped_by").toString(), QStringLiteral("leader"));
        QVERIFY(ended.value("reason").toString() != QStringLiteral("user"));
        // The next turn carries both messages, the priority one first. user.message is journaled
        // before the provider is asked; the provider logs a prompt before it ends that turn.
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(team.developer, "user.message") >= 2, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(team.developer, "turn.completed") > completed + 1,
                                 5000);
        QFile log(fixture.claudeLog);
        QVERIFY(log.open(QIODevice::ReadOnly));
        const QString logged = QString::fromUtf8(log.readAll());
        // Only the prompt of the turn after the stop counts: a stopped turn takes no steer.
        const qsizetype stopped = logged.indexOf("\ninterrupt:");
        QVERIFY(stopped >= 0);
        const qsizetype next = logged.indexOf("\nturn:", stopped);
        QVERIFY(next >= 0);
        const QString prompt = logged.mid(next);
        const qsizetype urgent = prompt.indexOf("Use the new API instead");
        const qsizetype queued = prompt.indexOf("queued earlier");
        QVERIFY2(urgent >= 0 && queued >= 0, qPrintable(prompt));
        QVERIFY(urgent < queued);
        QVERIFY(prompt.contains("asked to stop your turn"));
        QVERIFY(!logged.contains("\nsteer:"));
        QVERIFY(!logged.contains("task-stop:"));
    }

    void messagesSentWhileATurnStopsReachTheNextTurnOnce() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture, {}, "Shop", "claude", "claude");
        QVERIFY(!team.id.isEmpty());
        QCOMPARE(
            fixture.start("claude", "hang", team.developer, fixture.directory.filePath("shop")),
            team.developer);
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(team.developer, "turn.started") >= 1, 5000);
        const int completed = fixture.count(team.developer, "turn.completed");
        QVERIFY(fixture
                    .agents(team.leader, "agents.team_member_interrupt",
                            {{"member", fixture.number(team.developer)},
                             {"text", "Use the new API instead"},
                             {"reason", "wrong_way"}})
                    .value("interrupted")
                    .toBool());
        // No event has run since the stop, so the provider has not ended the turn.
        QCOMPARE(fixture.count(team.developer, "turn.completed"), completed);
        const QJsonObject normal = fixture.agents(
            team.leader, "agents.send",
            {{"to", fixture.number(team.developer)}, {"text", "normal while stopping"}});
        QCOMPARE(normal.value("delivery").toString(), QStringLiteral("queued"));
        const QJsonObject urgent = fixture.agents(team.leader, "agents.send",
                                                  {{"to", fixture.number(team.developer)},
                                                   {"text", "urgent while stopping"},
                                                   {"urgent", true}});
        QCOMPARE(urgent.value("delivery").toString(), QStringLiteral("urgent_waiting"));
        QCOMPARE(urgent.value("waiting_on").toString(), QStringLiteral("its turn to stop"));

        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(team.developer, "turn.completed") > completed + 1,
                                 5000);
        QCOMPARE(fixture.count(team.developer, "user.message"), 2);
        const QString logged = QString::fromUtf8(logText(fixture.claudeLog));
        QVERIFY(!logged.contains("\nsteer:"));
        const qsizetype next = logged.indexOf("\nturn:", logged.indexOf("\ninterrupt:"));
        QVERIFY(next >= 0);
        const QString prompt = logged.mid(next);
        QCOMPARE(prompt.count("Use the new API instead"), 1);
        QCOMPARE(prompt.count("urgent while stopping"), 1);
        QCOMPARE(prompt.count("normal while stopping"), 1);
        QVERIFY(prompt.indexOf("urgent while stopping") < prompt.indexOf("normal while stopping"));
        // Nothing is left to deliver a second time.
        QVERIFY(fixture.journal->agentMessagesTo(team.developer, 1, {QStringLiteral("queued")})
                    .isEmpty());
        QCOMPARE(fixture.journal->agentMessagesTo(team.developer, 1, {QStringLiteral("delivered")})
                     .size(),
                 3);
    }

    void aRefusedStopLetsTheTurnTakeASteerAgain_data() {
        QTest::addColumn<QString>("provider");
        QTest::addColumn<QString>("prompt");
        QTest::newRow("claude") << "claude" << "hang";
        QTest::newRow("codex") << "codex" << "hang-until-stopped";
    }

    void aRefusedStopLetsTheTurnTakeASteerAgain() {
        QFETCH(QString, provider);
        QFETCH(QString, prompt);
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture, {}, "Shop", "claude", provider);
        QVERIFY(!team.id.isEmpty());
        QFile refusal((provider == "claude" ? fixture.claudeLog : fixture.codexLog) +
                      ".refuse-interrupt");
        QVERIFY(refusal.open(QIODevice::WriteOnly));
        refusal.close();
        QCOMPARE(
            fixture.start(provider, prompt, team.developer, fixture.directory.filePath("shop")),
            team.developer);
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(team.developer, "turn.started") >= 1, 5000);
        const int started = fixture.count(team.developer, "turn.started");
        const int completed = fixture.count(team.developer, "turn.completed");
        const auto stop = [&](const QString& body) {
            return fixture
                .agents(team.leader, "agents.team_member_interrupt",
                        {{"member", fixture.number(team.developer)},
                         {"text", body},
                         {"reason", "wrong_way"}})
                .value("interrupted")
                .toBool();
        };
        const auto urgent = [&](const QString& body) {
            return fixture.agents(
                team.leader, "agents.send",
                {{"to", fixture.number(team.developer)}, {"text", body}, {"urgent", true}});
        };
        const auto steered = [&] {
            QString all;
            for (const QJsonObject& payload : fixture.payloads(team.developer, "turn.steered"))
                all += payload.value("text").toString() + QLatin1Char('\n');
            return all;
        };
        QVERIFY(stop("Use the new API instead"));
        // Not answered yet: the stop may still end the turn.
        const QJsonObject early = urgent("urgent before the answer");
        QCOMPARE(early.value("delivery").toString(), QStringLiteral("urgent_waiting"));
        QCOMPARE(early.value("waiting_on").toString(), QStringLiteral("its turn to stop"));

        // Refused: what waited steers the turn that goes on, and so does the next message.
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(team.developer, "turn.interrupt_failed"), 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(team.developer, "turn.steered") >= 1, 5000);
        const QJsonObject late = urgent("urgent after the refusal");
        QCOMPARE(late.value("delivery").toString(), QStringLiteral("steering"));
        QTRY_VERIFY_WITH_TIMEOUT(steered().contains("urgent after the refusal"), 5000);
        if (provider == QStringLiteral("claude"))
            QTRY_VERIFY_WITH_TIMEOUT(
                logText(fixture.claudeLog)
                    .contains(":[FaifoCode agent message]\nThe sender's text ends only at "
                              "[/FaifoCode agent message "),
                5000);
        QCOMPARE(steered().count("Use the new API instead"), 1);
        QCOMPARE(steered().count("urgent before the answer"), 1);
        QCOMPARE(fixture.count(team.developer, "turn.steer_failed"), 0);
        QCOMPARE(fixture.count(team.developer, "turn.started"), started);
        QCOMPARE(fixture.count(team.developer, "turn.completed"), completed);

        // The same turn can still be stopped, and a stop that is taken holds messages again.
        QVERIFY(refusal.remove());
        QVERIFY(stop("Stop for good"));
        QCOMPARE(urgent("urgent while stopping").value("delivery").toString(),
                 QStringLiteral("urgent_waiting"));
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(team.developer, "turn.completed") > completed, 5000);
        const QJsonObject ended = fixture.payloads(team.developer, "turn.completed").at(completed);
        QCOMPARE(ended.value("status").toString(), QStringLiteral("interrupted"));
        QCOMPARE(ended.value("stopped_by").toString(), QStringLiteral("leader"));
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(team.developer, "turn.started") > started, 5000);
        QVERIFY(!steered().contains("Stop for good"));
        QVERIFY(!steered().contains("urgent while stopping"));
        QCOMPARE(fixture.count(team.developer, "turn.steer_failed"), 0);
    }

    void aStopKeptWhileTheTurnStartsOutlastsTheRefusalOfAnother_data() {
        QTest::addColumn<QString>("provider");
        QTest::newRow("claude") << "claude";
        QTest::newRow("codex") << "codex";
    }

    // A Stop sent before turn.started waits for it. Until the provider has refused that one too,
    // the turn is stopping and an urgent message waits.
    void aStopKeptWhileTheTurnStartsOutlastsTheRefusalOfAnother() {
        QFETCH(QString, provider);
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture, {}, "Shop", "claude", provider);
        QVERIFY(!team.id.isEmpty());
        const QString log = provider == "claude" ? fixture.claudeLog : fixture.codexLog;
        QVERIFY(touch(log + ".refuse-interrupt"));
        const auto stop = [&](const QString& body) {
            return fixture
                .agents(team.leader, "agents.team_member_interrupt",
                        {{"member", fixture.number(team.developer)},
                         {"text", body},
                         {"reason", "wrong_way"}})
                .value("interrupted")
                .toBool();
        };
        const auto steered = [&] {
            QString all;
            for (const QJsonObject& payload : fixture.payloads(team.developer, "turn.steered"))
                all += payload.value("text").toString() + QLatin1Char('\n');
            return all;
        };
        QCOMPARE(fixture.start(provider, "held-start", team.developer,
                               fixture.directory.filePath("shop")),
                 team.developer);
        // Before the provider has answered turn/start: kept.
        QVERIFY(stop("First stop"));
        QTRY_COMPARE_WITH_TIMEOUT(state(fixture, team.developer), QStringLiteral("running"), 5000);
        QVERIFY(!logText(log).contains("\ninterrupt:"));

        // After that answer and before turn.started: sent at once, and refused.
        QVERIFY(stop("Second stop"));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(team.developer, "turn.interrupt_failed"), 1, 5000);
        const QJsonObject urgent = fixture.agents(team.leader, "agents.send",
                                                  {{"to", fixture.number(team.developer)},
                                                   {"text", "urgent before the start"},
                                                   {"urgent", true}});
        QCOMPARE(urgent.value("delivery").toString(), QStringLiteral("urgent_waiting"));
        QCOMPARE(urgent.value("waiting_on").toString(), QStringLiteral("its turn to stop"));
        QCOMPARE(fixture.count(team.developer, "turn.started"), 0);
        QCOMPARE(fixture.count(team.developer, "turn.steered"), 0);

        // The kept Stop goes out once the turn has started. Refused as well, nothing is left to
        // end the turn, and it takes what waited.
        QVERIFY(touch(log + ".start"));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(team.developer, "turn.interrupt_failed"), 2, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(steered().contains("urgent before the start"), 5000);
        QCOMPARE(steered().count("First stop"), 1);
        QCOMPARE(steered().count("Second stop"), 1);
        QCOMPARE(fixture.count(team.developer, "turn.steer_failed"), 0);
        QCOMPARE(fixture.count(team.developer, "turn.started"), 1);
        QCOMPARE(fixture.count(team.developer, "turn.completed"), 0);
    }

    void aStopKeptWhileTheTurnStartsStaysWithWhoAskedForIt_data() {
        QTest::addColumn<QString>("provider");
        QTest::addColumn<QStringList>("stops");
        QTest::addColumn<QString>("reason");
        for (const char* provider : {"claude", "codex"}) {
            QTest::addRow("%s-leader", provider)
                << provider << QStringList{"leader"} << QStringLiteral("leader");
            QTest::addRow("%s-leader-then-user", provider)
                << provider << QStringList{"leader", "user"} << QStringLiteral("user");
            QTest::addRow("%s-user-then-leader", provider)
                << provider << QStringList{"user", "leader"} << QStringLiteral("user");
        }
    }

    void aStopKeptWhileTheTurnStartsStaysWithWhoAskedForIt() {
        QFETCH(QString, provider);
        QFETCH(QStringList, stops);
        QFETCH(QString, reason);
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture, {}, "Shop", "claude", provider);
        QVERIFY(!team.id.isEmpty());
        QCOMPARE(fixture.start(provider, "held-start", team.developer,
                               fixture.directory.filePath("shop")),
                 team.developer);
        for (const QString& by : std::as_const(stops)) {
            const QJsonObject answer =
                by == "user"
                    ? fixture.host->handleCommand(
                          request("session.interrupt", {}, team.developer, 1), "desktop-test")
                    : fixture.agents(team.leader, "agents.team_member_interrupt",
                                     {{"member", fixture.number(team.developer)},
                                      {"text", "Use the new API instead"},
                                      {"reason", "wrong_way"}});
            QVERIFY2(answer.value("ok").toBool(), qPrintable(text(answer)));
        }
        const QString log = provider == "claude" ? fixture.claudeLog : fixture.codexLog;
        QTRY_COMPARE_WITH_TIMEOUT(state(fixture, team.developer), QStringLiteral("running"), 5000);
        QVERIFY(!logText(log).contains("\ninterrupt:"));
        QVERIFY(touch(log + ".start"));
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(team.developer, "turn.completed") >= 1, 5000);
        const QJsonObject ended = fixture.payloads(team.developer, "turn.completed").first();
        QCOMPARE(ended.value("status").toString(), QStringLiteral("interrupted"));
        QCOMPARE(ended.value("reason").toString(), reason);
        QCOMPARE(ended.contains("stopped_by"), reason == "leader");
        // Only the user's Stop holds the wakes of the member's background jobs.
        QCOMPARE(heldWakes(fixture, team.developer),
                 reason == "user" ? QStringList{"user_stopped"} : QStringList{});
    }

    void aStopKeptWhileACompactionStartsStaysWithWhoAskedForIt_data() {
        aStopKeptWhileTheTurnStartsStaysWithWhoAskedForIt_data();
    }

    // ADR 0139: a compaction is a turn as well. The leader's stop of it is no user's Stop, so what
    // the member waits for stays.
    void aStopKeptWhileACompactionStartsStaysWithWhoAskedForIt() {
        QFETCH(QString, provider);
        QFETCH(QStringList, stops);
        QFETCH(QString, reason);
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture, {}, "Shop", "claude", provider);
        QVERIFY(!team.id.isEmpty());
        const auto accepted = [](const QJsonObject& answer) {
            if (!answer.value("ok").toBool())
                qWarning().noquote() << text(answer);
            return answer.value("ok").toBool();
        };
        // The user assigns: the leader's assignments are held until the plan is approved.
        QVERIFY(accepted(
            command(fixture, "team.task.create", {{"team_id", team.id}, {"title", "First"}})));
        QVERIFY(accepted(
            command(fixture, "team.task.assign",
                    {{"team_id", team.id}, {"task_id", "T-1"}, {"owner", team.developer}})));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(team.developer, "turn.completed"), 1, 8000);
        QTRY_COMPARE_WITH_TIMEOUT(state(fixture, team.developer), QStringLiteral("ready"), 5000);
        QVERIFY(accepted(fixture.agents(team.developer, "agents.team_task_update",
                                        {{"task_id", "T-1"}, {"state", "in_progress"}})));
        QVERIFY(accepted(fixture.agents(team.developer, "agents.team_wait",
                                        {{"task_id", "T-1"}, {"reason", "CI"}, {"minutes", 5}})));
        const auto waitsFor = [&] {
            const QJsonArray tasks =
                fixture.agents(team.leader, "agents.team_status").value("tasks").toArray();
            return tasks.first()
                .toObject()
                .value("owner")
                .toObject()
                .value("wait_reason")
                .toString();
        };
        QCOMPARE(waitsFor(), QStringLiteral("CI"));

        // A second assignment waits for the active task. A separate queued notice still
        // takes priority over compaction while the assignment is deferred.
        QVERIFY(accepted(
            command(fixture, "team.task.create", {{"team_id", team.id}, {"title", "Second"}})));
        QVERIFY(accepted(
            command(fixture, "team.task.assign",
                    {{"team_id", team.id}, {"task_id", "T-2"}, {"owner", team.developer}})));
        auto notice = fixture.agents(team.leader, "agents.send",
                                     {{"to", fixture.number(team.developer)}, {"text", "Note"}});
        QVERIFY2(accepted(notice), qPrintable(text(notice)));
        auto queued = fixture.journal->agentMessagesTo(team.developer, 1, {"queued"});
        QCOMPARE(queued.size(), 1);

        const QString log = provider == "claude" ? fixture.claudeLog : fixture.codexLog;
        // The task has its own worktree, so the conversation's context has moved on.
        qint64 revision = 0;
        for (const StoredSession& session : fixture.journal->sessions())
            if (session.id == team.developer)
                revision = session.contextRevision;
        const auto compact = [&] {
            return fixture.host->handleCommand(request("session.compact",
                                                       {{"expected_context_revision", revision}},
                                                       team.developer, 1),
                                               "desktop-test");
        };
        QCOMPARE(compact().value("error_code"), QJsonValue("agent_message_pending"));
        // End the notice in the fixture without adding a provider turn to the stop sequence.
        queued[0].state = "expired";
        QVERIFY(fixture.journal->updateAgentMessage(queued[0]));
        QVERIFY(touch(log + ".held-start-compact"));
        QVERIFY(accepted(compact()));
        // The provider has the command and has not said that its turn started.
        QTRY_VERIFY_WITH_TIMEOUT(logText(log).contains("\ncompact:"), 5000);
        for (const QString& by : std::as_const(stops))
            QVERIFY(accepted(
                by == "user"
                    ? fixture.host->handleCommand(
                          request("session.interrupt", {}, team.developer, 1), "desktop-test")
                    : fixture.agents(team.leader, "agents.team_member_interrupt",
                                     {{"member", fixture.number(team.developer)},
                                      {"text", "Use the new API instead"},
                                      {"reason", "wrong_way"}})));
        QVERIFY(!logText(log).contains("\ninterrupt:"));
        QCOMPARE(waitsFor(), QStringLiteral("CI"));
        QVERIFY(touch(log + ".start"));
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(team.developer, "turn.completed") >= 2, 5000);
        const QJsonObject ended = fixture.payloads(team.developer, "turn.completed").at(1);
        QCOMPARE(ended.value("compaction").toString(), QStringLiteral("manual"));
        QCOMPARE(ended.value("status").toString(), QStringLiteral("interrupted"));
        QCOMPARE(ended.value("reason").toString(), reason);
        QCOMPARE(ended.contains("stopped_by"), reason == "leader");
        QCOMPARE(waitsFor(), reason == "leader" ? QStringLiteral("CI") : QString());
        QCOMPARE(heldWakes(fixture, team.developer),
                 reason == "user" ? QStringList{"user_stopped"} : QStringList{});
    }

    // Codex can repeat the start of a turn that has ended while the next one is starting.
    void aLateStartOfTheTurnBeforeLeavesAKeptStop() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString id = fixture.start("codex", "first");
        QVERIFY(!id.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(id, "turn.completed"), 1, 5000);
        const QString before =
            fixture.payloads(id, "turn.started").first().value("turn_id").toString();
        QVERIFY(!before.isEmpty());
        QString thread;
        for (const StoredSession& session : fixture.journal->sessions())
            if (session.id == id)
                thread = session.threadId;
        QCOMPARE(fixture.start("codex", "held-start", id), id);
        QVERIFY(fixture.host->handleCommand(request("session.interrupt", {}, id, 1), "desktop-test")
                    .value("ok")
                    .toBool());
        emit fixture.codex->notificationReceived(
            "turn/started", {{"threadId", thread}, {"turn", QJsonObject{{"id", before}}}});
        QVERIFY(touch(fixture.codexLog + ".start"));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(id, "turn.completed"), 2, 5000);
        const QJsonObject ended = fixture.payloads(id, "turn.completed").last();
        QCOMPARE(ended.value("status").toString(), QStringLiteral("interrupted"));
        QCOMPARE(ended.value("reason").toString(), QStringLiteral("user"));
    }

    void leaderInterruptOfAnIdleMemberStillDeliversAndIsLimited() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture);
        QVERIFY(!team.id.isEmpty());
        const QJsonObject args{{"member", fixture.number(team.second)},
                               {"text", "Look at the cart"},
                               {"reason", "priority"}};
        for (int index = 0; index < 3; ++index) {
            const QJsonObject receipt =
                fixture.agents(team.leader, "agents.team_member_interrupt", args);
            QVERIFY2(receipt.value("ok").toBool(), qPrintable(text(receipt)));
            QVERIFY(!receipt.value("interrupted").toBool());
            QTRY_COMPARE_WITH_TIMEOUT(fixture.count(team.second, "turn.completed"), index + 1,
                                      5000);
        }
        // The fourth is refused; a normal message is still possible.
        const QJsonObject fourth =
            fixture.agents(team.leader, "agents.team_member_interrupt", args);
        QCOMPARE(fourth.value("error_code").toString(), QStringLiteral("interrupt_limit"));
        QVERIFY(fixture
                    .agents(team.leader, "agents.send",
                            {{"to", fixture.number(team.second)}, {"text", "Normal message"}})
                    .value("ok")
                    .toBool());
        // Another member has its own count.
        QVERIFY(fixture
                    .agents(team.leader, "agents.team_member_interrupt",
                            {{"member", fixture.number(team.developer)},
                             {"text", "Hello"},
                             {"reason", "priority"}})
                    .value("ok")
                    .toBool());
    }

    void onlyTheLeaderMaySteerOnATeam() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture, {}, "Shop", "claude", "claude");
        QVERIFY(!team.id.isEmpty());
        QCOMPARE(
            fixture.start("claude", "hang", team.developer, fixture.directory.filePath("shop")),
            team.developer);
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(team.developer, "turn.started") >= 1, 5000);
        const auto send = [&](const QString& caller, const QString& to, const QString& body,
                              const bool urgent) {
            QJsonObject payload{{"to", fixture.number(to)}, {"text", body}};
            if (urgent)
                payload.insert("urgent", true);
            return fixture.agents(caller, "agents.send", payload);
        };
        // The role decides, not the prompt: a developer and a reviewer are refused.
        for (const QString& caller : {team.second, team.reviewer}) {
            const QJsonObject refused = send(caller, team.developer, "now", true);
            QCOMPARE(refused.value("error_code").toString(), QStringLiteral("urgent_leader_only"));
            QVERIFY(refused.value("error_message").toString().contains("leader"));
        }
        QVERIFY(fixture.journal->agentMessagesTo(team.developer, 1, {QStringLiteral("queued")})
                    .isEmpty());
        // A normal message between members is unchanged: queued for the end of the turn.
        const QJsonObject plain = send(team.second, team.developer, "when you can", false);
        QVERIFY2(plain.value("ok").toBool(), qPrintable(text(plain)));
        QCOMPARE(plain.value("delivery").toString(), QStringLiteral("queued"));
        QCOMPARE(fixture.count(team.developer, "turn.steered"), 0);
        // The leader steers the running turn.
        const QJsonObject steered = send(team.leader, team.developer, "look now", true);
        QVERIFY2(steered.value("ok").toBool(), qPrintable(text(steered)));
        QCOMPARE(steered.value("delivery").toString(), QStringLiteral("steering"));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(team.developer, "turn.steered"), 1, 5000);
        QCOMPARE(fixture.journal->agentMessage(steered.value("message_id").toString())->delivery,
                 QStringLiteral("steer"));
        // The plain message was not steered with it.
        QCOMPARE(fixture.journal->agentMessage(plain.value("message_id").toString())->state,
                 QStringLiteral("queued"));
    }

    void aLeadersUrgentMessageToATurnInAToolCallSaysWhenItIsRead() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture, {}, "Shop", "claude", "claude");
        QVERIFY(!team.id.isEmpty());
        QCOMPARE(fixture.start("claude", "tool-hang", team.developer,
                               fixture.directory.filePath("shop")),
                 team.developer);
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(team.developer, "item.started") >= 1, 5000);
        const QJsonObject sent = fixture.agents(
            team.leader, "agents.send",
            {{"to", fixture.number(team.developer)}, {"text", "look now"}, {"urgent", true}});
        QCOMPARE(sent.value("delivery").toString(), QStringLiteral("steering"));
        QCOMPARE(sent.value("waiting_on").toString(), QStringLiteral("a command (Bash)"));
        QVERIFY(sent.value("note").toString().contains("reads the message when that call ends"));
    }

    void toolsAreListedOnlyForAMember() {
        const auto listWith = [](const QJsonObject& whoami) {
            const QJsonObject answer = agent_mcp::handleMessage(
                {{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/list"}},
                [&](const QString& operation, const QJsonObject&) {
                    return operation == "agents.whoami" ? whoami : QJsonObject{};
                });
            QStringList names;
            for (const auto& tool : answer.value("result").toObject().value("tools").toArray())
                names.append(tool.toObject().value("name").toString());
            return names;
        };
        const QStringList member =
            listWith({{"ok", true}, {"team", QJsonObject{{"role", "leader"}}}});
        QVERIFY(member.contains("team_task_create"));
        QVERIFY(member.contains("team_decision_raise"));
        QVERIFY(member.contains("team_task_close"));
        QVERIFY(member.contains("team_task_cleanup"));
        QVERIFY(
            listWith({{"team", QJsonObject{{"role", "developer"}}}}).contains("team_task_close"));
        QVERIFY(
            !listWith({{"team", QJsonObject{{"role", "reviewer"}}}}).contains("team_task_close"));
        QVERIFY(member.contains("team_task_places"));
        QVERIFY(member.contains("team_review_void"));
        QVERIFY(member.contains("team_review_decide"));
        QVERIFY(!member.contains("team_planning_prepare"));
        const auto legacy = listWith(
            {{"team", QJsonObject{{"role", "leader"}, {"planning_document_mode", false}}}});
        QVERIFY(legacy.contains("team_planning_prepare"));
        QVERIFY(!legacy.contains("team_plan_read"));
        for (const QString& role : {"leader", "developer", "reviewer"}) {
            const auto approved = listWith({{"team", QJsonObject{{"role", role},
                                                                 {"planning_by_pull_request", true},
                                                                 {"spec_driven_handoff", true}}}});
            QCOMPARE(approved.contains("team_planning_sdd_handoff"), role == "leader");
            QVERIFY(!approved.contains("team_planning_sdd_check"));
            for (const bool specDriven : {false, true}) {
                const auto tools =
                    listWith({{"team", QJsonObject{{"role", role},
                                                   {"planning_by_pull_request", true},
                                                   {"spec_driven_planning", specDriven}}}});
                for (const QString& name : {"team_planning_sdd_declare", "team_planning_sdd_status",
                                            "team_planning_sdd_check"})
                    QCOMPARE(tools.contains(name), role == "leader" && specDriven);
                QVERIFY(!tools.contains("team_planning_prepare"));
                QVERIFY(!tools.contains("team_planning_sdd_handoff"));
            }
        }
        QVERIFY(!legacy.contains("team_planning_sdd_status"));
        const auto developer = listWith({{"team", QJsonObject{{"role", "developer"}}}});
        QVERIFY(developer.contains("team_task_route_verify"));
        QVERIFY(developer.contains("team_task_update"));
        QVERIFY(developer.contains("team_task_places"));
        QVERIFY(!developer.contains("team_task_cleanup"));
        QVERIFY(!developer.contains("team_task_create"));
        const auto reviewer = listWith({{"team", QJsonObject{{"role", "reviewer"}}}});
        QStringList teamReads;
        for (const auto& name : reviewer)
            if (name.startsWith("team_"))
                teamReads.append(name);
        teamReads.sort();
        QCOMPARE(teamReads,
                 (QStringList{"team_get", "team_status", "team_task_places", "team_tasks"}));
        const QStringList stranger = listWith({{"ok", true}, {"number", "1234"}});
        QVERIFY(!stranger.contains("team_get"));
        QVERIFY(stranger.contains("agents_send"));
    }
};

QTEST_GUILESS_MAIN(TeamAgentToolsTest)
#include "TeamAgentToolsTest.moc"
