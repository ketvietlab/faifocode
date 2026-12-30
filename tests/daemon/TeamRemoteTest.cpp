// ADR 0116: team commands from a paired phone, at the session host. They meet the rules a
// local client meets, are held to the fields of §4 and answer with the read model of §6,
// checked against the contract's fixture. No real provider is started.
#include "AgentTestFixture.h"
#include "teams/TeamCoordinator.h"
#include "teams/TeamPlanningView.h"
#include "teams/TeamRemoteView.h"

#include <QFile>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>

using namespace agent_test;
namespace remote = faifocode::daemon::teams::remote;

namespace {

void git(const QString& directory, const QStringList& arguments) {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start("git", arguments);
    QVERIFY(process.waitForFinished(15000));
    QVERIFY2(process.exitCode() == 0, process.readAllStandardError().constData());
}

QJsonObject contract() {
    QFile file(QStringLiteral(FAIFOCODE_TEST_FIXTURES "/team-remote-v1.json"));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

// The fields that may be null in place of their value.
const QSet<QString> nullable{"now", "recommended", "pull_request_number", "owner_number"};
// An actor names a member with its number, or the user or the daemon with its role only.
const QSet<QString> actors{"raised_by", "actor"};

// The answer has the keys the fixture's object has, recursively, with the same JSON type.
void sameShape(const QJsonValue& actual, const QJsonValue& expected, const QString& path) {
    const QString key = path.section('.', -1).section('[', 0, 0);
    if (expected.isNull() || (actual.isNull() && nullable.contains(key)))
        return;
    if (actors.contains(key)) {
        QVERIFY2(actual.toObject().value("role").isString(), qPrintable(path));
        return;
    }
    QVERIFY2(actual.type() == expected.type() || (expected.isDouble() && actual.isDouble()),
             qPrintable(path + ": " + QString::number(actual.type()) + " for " +
                        QString::number(expected.type())));
    if (expected.isObject()) {
        const QJsonObject want = expected.toObject();
        auto have = actual.toObject();
        if (!want.contains("planning"))
            have.remove("planning");
        if (!want.contains("planning_round"))
            have.remove("planning_round");
        const QStringList wantList = want.keys();
        const QStringList haveList = have.keys();
        const QSet<QString> wantKeys(wantList.cbegin(), wantList.cend());
        const QSet<QString> haveKeys(haveList.cbegin(), haveList.cend());
        QVERIFY2(wantKeys == haveKeys,
                 qPrintable(path + ": " + QStringList(haveKeys.values()).join(',') + " for " +
                            QStringList(wantKeys.values()).join(',')));
        for (const QString& key : want.keys())
            sameShape(have.value(key), want.value(key), path + "." + key);
    } else if (expected.isArray() && !expected.toArray().isEmpty() && !actual.toArray().isEmpty()) {
        sameShape(actual.toArray().first(), expected.toArray().first(), path + "[0]");
    }
}

struct Team final {
    QString id;
    QString leader;
    QString developer;
    QString reviewer;
};

} // namespace

class TeamRemoteTest final : public QObject {
    Q_OBJECT

  private:
    remote::Ids ids{[](const QString& path) { return "repo:" + QFileInfo(path).fileName(); },
                    [](const QString& path) { return "wt:" + QFileInfo(path).fileName(); }};
    int sent_ = 0;

    QJsonObject phone(Fixture& fixture, const QString& type, const QJsonObject& payload,
                      const QString& commandId = {}) {
        QJsonObject message = request(type, payload);
        message.insert("message_id", commandId.isEmpty()
                                         ? QStringLiteral("team-command-%1").arg(++sent_)
                                         : commandId);
        QJsonObject answer;
        bool answered = false;
        fixture.host->remoteTeamCommand(message, ids, [&](const QJsonObject& result) {
            answer = result;
            answered = true;
        });
        [&] { QTRY_VERIFY_WITH_TIMEOUT(answered, 10000); }();
        return answer;
    }

    QJsonObject local(Fixture& fixture, const QString& type, const QJsonObject& payload) {
        return fixture.host->handleCommand(request(type, payload), "desktop-test");
    }

    QString repository(Fixture& fixture) {
        const QString path = fixture.directory.filePath("shop");
        if (QDir(path).exists())
            return path;
        QDir().mkpath(path);
        git(path, {"init", "-q", "-b", "integration"});
        git(path, {"-c", "user.email=t@example.com", "-c", "user.name=T", "commit", "-q",
                   "--allow-empty", "-m", "start"});
        return path;
    }

    QJsonObject createPayload(Fixture& fixture,
                              const QString& reviewerProvider = QStringLiteral("claude")) {
        QJsonObject payload{
            {"repository", repository(fixture)},
            {"name", "Shop"},
            {"goal", "Ship the shop"},
            {"integration_branch", "integration"},
            {"merge_policy", "leader"},
            {"plan",
             QJsonObject{
                 {"leader", QJsonObject{{"provider", "claude"}}},
                 {"developers", QJsonObject{{"count", 1},
                                            {"provider", "codex"},
                                            {"members", QJsonArray{QJsonObject{{"lane", "Web"}}}}}},
                 {"reviewer", QJsonObject{{"provider", reviewerProvider}}}}}};
        if (reviewerProvider == QStringLiteral("codex")) {
            payload.insert("execution_policy", "full");
            payload.insert("risk_acknowledged", true);
        }
        return payload;
    }

    Team create(Fixture& fixture, const QString& reviewerProvider = QStringLiteral("claude")) {
        const QJsonObject created =
            phone(fixture, "team.create", createPayload(fixture, reviewerProvider));
        const QJsonObject team = created.value("team").toObject();
        Team result{.id = team.value("id").toString()};
        for (const QJsonValue& value : team.value("members").toArray()) {
            const QJsonObject member = value.toObject();
            const QString role = member.value("role").toString();
            (role == "leader"     ? result.leader
             : role == "reviewer" ? result.reviewer
                                  : result.developer) = member.value("session_id").toString();
        }
        return result;
    }

    qint64 revision(Fixture& fixture, const QString& team) {
        return phone(fixture, "team.get", {{"team_id", team}})
            .value("team")
            .toObject()
            .value("revision")
            .toInteger();
    }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void planningViewWireFixtures() {
        QFile wire(QStringLiteral(FAIFOCODE_TEST_FIXTURES "/team-planning-view-v1.json"));
        QVERIFY(wire.open(QIODevice::ReadOnly));
        const auto cases =
            QJsonDocument::fromJson(wire.readAll()).object().value("cases").toArray();
        QVERIFY(!cases.isEmpty());
        QHash<QString, QJsonObject> examples;
        for (const auto& value : cases)
            examples.insert(value.toObject().value("name").toString(), value.toObject());

        Fixture fixture;
        QVERIFY(fixture.open());
        const auto created = phone(fixture, "team.create", createPayload(fixture));
        QVERIFY2(
            created.value("ok").toBool(),
            qPrintable(QString::fromUtf8(QJsonDocument(created).toJson(QJsonDocument::Compact))));
        const auto id = created.value("team").toObject().value("id").toString();
        QVERIFY(!id.isEmpty());

        const auto check = [&](const QString& name) {
            const auto example = examples.value(name);
            QVERIFY2(!example.isEmpty(), qPrintable(name));
            auto payload = example.value("request").toObject();
            payload.insert("team_id", id);
            const auto command = example.value("command").toString();
            const auto expected = example.value("response").toObject();
            QCOMPARE(local(fixture, command, payload), expected);
            QCOMPARE(phone(fixture, command, payload), expected);
        };

        check("never-planned");
        check("history-empty");
        check("bad-limit");
        check("missing-round");
        const auto emptySummary = phone(fixture, "team.get", {{"team_id", id}});
        QVERIFY(emptySummary.value("team").toObject().value("planning").isNull());

        const auto before = revision(fixture, id);
        const QJsonObject open{{"team_id", id},
                               {"expected_revision", before},
                               {"planning", true},
                               {"planning_workflow", "spec_driven"},
                               {"planning_sdd_version", 2}};
        const auto openingLegacy = phone(fixture, "team.update", open, "planning-open-legacy");
        QVERIFY(!openingLegacy.value("ok").toBool());

        const auto createdPlanning = [&] {
            auto payload = createPayload(fixture);
            payload.insert("planning", true);
            payload.insert("planning_workflow", "spec_driven");
            payload.insert("planning_sdd_version", 2);
            return phone(fixture, "team.create", payload, "create-spec-driven-plan");
        };
        const auto planned = createdPlanning();
        QVERIFY(planned.value("ok").toBool());
        QCOMPARE(createdPlanning(), planned);
        const auto team = planned.value("team").toObject();
        const auto plannedId = team.value("id").toString();
        QCOMPARE(team.value("planning"),
                 QJsonValue(QJsonObject{{"round", 1}, {"stage", "writing"}}));
        fixture.restart();

        auto expectedWriting = examples.value("writing-v2").value("response").toObject();
        auto writing = expectedWriting.value("planning").toObject();
        writing.insert("round", 1);
        expectedWriting.insert("planning", writing);
        QCOMPARE(phone(fixture, "team.planning.overview", {{"team_id", plannedId}}),
                 expectedWriting);
        QCOMPARE(local(fixture, "team.planning.overview", {{"team_id", plannedId}}),
                 expectedWriting);
        QCOMPARE(phone(fixture, "team.planning.round.get",
                       {{"team_id", plannedId}, {"round", 1}, {"revision", 99}}),
                 examples.value("missing-revision").value("response").toObject());

        const auto legacyGet =
            local(fixture, "team.get", {{"team_id", plannedId}}).value("team").toObject();
        QCOMPARE(legacyGet.value("planning"), QJsonValue(true));
        QCOMPARE(legacyGet.value("planning_view"), team.value("planning"));
        const auto forbidden = fixture.host->handleCommand(
            request("team.planning.overview", {{"team_id", plannedId}}), "cloud-control-v2");
        QCOMPARE(forbidden.value("error_code"), QJsonValue("forbidden"));
        const auto unknown = phone(fixture, "team.planning.overview",
                                   {{"team_id", plannedId}, {"repository", "/private/worktree"}});
        QCOMPARE(unknown.value("error_code"), QJsonValue("invalid_payload"));
    }

    void planningCheckKeepsPairedWriteFences() {
        namespace model = faifocode::daemon::teams;
        Fixture fixture;
        QVERIFY(fixture.open());
        auto payload = createPayload(fixture);
        payload.insert("planning", true);
        payload.insert("planning_workflow", "spec_driven");
        payload.insert("planning_sdd_version", 2);
        const auto created = phone(fixture, "team.create", payload);
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const auto id = created.value("team").toObject().value("id").toString();
        auto* coordinator = fixture.host->findChild<model::TeamCoordinator*>();
        QVERIFY(coordinator);
        const auto current = [&] { return coordinator->team(id.toLongLong()); };
        QVERIFY(current());
        const auto leader = current()->memberWithRole(model::role::leader)->sessionId;
        const auto decision = fixture.agents(
            leader, "agents.team_decision_raise",
            {{"question", "Ready for this plan?"}, {"choices", QJsonArray{"Yes", "No"}}});
        QVERIFY2(decision.value("ok").toBool(), qPrintable(text(decision)));
        const auto decisionId = current()->decisions.last().id;
        const QString repositoryIdentity(64, u'a');
        const QString head(40, u'b');
        QVERIFY(coordinator
                    ->recordSddCheck(*current(), leader, "001-example", repositoryIdentity, head,
                                     false, false)
                    .ok());
        const auto before = current()->revision;
        QVERIFY(coordinator
                    ->recordSddCheck(*current(), leader, "001-example", repositoryIdentity, head,
                                     true, false,
                                     {{"specify", QJsonObject{{"presence", "missing"}}}})
                    .ok());
        QVERIFY(current()->revision > before);
        for (const auto& [command, fields] : QList<std::pair<QString, QJsonObject>>{
                 {"team.decision.answer", {{"decision_id", decisionId}, {"choice", "Yes"}}},
                 {"team.member.add", {{"name", "API"}, {"provider", "codex"}}},
                 {"team.update", {{"paused", true}}}}) {
            auto request = fields;
            request.insert("team_id", id);
            request.insert("expected_revision", before);
            const auto answer = phone(fixture, command, request);
            QVERIFY2(answer.value("ok").toBool(), qPrintable(text(answer)));
        }
    }

    void planningViewHistoricalFixtures() {
        QFile wire(QStringLiteral(FAIFOCODE_TEST_FIXTURES "/team-planning-view-v1.json"));
        QVERIFY(wire.open(QIODevice::ReadOnly));
        QHash<QString, QJsonObject> examples;
        for (const auto& value :
             QJsonDocument::fromJson(wire.readAll()).object().value("cases").toArray())
            examples.insert(value.toObject().value("name").toString(), value.toObject());

        namespace model = faifocode::daemon::teams;
        model::Team team;
        team.id = 3;
        team.planning = true;
        team.planningByPullRequest = true;
        team.planNumber = 3;
        const QJsonObject ready{{"presence", "present"}, {"valid", true}};
        const QJsonObject waiting{{"presence", "present"}, {"blocked", true}};
        QJsonObject validation{{"constitution", ready},
                               {"specify", QJsonObject{{"presence", "present"}, {"valid", false}}},
                               {"plan", waiting},
                               {"checklist", waiting},
                               {"tasks", waiting},
                               {"analyze", waiting},
                               {"agents", QJsonObject{{"presence", "missing"}}}};
        const QString spec = "specs/003-order-refunds/spec.md";
        const auto issue = [&](const QString& id, int line) {
            return QJsonObject{{"id", id},
                               {"line", line},
                               {"path", spec},
                               {"remedy", "Describe how to test this story independently."}};
        };
        validation.insert("diagnostics",
                          QJsonArray{issue("US1", 43), issue("US2", 53), issue("US2", 53)});
        team.planSdd = {{"planning_sdd_version", 2},
                        {"revision", 2},
                        {"feature_id", "003-order-refunds"},
                        {"state", "invalid"},
                        {"validation", validation}};
        const auto check = [&](const QString& name) {
            const auto example = examples.value(name);
            QVERIFY2(!example.isEmpty(), qPrintable(name));
            QCOMPARE(model::planning_view::read(&team, example.value("command").toString(),
                                                example.value("request").toObject()),
                     example.value("response").toObject());
        };
        const auto invalid = team.planSdd;
        team.planPullRequest = "https://github.com/example/sample/pull/146";
        team.planSdd = {};
        check("standard-owner-turn");
        team.planPullRequest.clear();
        team.planning = false;
        team.planSdd = {{"planning_sdd_version", 2}, {"revision", 0}, {"state", "ended_manually"}};
        check("ended");
        team.standardPlanHistory = {QJsonObject{{"number", 1}, {"standard", true}}};
        check("older-standard-unknown-counts-and-pr");
        team.standardPlanHistory = {
            QJsonObject{{"number", 1}, {"standard", true}, {"merge_commit", QString(40, u'1')}}};
        team.tasks = {{.id = "T-1"}, {.id = "T-2", .state = model::state::done}};
        check("older-standard-approved-unknown-counts");
        auto standard = team.standardPlanHistory.first().toObject();
        standard.insert("tracked", true);
        standard.insert("standard_tasks", QJsonArray{"T-2"});
        team.standardPlanHistory = {standard};
        check("standard-all-linked-tasks-done");
        team.tasks.clear();
        team.standardPlanHistory = {};
        team.planning = true;
        team.planSdd = invalid;
        check("invalid-v2");

        const auto older = team.planSdd;
        for (const auto& key : {"specify", "plan", "checklist", "tasks", "analyze"})
            validation.insert(key, ready);
        validation.remove("diagnostics");
        team.planSdd.insert("check_history", QJsonObject{{"2", older}});
        team.planSdd.insert("validation", validation);
        team.planSdd.insert("revision", 9);
        team.planSdd.insert("state", "checked");
        team.planPullRequest = "https://github.com/example/sample/pull/146";
        check("owner-turn");
        check("older-check-documents-only");

        team.planSdd.insert("merge_problem", "wrong_head");
        check("open-pr-moved-head");
        team.planSdd.remove("merge_problem");
        team.planning = false;
        team.planSdd.insert("state", "approved");
        team.planMergeCommit = QString(40, u'1');
        check("approved-before-handoff");

        auto historical = team.planSdd;
        historical.insert("number", 2);
        historical.insert("pull_request", team.planPullRequest);
        historical.insert("merge_commit", team.planMergeCommit);
        historical.remove("check_history");
        historical.insert("handoff", QJsonObject{{"state", "dispatched"},
                                                 {"planning_merge", team.planMergeCommit},
                                                 {"revision", 9}});
        QJsonObject links;
        QJsonArray evidence;
        for (int n = 1; n <= 3; ++n) {
            const QString id = QStringLiteral("T-%1").arg(n);
            team.tasks.append(model::Task{.id = id, .state = model::state::done});
            links.insert(id, QJsonObject{{"task", id}});
            evidence.append(QJsonObject{{"task_id", id}});
        }
        historical.insert("task_links", links);
        historical.insert("convergence", QJsonObject{{"state", "verified"},
                                                     {"revision", 9},
                                                     {"planning_merge", team.planMergeCommit},
                                                     {"evidence", evidence}});
        team.planSddHistory.append(historical);
        team.planSddHistory.append(QJsonObject{
            {"number", 1},
            {"revision", 4},
            {"change_id", "add-guest-checkout"},
            {"state", "archived"},
            {"merge_commit", team.planMergeCommit},
            {"archive", QJsonObject{{"state", "archived"}, {"merge_commit", QString(40, u'2')}}},
            {"pull_request", team.planPullRequest},
            {"validation",
             QJsonObject{
                 {"proposal", ready}, {"specs", ready}, {"design", ready}, {"tasks", ready}}},
            {"task_links", QJsonObject{{"one", QJsonObject{{"task", "T-1"}}},
                                       {"two", QJsonObject{{"task", "T-2"}}}}}});
        check("verified-delivery");
        check("archived-v1");
        const auto savedTasks = team.tasks;
        team.tasks.last().state = model::state::ready;
        team.tasks.append(model::Task{.id = "T-4", .state = model::state::todo});
        links.insert("four", QJsonObject{{"task", "T-4"}});
        team.planSdd.insert("task_links", links);
        team.planSdd.insert("handoff", historical.value("handoff"));
        team.planSdd.insert("convergence",
                            QJsonObject{{"evidence", QJsonArray{evidence.at(0), evidence.at(1)}}});
        check("tasks-include-ready");
        team.tasks = savedTasks;
        for (const auto* field : {"task_links", "handoff", "convergence"})
            team.planSdd.remove(field);
        team.planning = true;
        team.planSdd.insert("state", "checked");
        team.planMergeCommit.clear();
        check("history-first-page");
        check("history-last-page");

        team.planning = false;
        team.planMergeCommit = QString(40, u'1');
        team.planSdd.insert("state", "approved");
        team.planSdd.insert("handoff", historical.value("handoff"));
        team.planSdd.insert("task_links", QJsonObject{{"one", QJsonObject{{"task", "T-23"}}},
                                                      {"two", QJsonObject{{"task", "T-24"}}},
                                                      {"three", QJsonObject{{"task", "T-25"}}},
                                                      {"four", QJsonObject{{"task", "T-26"}}}});
        team.planSdd.insert(
            "convergence",
            QJsonObject{{"state", "gaps"},
                        {"revision", 9},
                        {"planning_merge", team.planMergeCommit},
                        {"gaps", QJsonArray{QJsonObject{{"deliverable", "one"},
                                                        {"reason", "merge_evidence_missing"},
                                                        {"source_ids", QJsonArray{"FR-007"}}}}}});
        const auto archived = examples.value("delivery-gap-after-refresh");
        const auto archivedResponse = model::planning_view::read(
            &team, archived.value("command").toString(), archived.value("request").toObject(),
            [](const QString& task) {
                return QStringList{"T-23", "T-24", "T-25", "T-26"}.contains(task)
                           ? model::state::done
                           : QString{};
            });
        QCOMPARE(archivedResponse, archived.value("response").toObject());

        validation.insert("diagnostics",
                          QJsonArray{QJsonObject{{"id", "/Users/example/secret"},
                                                 {"path", "specs/../../private/file.md"},
                                                 {"remedy", "Read /Users/example/secret."},
                                                 {"line", 2}}});
        team.planSdd.insert("validation", validation);
        const auto sanitized =
            model::planning_view::read(&team, "team.planning.overview", {{"team_id", "3"}});
        const auto json = QJsonDocument(sanitized).toJson(QJsonDocument::Compact);
        QVERIFY(!json.contains("/Users/example"));
        QVERIFY(!json.contains("../../"));
        QVERIFY(json.contains("Review this part of the Planning document."));
    }

    void standardPlanningProgress_data() {
        QTest::addColumn<bool>("tracked");
        QTest::addColumn<QStringList>("links");
        QTest::addColumn<QString>("linkedState");
        QTest::addColumn<bool>("archived");
        QTest::addColumn<int>("total");
        QTest::addColumn<QString>("code");
        QTest::addColumn<QString>("who");
        QTest::addColumn<QString>("taskStep");
        QTest::newRow("legacy") << false << QStringList{} << QString{} << false << -1 << "none"
                                << "none" << "waiting";
        QTest::newRow("tracked-zero") << true << QStringList{} << QString{} << false << 0
                                      << "create_tasks" << "leader" << "now";
        QTest::newRow("linked-work") << true << QStringList{"T-3"} << "in_progress" << false << 1
                                     << "complete_tasks" << "team" << "done";
        QTest::newRow("linked-done")
            << true << QStringList{"T-3"} << "done" << false << 1 << "none" << "none" << "done";
        QTest::newRow("missing") << true << QStringList{"T-4"} << QString{} << false << -1 << "none"
                                 << "none" << "waiting";
        QTest::newRow("done-and-missing") << true << QStringList{"T-3", "T-4"} << "done" << false
                                          << -1 << "none" << "none" << "waiting";
        QTest::newRow("unfinished-and-missing")
            << true << QStringList{"T-3", "T-4"} << "in_progress" << false << -1 << "complete_tasks"
            << "team" << "done";
        QTest::newRow("archived-done")
            << true << QStringList{"T-3"} << "done" << true << 1 << "none" << "none" << "done";
    }

    void standardPlanningProgress() {
        QFETCH(bool, tracked);
        QFETCH(QStringList, links);
        QFETCH(QString, linkedState);
        QFETCH(bool, archived);
        QFETCH(int, total);
        QFETCH(QString, code);
        QFETCH(QString, who);
        QFETCH(QString, taskStep);
        namespace model = faifocode::daemon::teams;
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString id = create(fixture).id;
        QVERIFY(!id.isEmpty());
        auto* coordinator = fixture.host->findChild<model::TeamCoordinator*>();
        QVERIFY(coordinator);
        const model::Team* live = coordinator->team(id.toLongLong());
        QVERIFY(live);
        auto team = *live;
        team.planNumber = 1;
        team.planning = false;
        team.planningByPullRequest = true;
        team.planMergeCommit = QString(40, u'1');
        team.tracksStandardPlan = tracked;
        team.standardPlanTasks = links;
        team.tasks = {{.id = "T-1"}, {.id = "T-2", .state = model::state::done}};
        if (archived) {
            const TeamRoundRecord round{.teamId = team.id,
                                        .round = 1,
                                        .startedAt = "2026-01-01T00:00:00Z",
                                        .closedAt = "2026-01-02T00:00:00Z",
                                        .actor = "user",
                                        .teamRevision = team.revision,
                                        .tasks = 1};
            const TeamRoundItem item{.teamId = team.id,
                                     .round = 1,
                                     .kind = "task",
                                     .number = 3,
                                     .itemId = "T-3",
                                     .document = {{"id", "T-3"}, {"state", linkedState}}};
            QString error;
            QVERIFY2(fixture.journal->writeTeamRound(round, {item}, &error), qPrintable(error));
        } else if (!linkedState.isEmpty()) {
            team.tasks.append(model::Task{.id = "T-3", .state = linkedState});
        }
        QVERIFY(
            fixture.journal->saveTeam(team.id, team.revision, toJson(team), team.memberSessions()));
        fixture.restart();

        const QJsonObject payload{{"team_id", id}};
        const QJsonObject selector{{"team_id", id}, {"round", 1}};
        const auto overview = local(fixture, "team.planning.overview", payload);
        QCOMPARE(phone(fixture, "team.planning.overview", payload), overview);
        QCOMPARE(local(fixture, "team.planning.round.get", selector), overview);
        QCOMPARE(phone(fixture, "team.planning.round.get", selector), overview);
        QVERIFY(overview.value("ok").toBool());
        const auto view = overview.value("planning").toObject();
        QCOMPARE(view.value("stage"), QJsonValue("in_progress"));
        const QJsonObject next{{"code", code}, {"who", who}};
        QCOMPARE(view.value("next").toObject(), next);
        const auto steps = view.value("steps").toArray();
        QCOMPARE(steps.at(0).toObject().value("state"), QJsonValue("done"));
        QCOMPARE(steps.at(1).toObject().value("state"), QJsonValue(taskStep));
        QVERIFY(!steps.at(2).toObject().contains("done"));
        if (code == "none") {
            QCOMPARE(steps.at(2).toObject().value("state"), QJsonValue("waiting"));
            QVERIFY(!steps.at(2).toObject().contains("total"));
        }
        if (total < 0) {
            QVERIFY(!view.contains("tasks"));
            QVERIFY(!steps.at(1).toObject().contains("total"));
        } else {
            const auto tasks = view.value("tasks").toObject();
            QCOMPARE(tasks.value("total"), QJsonValue(total));
            QCOMPARE(tasks.value("done"), QJsonValue(linkedState == "done" ? 1 : 0));
            QCOMPARE(tasks.value("archived"), QJsonValue(archived ? 1 : 0));
        }

        const auto history = local(fixture, "team.planning.history", payload);
        QCOMPARE(phone(fixture, "team.planning.history", payload), history);
        const auto entry = history.value("rounds").toArray().first().toObject();
        QCOMPARE(entry.value("stage"), QJsonValue("in_progress"));
        if (total < 0)
            QVERIFY(!entry.contains("tasks_total"));
        else
            QCOMPARE(entry.value("tasks_total"), QJsonValue(total));

        const QJsonObject summary{{"round", 1}, {"stage", "in_progress"}};
        const auto localSnapshot = local(fixture, "team.get", payload).value("team").toObject();
        const auto pairedSnapshot = phone(fixture, "team.get", payload).value("team").toObject();
        QCOMPARE(localSnapshot.value("planning_view").toObject(), summary);
        QCOMPARE(pairedSnapshot.value("planning").toObject(), summary);
        const auto localDirectory = local(fixture, "team.list", {}).value("teams").toArray();
        const auto pairedDirectory = phone(fixture, "team.list", {}).value("teams").toArray();
        QCOMPARE(localDirectory.first().toObject().value("planning_view").toObject(), summary);
        QCOMPARE(pairedDirectory.first().toObject().value("planning").toObject(), summary);
    }

    void planningKeepsDistinctRequirementScenarioDiagnosticsOnTheSameLine() {
        namespace model = faifocode::daemon::teams;
        const auto diagnostic = [](const QString& id) {
            return QJsonObject{{"id", id},
                               {"path", "specs/003-order-refunds/tasks.md"},
                               {"line", 12},
                               {"remedy", "Cover the declared pair with a task."}};
        };
        const auto first = diagnostic("FR-001/AS-001");
        const auto second = diagnostic("FR-001/AS-002");
        model::Team team;
        team.id = 3;
        team.planning = true;
        team.planningByPullRequest = true;
        team.planNumber = 1;
        team.planSdd = {
            {"planning_sdd_version", 2},
            {"feature_id", "003-order-refunds"},
            {"state", "invalid"},
            {"validation", QJsonObject{{"diagnostics", QJsonArray{first, second, first}}}}};
        const auto view = model::planning_view::read(&team, "team.planning.overview", {})
                              .value("planning")
                              .toObject();
        const auto issues = view.value("document_issues").toArray();
        QCOMPARE(issues.size(), 1);
        const auto places = issues.first().toObject().value("places").toArray();
        QCOMPARE(places.size(), 2);
        QCOMPARE(places.at(0).toObject().value("id"), QJsonValue("FR-001/AS-001"));
        QCOMPARE(places.at(1).toObject().value("id"), QJsonValue("FR-001/AS-002"));
        QCOMPARE(view.value("steps").toArray().first().toObject().value("issues"), QJsonValue(2));
    }

    void pairedMemberRoles_data() {
        QTest::addColumn<QString>("wireRole");
        QTest::addColumn<QString>("expectedRole");
        QTest::addColumn<bool>("named");
        QTest::newRow("legacy-omitted") << QString{} << QString("developer") << true;
        QTest::newRow("developer") << QString("developer") << QString("developer") << true;
        QTest::newRow("reviewer") << QString("reviewer") << QString("reviewer") << true;
        QTest::newRow("reviewer-default-name")
            << QString("reviewer") << QString("reviewer") << false;
    }

    void pairedMemberRoles() {
        QFETCH(QString, wireRole);
        QFETCH(QString, expectedRole);
        QFETCH(bool, named);
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture);
        const int before = local(fixture, "session.list", {}).value("sessions").toArray().size();
        QJsonObject payload{{"team_id", team.id},
                            {"provider", expectedRole == "reviewer" ? "claude" : "codex"},
                            {"expected_revision", revision(fixture, team.id)}};
        if (!wireRole.isEmpty())
            payload.insert("role", wireRole);
        if (named)
            payload.insert("name", "Added member");
        if (expectedRole == "developer")
            payload.insert("paths", QJsonArray{"docs"});
        const auto added = phone(fixture, "team.member.add", payload, "member-role-add");
        QVERIFY2(added.value("ok").toBool(), qPrintable(text(added)));
        const auto members = added.value("team").toObject().value("members").toArray();
        QCOMPARE(members.size(), 4);
        int leaders = 0;
        int matching = 0;
        for (const auto& value : members) {
            const auto member = value.toObject();
            leaders += member.value("role") == "leader";
            // A phone sees a member's name as its title (T-10).
            if (member.value("title") == (named ? "Added member" : "Reviewer 2")) {
                QCOMPARE(member.value("role").toString(), expectedRole);
                ++matching;
            }
        }
        QCOMPARE(leaders, 1);
        QCOMPARE(matching, 1);
        // A lost acknowledgement replays the same result, rather than creating another role.
        QCOMPARE(phone(fixture, "team.member.add", payload, "member-role-add"), added);
        QCOMPARE(local(fixture, "session.list", {}).value("sessions").toArray().size(), before + 1);
    }

    void invalidPairedMemberRolesCreateNothing() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture);
        const auto count = [&] {
            return local(fixture, "session.list", {}).value("sessions").toArray().size();
        };
        const int before = count();
        for (const QJsonValue& role :
             {QJsonValue("leader"), QJsonValue("Reviewer"), QJsonValue(" reviewer"), QJsonValue(""),
              QJsonValue(QJsonValue::Null), QJsonValue(3), QJsonValue(true),
              QJsonValue(QJsonArray{}), QJsonValue(QJsonObject{})}) {
            const auto result = phone(fixture, "team.member.add",
                                      {{"team_id", team.id},
                                       {"role", role},
                                       {"name", "Refused member"},
                                       {"provider", "claude"},
                                       {"expected_revision", revision(fixture, team.id)}});
            QCOMPARE(result.value("error_code").toString(), QString("invalid_payload"));
            QCOMPARE(count(), before);
        }
        // Assignment role is not an actor credential: body-level impersonation stays forbidden.
        const auto spoofed = phone(fixture, "team.member.add",
                                   {{"team_id", team.id},
                                    {"role", "reviewer"},
                                    {"actor", "leader"},
                                    {"provider", "claude"},
                                    {"expected_revision", revision(fixture, team.id)}});
        QCOMPARE(spoofed.value("error_code").toString(), QString("invalid_payload"));
        const auto escalated = phone(fixture, "team.member.add",
                                     {{"team_id", team.id},
                                      {"role", "reviewer"},
                                      {"provider", "codex"},
                                      {"execution_policy", "full"},
                                      {"risk_acknowledged", true},
                                      {"expected_revision", revision(fixture, team.id)}});
        QCOMPARE(escalated.value("error_code").toString(), QString("invalid_payload"));
        QCOMPARE(count(), before);
        QCOMPARE(phone(fixture, "team.get", {{"team_id", team.id}})
                     .value("team")
                     .toObject()
                     .value("members")
                     .toArray()
                     .size(),
                 3);
    }

    void pairedReviewerKeepsPolicyLimitAndRevisionFence() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture);
        const int before = local(fixture, "session.list", {}).value("sessions").toArray().size();
        QJsonObject payload{{"team_id", team.id},
                            {"role", "reviewer"},
                            {"provider", "codex"},
                            {"expected_revision", revision(fixture, team.id)}};
        QCOMPARE(phone(fixture, "team.member.add", payload).value("error_code").toString(),
                 QString("reviewer_unsupported"));
        payload.insert("provider", "unavailable");
        QCOMPARE(phone(fixture, "team.member.add", payload).value("error_code").toString(),
                 QString("provider_unavailable"));
        QCOMPARE(local(fixture, "session.list", {}).value("sessions").toArray().size(), before);
        payload.insert("provider", "claude");
        const auto added = phone(fixture, "team.member.add", payload);
        QVERIFY2(added.value("ok").toBool(), qPrintable(text(added)));
        QCOMPARE(phone(fixture, "team.member.add", payload).value("error_code").toString(),
                 QString("stale_team"));
        // A third reviewer joins; a fourth is refused.
        payload.insert("expected_revision", revision(fixture, team.id));
        const auto third = phone(fixture, "team.member.add", payload);
        QVERIFY2(third.value("ok").toBool(), qPrintable(text(third)));
        payload.insert("expected_revision", revision(fixture, team.id));
        QCOMPARE(phone(fixture, "team.member.add", payload).value("error_code").toString(),
                 QString("role_taken"));
        QCOMPARE(local(fixture, "session.list", {}).value("sessions").toArray().size(), before + 2);
    }

    void pairedLanguageRejectsWholeMutationAndActorSpoofing() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture); // missing preference: Follow prompt
        const auto read = [&] {
            return phone(fixture, "team.get", {{"team_id", team.id}}).value("team").toObject();
        };
        const auto before = read();
        QCOMPARE(before.value("language").toString(), QString("auto"));
        const auto unchanged = [&] {
            const auto after = read();
            for (const QString& key :
                 {QString("language"), QString("paused"), QString("goal"), QString("revision")})
                QCOMPARE(after.value(key), before.value(key));
        };
        for (const QJsonValue& invalid : {QJsonValue("fr"), QJsonValue(""), QJsonValue(3)}) {
            const auto refused = phone(fixture, "team.update",
                                       {{"team_id", team.id},
                                        {"language", invalid},
                                        {"paused", true},
                                        {"expected_revision", revision(fixture, team.id)}});
            QCOMPARE(refused.value("error_code").toString(), QString("invalid_payload"));
            unchanged();
        }
        const auto spoofed = phone(fixture, "team.update",
                                   {{"team_id", team.id},
                                    {"language", "vi"},
                                    {"actor", "leader"},
                                    {"paused", true},
                                    {"expected_revision", revision(fixture, team.id)}});
        QCOMPARE(spoofed.value("error_code").toString(), QString("invalid_payload"));
        unchanged();
        for (const QJsonValue& invalid : {QJsonValue("fr"), QJsonValue(""), QJsonValue(3)}) {
            auto payload = createPayload(fixture);
            payload.insert("name", "Refused content preference");
            payload.insert("language", invalid);
            const auto refused = phone(fixture, "team.create", payload);
            QCOMPARE(refused.value("error_code").toString(), QString("invalid_payload"));
            QCOMPARE(phone(fixture, "team.list", {}).value("teams_total").toInt(), 1);
            unchanged();
        }
        auto payload = createPayload(fixture);
        payload.insert("name", "Automatic content");
        payload.insert("language", "auto");
        const auto created = phone(fixture, "team.create", payload);
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        QCOMPARE(created.value("team").toObject().value("language").toString(), QString("auto"));
    }

    void decisionAuditProjectsOnlyValidatedReadOnlyMetadata() {
        using namespace faifocode::daemon::teams;
        QJsonObject team{
            {"id", "7"},
            {"members",
             QJsonArray{
                 QJsonObject{{"session_id", "lead"}, {"role", "leader"}, {"number", "1"}},
                 QJsonObject{{"session_id", "rev"}, {"role", "reviewer"}, {"number", "2"}}}}};
        risk::Decision advisory{.teamId = 7,
                                .route = risk::Route::LeaderDirect,
                                .risk = "advisory",
                                .kind = "explanation",
                                .gateReason = "advisory",
                                .reason = "answer_directly",
                                .actor = "lead",
                                .revision = "team:7:4",
                                .teamRevision = 5,
                                .at = "2026-11-17T10:00:00.000Z",
                                .followUp = "answer_only"};
        team.insert("last_routing_decision", risk::toJson(advisory));
        const auto projectedTeam = remote::summary(team, ids);
        QCOMPARE(projectedTeam.value("last_routing_decision").toObject().value("route"),
                 QJsonValue("leader_direct"));
        QVERIFY(!projectedTeam.contains("authorization_granted"));

        review_policy::Record record{.revision = QString(40, 'a'),
                                     .reviewer = "rev",
                                     .round = 1,
                                     .findings = {{.id = "matrix",
                                                   .severity = "p2",
                                                   .impact = "required_check",
                                                   .scope = "task",
                                                   .evidence = QString(64, 'e'),
                                                   .closeWhen = "matrix_passes"}}};
        QJsonObject local{
            {"id", "T-1"},
            {"round", 1},
            {"round_limit", 2},
            {"reviewer", "rev"},
            {"head_commit", QString(40, 'a')},
            {"review_block", "review_interrupted"},
            {"review_findings", review_policy::toJson(record)},
            {"history",
             QJsonArray{QJsonObject{
                 {"kind", "review_interrupted"},
                 {"data",
                  QJsonObject{{"round", 1},
                              {"content_round_counted", false},
                              {"command", "private command"},
                              {"output", "private output"},
                              {"changes", QJsonArray{QJsonObject{
                                              {"field", "worktree"},
                                              {"before", "unreadable"},
                                              {"after", "/private/synthetic/source"}}}}}}}}}};
        const auto projected = remote::taskDetail(local, team, ids);
        QCOMPARE(projected.value("round_limit"), QJsonValue(2));
        QCOMPARE(projected.value("head_commit"), QJsonValue(QString(40, 'a')));
        QCOMPARE(projected.value("reviewer"), QJsonValue("rev"));
        const auto findingRecord = projected.value("review_findings").toObject();
        QCOMPARE(findingRecord.value("reviewer").toObject().value("number"), QJsonValue("2"));
        QCOMPARE(findingRecord.value("findings").toArray().size(), 1);
        const auto metadata =
            projected.value("history").toArray().first().toObject().value("data").toObject();
        QCOMPARE(metadata, (QJsonObject{{"round", 1},
                                        {"content_round_counted", false},
                                        {"source_unavailable", true}}));
        const auto serialized = QJsonDocument(projected).toJson();
        QVERIFY(!serialized.contains("private command"));
        QVERIFY(!serialized.contains("private output"));
        QVERIFY(!serialized.contains("/private/"));
    }

    void findingsStayCompactAcrossTwoHundredSummaryTasks() {
        using namespace faifocode::daemon::teams;
        review_policy::Record record{.revision = QString(40, 'a'), .reviewer = "rev", .round = 1};
        for (int index = 0; index < 32; ++index)
            record.findings.append({.id = QStringLiteral("finding_%1").arg(index),
                                    .severity = "p2",
                                    .impact = "required_check",
                                    .scope = "task",
                                    .evidence = QString(64, 'e'),
                                    .closeWhen = "matrix_passes"});
        QVERIFY(review_policy::fromJson(review_policy::toJson(record)));
        QJsonArray tasks;
        for (int index = 0; index < 200; ++index)
            tasks.append(QJsonObject{{"id", QStringLiteral("T-%1").arg(index)},
                                     {"state", "in_progress"},
                                     {"title", QString(200, 't')},
                                     {"review_findings", review_policy::toJson(record)}});
        QJsonObject team{{"id", "7"}, {"tasks", tasks}};
        const auto summary = remote::summary(team, ids);
        QCOMPARE(summary.value("tasks").toArray().size(), 200);
        QVERIFY(QJsonDocument(summary).toJson(QJsonDocument::Compact).size() <
                remote::maximumResultBytes);
        const auto compact =
            summary.value("tasks").toArray().first().toObject().value("review_findings").toObject();
        QVERIFY(compact.value("summary_only").toBool());
        QCOMPARE(compact.value("finding_total"), QJsonValue(32));
        QVERIFY(!compact.contains("findings"));
        const auto full = remote::taskDetail(tasks.first().toObject(), team, ids)
                              .value("review_findings")
                              .toObject();
        QCOMPARE(full.value("findings").toArray().size(), 32);
        QVERIFY(!full.contains("summary_only"));
    }

    void unknownAuditRecordsAndUnrelatedHistoryCannotImplyClearFindings() {
        QJsonObject team{{"id", "7"}, {"members", QJsonArray{}}};
        QJsonObject local{
            {"id", "T-1"},
            {"review_findings", QJsonObject{{"version", 99}, {"private", "/private/payload"}}},
            {"head_commit", "/private/head"},
            {"round_limit", "2"},
            {"review_block", "/private/block"},
            {"history",
             QJsonArray{QJsonObject{{"kind", "note"},
                                    {"data", QJsonObject{{"round", 2},
                                                         {"content_round_counted", false},
                                                         {"output", "/private/output"}}}}}}};
        const auto projected = remote::taskDetail(local, team, ids);
        QVERIFY(projected.value("review_findings").toObject().value("legacy").toBool());
        QVERIFY(!projected.contains("head_commit"));
        QVERIFY(!projected.contains("round_limit"));
        QVERIFY(!projected.contains("review_block"));
        QVERIFY(!projected.value("history").toArray().first().toObject().contains("data"));
        QVERIFY(!QJsonDocument(projected).toJson().contains("/private/"));
        local.remove("review_findings");
        QVERIFY(!remote::taskDetail(local, team, ids).contains("review_findings"));
        QVERIFY(!remote::summary(team, ids).contains("last_routing_decision"));
    }

    // §6: each read answers with the fields of the contract's fixture, and no local path.
    void contentLanguageSurvivesPairedProjectionWithoutTranslatingContent() {
        Fixture fixture;
        QVERIFY(fixture.open());
        QJsonObject payload = createPayload(fixture);
        payload.insert("language", "vi");
        payload.insert("goal", "Giữ nguyên mục tiêu tiếng Việt");
        const QJsonObject made = phone(fixture, "team.create", payload);
        QVERIFY2(made.value("ok").toBool(), qPrintable(text(made)));
        const QJsonValue id = made.value("team").toObject().value("id");
        const qint64 originalRevision = revision(fixture, id.toString());
        for (const QString& language : {QString("vi"), QString("en"), QString("auto")}) {
            const QJsonObject changed =
                phone(fixture, "team.update",
                      {{"team_id", id},
                       {"language", language},
                       {"expected_revision", revision(fixture, id.toString())}});
            QVERIFY2(changed.value("ok").toBool(), qPrintable(text(changed)));
            const QJsonObject read = phone(fixture, "team.get", {{"team_id", id}});
            QCOMPARE(read.value("team").toObject().value("language").toString(), language);
            QCOMPARE(read.value("team").toObject().value("goal").toString(),
                     QString("Giữ nguyên mục tiêu tiếng Việt"));
        }
        QCOMPARE(
            phone(fixture, "team.update",
                  {{"team_id", id}, {"language", "vi"}, {"expected_revision", originalRevision}})
                .value("error_code")
                .toString(),
            QString("stale_team"));
        for (const QJsonValue& invalid : {QJsonValue("fr"), QJsonValue(""), QJsonValue(3)}) {
            const auto refused = phone(fixture, "team.update",
                                       {{"team_id", id},
                                        {"language", invalid},
                                        {"expected_revision", revision(fixture, id.toString())}});
            QCOMPARE(refused.value("error_code").toString(), QString("invalid_payload"));
        }
    }

    void sidebarPlacementIsAdditiveAndDoesNotReplaceExecutionIdentity() {
        QJsonObject team{{"id", "3"}, {"repository", "/synthetic/execution"}};
        auto row = remote::directoryEntry(team, ids);
        QCOMPARE(row.value("repository_id").toString(), QStringLiteral("repo:execution"));
        QVERIFY(!row.contains("sidebar_repository_id")); // legacy unknown
        team.insert("sidebar_repository", "");
        row = remote::directoryEntry(team, ids);
        QVERIFY(row.value("sidebar_repository_id").isString());
        QVERIFY(row.value("sidebar_repository_id").toString().isEmpty());
        QCOMPARE(row.value("repository_id").toString(), QStringLiteral("repo:execution"));
        team.insert("sidebar_repository", "/synthetic/origin");
        row = remote::directoryEntry(team, ids);
        QCOMPARE(row.value("sidebar_repository_id").toString(), QStringLiteral("repo:origin"));
        QCOMPARE(row.value("repository_id").toString(), QStringLiteral("repo:execution"));
        // The origin's folder is gone and the team's repository is there: phones group it there.
        QTemporaryDir directory;
        const QString moved = directory.filePath("moved");
        QVERIFY(QDir().mkpath(moved));
        team.insert("repository", moved);
        row = remote::directoryEntry(team, ids);
        QCOMPARE(row.value("sidebar_repository_id").toString(), QStringLiteral("repo:moved"));
        const remote::Ids resolved{.repository = ids.repository,
                                   .worktree = ids.worktree,
                                   .sidebarRepository = [](const QString& path) {
                                       return "shown:" + QFileInfo(path).fileName();
                                   }};
        row = remote::directoryEntry(team, resolved);
        QCOMPARE(row.value("sidebar_repository_id").toString(), QStringLiteral("shown:moved"));
        // The path that local clients read never reaches a paired device.
        auto local = team;
        local.insert("sidebar_repository_shown", moved);
        QCOMPARE(remote::directoryEntry(local, resolved), row);
        QCOMPARE(remote::summary(local, resolved), remote::summary(team, resolved));
        QVERIFY(!QJsonDocument(remote::summary(local, resolved)).toJson().contains("_shown"));
        QVERIFY(QDir().mkpath(directory.filePath("origin")));
        team.insert("sidebar_repository", directory.filePath("origin"));
        row = remote::directoryEntry(team, resolved);
        QCOMPARE(row.value("sidebar_repository_id").toString(), QStringLiteral("shown:origin"));
    }

    // The card names who gets the answer, as the coordinator sends it.
    void aQuestionAboutWorkInProgressGoesOnlyToItsOwner_data() {
        QTest::addColumn<QString>("kind");
        QTest::addColumn<QString>("state");
        QTest::addColumn<QString>("resumes");
        QTest::addColumn<QStringList>("expected");
        const QStringList owner{"dev"};
        const QStringList both{"lead", "dev"};
        QTest::newRow("in progress") << "question" << "in_progress" << "" << owner;
        QTest::newRow("blocked") << "question" << "blocked" << "in_progress" << owner;
        QTest::newRow("blocked in review") << "question" << "blocked" << "in_review" << both;
        QTest::newRow("ready") << "question" << "ready" << "" << both;
        QTest::newRow("raised by the engine") << "stalled" << "in_progress" << "" << both;
    }

    void aQuestionAboutWorkInProgressGoesOnlyToItsOwner() {
        QFETCH(QString, kind);
        QFETCH(QString, state);
        QFETCH(QString, resumes);
        QFETCH(QStringList, expected);
        const QJsonObject team{
            {"id", "1"},
            {"members", QJsonArray{QJsonObject{{"role", "leader"}, {"session_id", "lead"}},
                                   QJsonObject{{"role", "developer"}, {"session_id", "dev"}}}},
            {"tasks",
             QJsonArray{QJsonObject{
                 {"id", "T-1"}, {"state", state}, {"resume_state", resumes}, {"owner", "dev"}}}},
            {"decisions",
             QJsonArray{QJsonObject{
                 {"id", "D-1"}, {"kind", kind}, {"state", "open"}, {"task_id", "T-1"}}}}};
        QStringList delivered;
        const QJsonArray decisions = remote::decisions(team.value("decisions").toArray(), team);
        QCOMPARE(decisions.size(), 1);
        for (const QJsonValue& to : decisions.first().toObject().value("delivers_to").toArray())
            delivered.append(to.toObject().value("session_id").toString());
        QCOMPARE(delivered, expected);
    }

    void theReadModelHasTheContractsShape() {
        const QJsonObject fixtureJson = contract();
        QVERIFY(!fixtureJson.isEmpty());
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture);
        QVERIFY(!team.id.isEmpty());
        QVERIFY(fixture
                    .agents(team.leader, "agents.team_task_create",
                            {{"title", "Cart"}, {"lane", "web"}, {"criteria", QJsonArray{"Adds"}}})
                    .value("ok")
                    .toBool());
        QVERIFY(fixture
                    .agents(team.leader, "agents.team_decision_raise",
                            {{"question", "Start?"}, {"choices", QJsonArray{"Start", "Wait"}}})
                    .value("ok")
                    .toBool());

        const QJsonObject list = phone(fixture, "team.list", {});
        sameShape(list, fixtureJson.value("directory").toObject().value("result"), "directory");
        QCOMPARE(list.value("teams").toArray().first().toObject().value("repository_id"),
                 QJsonValue("repo:shop"));
        QCOMPARE(list.value("teams").toArray().first().toObject().value("sidebar_repository_id"),
                 QJsonValue("repo:shop"));

        const QJsonObject snapshot = phone(fixture, "team.get", {{"team_id", team.id}});
        // `refresh` came with teams.refresh/1; TeamRefreshRemoteTest holds its shape.
        QJsonObject withoutRefresh = snapshot;
        QVERIFY(!withoutRefresh.take("refresh").toObject().isEmpty());
        sameShape(withoutRefresh, fixtureJson.value("snapshot").toObject().value("result"),
                  "snapshot");
        const QJsonObject summary = snapshot.value("team").toObject();
        QCOMPARE(summary.value("turns_left").toInt(),
                 summary.value("turn_budget").toInt() - summary.value("automatic_turns").toInt());
        const QJsonObject decision = summary.value("decisions").toArray().first().toObject();
        QCOMPARE(decision.value("raised_by").toObject().value("role"), QJsonValue("leader"));
        QCOMPARE(decision.value("delivers_to").toArray().first().toObject().value("session_id"),
                 QJsonValue(team.leader));

        const QJsonObject detail =
            phone(fixture, "team.task.get", {{"team_id", team.id}, {"task_id", "T-1"}});
        sameShape(detail, fixtureJson.value("taskDetail").toObject().value("result"), "taskDetail");

        QJsonObject unchanged =
            phone(fixture, "team.get",
                  {{"team_id", team.id}, {"known_revision", summary.value("revision")}});
        QVERIFY(!unchanged.take("refresh").toObject().isEmpty());
        sameShape(unchanged, fixtureJson.value("unchanged").toObject().value("result"),
                  "unchanged");

        // The phone never receives a local path, nor a tag.
        for (const QJsonObject& answer : {list, snapshot, detail}) {
            const QByteArray bytes = QJsonDocument(answer).toJson(QJsonDocument::Compact);
            QVERIFY2(!bytes.contains(fixture.directory.path().toUtf8()), bytes.constData());
            QVERIFY(!bytes.contains("\"tags\""));
            QVERIFY(!bytes.contains("\"repository\""));
        }
    }

    // ADR 0134: intentional user completion reaches the phone with its new history
    // entry, in the contract's shape; an agent hash cannot fabricate completion.
    // ADR 0116: every member row carries the limit that applies now, and a change reaches a
    // phone that sends the revision it holds.
    void thePhoneReadsEachMembersContextLimit() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture);
        const auto limits = [](const QJsonArray& members) {
            QHash<QString, int> result;
            for (const auto& value : members)
                result.insert(value.toObject().value("role").toString(),
                              value.toObject().value("context_limit_tokens").toInt(-1));
            return result;
        };
        const auto read = [&](const qint64 known) {
            return phone(fixture, "team.get", {{"team_id", team.id}, {"known_revision", known}});
        };
        const auto members = [&](const QJsonObject& answer) {
            return limits(answer.value("team").toObject().value("members").toArray());
        };
        const auto listed = [&] {
            return limits(phone(fixture, "team.list", {})
                              .value("teams")
                              .toArray()
                              .first()
                              .toObject()
                              .value("members")
                              .toArray());
        };
        // The phone reads the team again only when its metadata changes.
        const auto announced = [&] {
            return fixture.host->teamMetadata().value(team.leader).value("revision").toInteger();
        };
        const QHash<QString, int> created{{"leader", 150000}, {"developer", 0}, {"reviewer", 0}};
        QCOMPARE(listed(), created);
        // The leader's first turn, which the team starts with its goal.
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(team.leader, "turn.completed"), 1, 10000);

        qint64 known = revision(fixture, team.id);
        QVERIFY(read(known).value("unchanged").toBool());
        const auto saved = local(fixture, "team.update",
                                 {{"team_id", team.id},
                                  {"reviewer_compact_tokens", 200000},
                                  {"context_reset_tokens", 300000}});
        QVERIFY2(saved.value("ok").toBool(), qPrintable(text(saved)));
        const QHash<QString, int> changed{
            {"leader", 150000}, {"developer", 300000}, {"reviewer", 200000}};
        QVERIFY(announced() > known);
        QCOMPARE(members(read(known)), changed);
        QCOMPARE(listed(), changed);

        // Under `never` a reviewer has a limit only while its context is that of a task.
        const auto setReset = [&](const char* rule) {
            const auto saved =
                local(fixture, "team.update", {{"team_id", team.id}, {"context_reset", rule}});
            QVERIFY2(saved.value("ok").toBool(), qPrintable(text(saved)));
        };
        // The reviewer's context is that of a plan review, which is no task: no limit.
        setReset("never");
        auto* coordinator = fixture.host->findChild<faifocode::daemon::teams::TeamCoordinator*>();
        QVERIFY(coordinator);
        coordinator->noteContextReset(team.reviewer, {.next = {.task = "planning/p-1"}});
        QCOMPARE(listed().value("reviewer"), 0);
        QVERIFY(
            fixture
                .agents(
                    team.leader, "agents.team_task_create",
                    {{"title", "Checkout"}, {"lane", "Web"}, {"criteria", QJsonArray{"Verified"}}})
                .value("ok")
                .toBool());
        QVERIFY(fixture
                    .agents(team.leader, "agents.team_task_assign",
                            {{"task_id", "T-1"}, {"owner", fixture.number(team.developer)}})
                    .value("ok")
                    .toBool());
        const auto worktree = [&] {
            return local(fixture, "team.task.get", {{"team_id", team.id}, {"task_id", "T-1"}})
                .value("task")
                .toObject()
                .value("worktree")
                .toString();
        };
        QTRY_VERIFY_WITH_TIMEOUT(!worktree().isEmpty(), 10000);
        QFile file(QDir(worktree()).filePath(QStringLiteral("checkout.txt")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("checked\n"), 8);
        file.close();
        git(worktree(), {"add", "checkout.txt"});
        git(worktree(), {"-c", "user.email=t@example.com", "-c", "user.name=T", "commit", "-qm",
                         "Checkout fix"});
        const QJsonObject met{{"index", 0}, {"met", true}};
        QVERIFY(
            fixture
                .agents(team.developer, "agents.team_task_update",
                        {{"task_id", "T-1"}, {"state", "in_progress"}, {"met", QJsonArray{met}}})
                .value("ok")
                .toBool());
        known = revision(fixture, team.id);
        QVERIFY(read(known).value("unchanged").toBool());
        QCOMPARE(listed().value("reviewer"), 0);
        const auto statuses = [&] {
            QHash<QString, QString> result;
            for (const auto& value : phone(fixture, "team.list", {})
                                         .value("teams")
                                         .toArray()
                                         .first()
                                         .toObject()
                                         .value("members")
                                         .toArray())
                result.insert(value.toObject().value("role").toString(),
                              value.toObject().value("status_task").toString());
            return result;
        };
        QTRY_COMPARE_WITH_TIMEOUT(statuses().value("developer"), QStringLiteral("T-1"), 10000);
        QVERIFY(fixture
                    .agents(team.developer, "agents.team_task_update",
                            {{"task_id", "T-1"}, {"state", "in_review"}})
                    .value("ok")
                    .toBool());
        const auto reviewing = [&] {
            const auto full = local(fixture, "team.get", {{"team_id", team.id}});
            for (const auto& value : full.value("team").toObject().value("members").toArray())
                if (value.toObject().value("session_id") == team.reviewer)
                    return value.toObject().value("unfinished_review_task").toString();
            return QString{};
        };
        // Taking the task under `never` gives the reviewer a limit (ADR 0139).
        QTRY_COMPARE_WITH_TIMEOUT(reviewing(), QStringLiteral("T-1"), 15000);
        QVERIFY(announced() > known);
        QCOMPARE(members(read(known)).value("reviewer"), 200000);
        QCOMPARE(listed().value("reviewer"), 200000);
        QTRY_COMPARE_WITH_TIMEOUT(statuses().value("developer"), QStringLiteral("T-1"), 10000);

        known = revision(fixture, team.id);
        const auto closed = local(fixture, "team.task.move",
                                  {{"team_id", team.id},
                                   {"task_id", "T-1"},
                                   {"state", "done"},
                                   {"user_override", true},
                                   {"note", "User intentionally retires this task"}});
        QVERIFY2(closed.value("ok").toBool(), qPrintable(text(closed)));
        QVERIFY(announced() > known);
        QCOMPARE(members(read(known)).value("reviewer"), 0);
        QCOMPARE(listed().value("reviewer"), 0);
        QTRY_COMPARE_WITH_TIMEOUT(statuses().value("developer"), QString(), 10000);
    }

    // ADR 0116: the same guarantee when a member's conversation moves to another provider.
    void aProviderSwitchReachesThePhoneAsANewLimit() {
        Fixture fixture;
        QVERIFY(fixture.open());
        // A Codex reviewer gives the team Full access, which Cursor needs to take over its reviews.
        const Team team = create(fixture, QStringLiteral("codex"));
        const auto limit = [&](const QJsonObject& answer) {
            for (const auto& value : answer.value("team").toObject().value("members").toArray())
                if (value.toObject().value("role") == QStringLiteral("reviewer"))
                    return value.toObject().value("context_limit_tokens").toInt(-1);
            return -1;
        };
        const auto saved = local(fixture, "team.update",
                                 {{"team_id", team.id}, {"reviewer_compact_tokens", 200000}});
        QVERIFY2(saved.value("ok").toBool(), qPrintable(text(saved)));
        QCOMPARE(limit(phone(fixture, "team.get", {{"team_id", team.id}})), 200000);

        // A provider that cannot compact, chosen in the reviewer's composer.
        qint64 context = 0;
        for (const auto& value : local(fixture, "session.list", {}).value("sessions").toArray())
            if (value.toObject().value("session_id") == team.reviewer)
                context = value.toObject().value("context_revision").toInteger();
        QVERIFY(context > 0);
        const auto announced = [&] {
            return fixture.host->teamMetadata().value(team.reviewer).value("revision").toInteger();
        };
        const qint64 known = revision(fixture, team.id);
        const auto switched =
            fixture.host->handleCommand(request("session.start_turn",
                                                {{"prompt", "Continue"},
                                                 {"expected_context_revision", context},
                                                 {"options", QJsonObject{{"provider", "cursor"}}}},
                                                team.reviewer, 1),
                                        "desktop-test");
        QVERIFY2(switched.value("ok").toBool(), qPrintable(text(switched)));
        QVERIFY(announced() > known);
        const QJsonObject answer =
            phone(fixture, "team.get", {{"team_id", team.id}, {"known_revision", known}});
        QVERIFY(!answer.value("unchanged").toBool());
        QCOMPARE(limit(answer), 0);
    }

    void aClosedTaskReachesThePhoneInItsHistory() {
        const QJsonObject fixtureJson = contract();
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture);
        QVERIFY(fixture
                    .agents(team.leader, "agents.team_task_create",
                            {{"title", "Cart"}, {"lane", "web"}})
                    .value("ok")
                    .toBool());
        const QJsonObject close{{"task_id", "T-1"},
                                {"evidence", "0123456789abcdef"},
                                {"note", "Merged together with the api change."}};
        for (const QString& member : {team.developer, team.reviewer})
            QCOMPARE(fixture.agents(member, "agents.team_task_close", close)
                         .value("error_code")
                         .toString(),
                     QStringLiteral("role_forbidden"));
        const QJsonObject closed = fixture.agents(team.leader, "agents.team_task_close", close);
        QCOMPARE(closed.value("error_code").toString(), QStringLiteral("review_required"));
        const auto userClosed = fixture.host->handleCommand(
            request("team.task.move", {{"team_id", team.id},
                                       {"task_id", "T-1"},
                                       {"state", "done"},
                                       {"user_override", true},
                                       {"note", "User intentionally retires this task"}}),
            "desktop-test");
        QVERIFY2(userClosed.value("ok").toBool(), qPrintable(agent_test::text(userClosed)));
        const QJsonObject detail =
            phone(fixture, "team.task.get", {{"team_id", team.id}, {"task_id", "T-1"}});
        sameShape(detail, fixtureJson.value("taskDetail").toObject().value("result"), "taskDetail");
        const QJsonObject task = detail.value("task").toObject();
        QCOMPARE(task.value("state").toString(), QStringLiteral("done"));
        bool found = false;
        for (const QJsonValue& value : task.value("history").toArray()) {
            const QJsonObject entry = value.toObject();
            found =
                found || (entry.value("kind").toString() == "user_completion_override" &&
                          entry.value("text").toString().contains("User intentionally retires") &&
                          entry.value("actor").toObject().value("role") == "user");
        }
        QVERIFY(found);
    }

    // §4: a refusal of the local rules reaches the phone with the same code, and a phone
    // sends only the fields the ADR lists.
    void aPhoneMeetsTheLocalRulesAndOnlyItsFields() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture);
        const qint64 seen = revision(fixture, team.id);
        const auto code = [&](const QString& type, const QJsonObject& payload) {
            return phone(fixture, type, payload).value("error_code").toString();
        };
        QCOMPARE(code("team.member.remove", {{"team_id", team.id},
                                             {"session_id", team.developer},
                                             {"expected_revision", seen}}),
                 QStringLiteral("last_developer"));
        QCOMPARE(
            code("team.member.join",
                 {{"team_id", team.id}, {"session_id", "missing"}, {"expected_revision", seen}}),
            QStringLiteral("session_not_found"));
        QCOMPARE(code("team.update",
                      {{"team_id", team.id}, {"name", "Other"}, {"expected_revision", seen}}),
                 QStringLiteral("invalid_payload"));
        QCOMPARE(code("team.update", {{"team_id", team.id}, {"paused", true}}),
                 QStringLiteral("invalid_payload"));
        // Revisions start at 1: a zero is a malformed change, not a stale one.
        QCOMPARE(
            code("team.update", {{"team_id", team.id}, {"paused", true}, {"expected_revision", 0}}),
            QStringLiteral("invalid_payload"));
        QCOMPARE(code("team.delete", {{"team_id", team.id}, {"expected_revision", seen}}),
                 QStringLiteral("confirmation_required"));
        QCOMPARE(code("team.task.handover", {{"team_id", team.id},
                                             {"task_id", "T-1"},
                                             {"owner", team.developer},
                                             {"reason", " "},
                                             {"expected_revision", seen}}),
                 QStringLiteral("invalid_payload"));
        QCOMPARE(code("team.decisions.answer_batch", {{"team_id", team.id}}),
                 QStringLiteral("unknown_operation"));
        QCOMPARE(code("team.task.create", {{"team_id", team.id}, {"title", "x"}}),
                 QStringLiteral("unknown_operation"));
        QCOMPARE(code("team.get", {{"team_id", "999"}}), QStringLiteral("team_not_found"));
        QCOMPARE(code("team.create",
                      [&] {
                          QJsonObject payload = createPayload(fixture);
                          payload.insert("shared_paths", QJsonArray{"docs"});
                          return payload;
                      }()),
                 QStringLiteral("invalid_payload"));

        QVERIFY(fixture
                    .agents(team.leader, "agents.team_decision_raise",
                            {{"question", "Go?"}, {"choices", QJsonArray{"Go", "Stop"}}})
                    .value("ok")
                    .toBool());
        const QJsonObject answerBase{{"team_id", team.id},
                                     {"decision_id", "D-1"},
                                     {"expected_revision", revision(fixture, team.id)}};
        QJsonObject both = answerBase;
        both.insert("choice", "Go");
        both.insert("text", "Go now");
        QCOMPARE(code("team.decision.answer", both), QStringLiteral("invalid_payload"));
        QJsonObject other = answerBase;
        other.insert("choice", "Maybe");
        QCOMPARE(code("team.decision.answer", other), QStringLiteral("invalid_payload"));
        QJsonObject go = answerBase;
        go.insert("choice", "Go");
        const QJsonObject answered = phone(fixture, "team.decision.answer", go);
        QVERIFY2(answered.value("ok").toBool(), qPrintable(text(answered)));
        // Answered again from the same view, the decision moved since; from the new one, it
        // is closed.
        QCOMPARE(code("team.decision.answer", go), QStringLiteral("stale_team"));
        go.insert("expected_revision", revision(fixture, team.id));
        QCOMPARE(code("team.decision.answer", go), QStringLiteral("decision_closed"));
    }

    // §4: a change is refused only when the part it acts on moved after the phone looked.
    void aChangeIsFencedOnItsOwnPart() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture);
        QVERIFY(fixture
                    .agents(team.leader, "agents.team_decision_raise",
                            {{"question", "Go?"}, {"choices", QJsonArray{"Go", "Stop"}}})
                    .value("ok")
                    .toBool());
        const qint64 seen = revision(fixture, team.id);
        // A task the leader creates moves the team, not the decision nor the settings.
        QVERIFY(fixture.agents(team.leader, "agents.team_task_create", {{"title", "Cart"}})
                    .value("ok")
                    .toBool());
        QVERIFY(revision(fixture, team.id) > seen);
        const QJsonObject paused =
            phone(fixture, "team.update",
                  {{"team_id", team.id}, {"paused", true}, {"expected_revision", seen}});
        QVERIFY2(paused.value("ok").toBool(), qPrintable(text(paused)));
        QVERIFY(paused.value("team").toObject().value("paused").toBool());
        // The settings moved since `seen`: a second change drawn from it is stale.
        const QJsonObject stale =
            phone(fixture, "team.update",
                  {{"team_id", team.id}, {"merge_policy", "user"}, {"expected_revision", seen}});
        QCOMPARE(stale.value("error_code").toString(), QStringLiteral("stale_team"));
        QCOMPARE(stale.value("team").toObject().value("revision").toInteger(),
                 revision(fixture, team.id));
        // The decision did not move.
        const QJsonObject answered = phone(fixture, "team.decision.answer",
                                           {{"team_id", team.id},
                                            {"decision_id", "D-1"},
                                            {"choice", "Stop"},
                                            {"expected_revision", seen}});
        QVERIFY2(answered.value("ok").toBool(), qPrintable(text(answered)));
        // A deletion depends on the members: one that left since refuses it.
        const qint64 beforeMembers = revision(fixture, team.id);
        const QJsonObject added = phone(fixture, "team.member.add",
                                        {{"team_id", team.id},
                                         {"name", "API"},
                                         {"paths", QJsonArray{"api"}},
                                         {"provider", "codex"},
                                         {"expected_revision", beforeMembers}});
        QVERIFY2(added.value("ok").toBool(), qPrintable(text(added)));
        QCOMPARE(phone(fixture, "team.delete",
                       {{"team_id", team.id},
                        {"confirmation", "DELETE"},
                        {"expected_revision", beforeMembers}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("stale_team"));
        // Local clients send no expected_revision and are not fenced.
        QVERIFY(local(fixture, "team.update", {{"team_id", team.id}, {"paused", false}})
                    .value("ok")
                    .toBool());
    }

    // §5: `full` needs the acknowledgement; a repeated delivery of team.create acts once.
    void creatingATeamNeedsTheAcknowledgementAndActsOnce() {
        Fixture fixture;
        QVERIFY(fixture.open());
        QJsonObject full = createPayload(fixture);
        full.insert("execution_policy", "full");
        QCOMPARE(phone(fixture, "team.create", full).value("error_code").toString(),
                 QStringLiteral("execution_policy_denied"));
        full.insert("risk_acknowledged", true);
        const QJsonObject first = phone(fixture, "team.create", full, "team-command-create");
        QVERIFY2(first.value("ok").toBool(), qPrintable(text(first)));
        QCOMPARE(first.value("team").toObject().value("execution_policy"), QJsonValue("full"));
        const int conversations =
            local(fixture, "session.list", {}).value("sessions").toArray().size();
        const QJsonObject again = phone(fixture, "team.create", full, "team-command-create");
        QCOMPARE(again, first);
        QCOMPARE(local(fixture, "session.list", {}).value("sessions").toArray().size(),
                 conversations);
        QCOMPARE(phone(fixture, "team.list", {}).value("teams_total").toInt(), 1);
    }

    // Git is read off the event loop, so a Store update can take hold before the command runs.
    void aChangeThatMeetsAnUpdateAfterGitWasReadRunsLater() {
        Fixture fixture;
        QVERIFY(fixture.open());
        QJsonObject message = request("team.create", createPayload(fixture));
        message.insert("message_id", "team-command-held");
        QJsonObject answer;
        fixture.host->remoteTeamCommand(message, ids,
                                        [&](const QJsonObject& result) { answer = result; });
        QVERIFY(answer.isEmpty());
        QVERIFY(fixture.host->holdForUpdate());
        QTRY_VERIFY_WITH_TIMEOUT(!answer.isEmpty(), 10000);
        QCOMPARE(answer.value("error_code").toString(), QStringLiteral("daemon_restarting"));
        fixture.host->releaseUpdateHold();
        // The refusal was not kept: the same command creates the team now.
        const QJsonObject later =
            phone(fixture, "team.create", createPayload(fixture), "team-command-held");
        QVERIFY2(later.value("ok").toBool(), qPrintable(text(later)));
    }

    // ADR 0114, open point 2: an older phone that sends no budget gets the global value; a
    // newer one sends its own and changes it on a running team. The global value is the
    // desktop's: a phone does not change it.
    void aPhoneCarriesTheTeamsBudget() {
        Fixture fixture;
        QVERIFY(fixture.open());
        QVERIFY(local(fixture, "team.settings.update", {{"turn_budget", 30}}).value("ok").toBool());
        const QJsonObject older = phone(fixture, "team.create", createPayload(fixture));
        QVERIFY2(older.value("ok").toBool(), qPrintable(text(older)));
        QCOMPARE(older.value("team").toObject().value("turn_budget").toInt(), 30);
        QCOMPARE(older.value("team").toObject().value("turns_left").toInt(),
                 30 - older.value("team").toObject().value("automatic_turns").toInt());
        QJsonObject own = createPayload(fixture);
        own.insert("name", "Own");
        own.insert("turn_budget", 300);
        QCOMPARE(phone(fixture, "team.create", own).value("error_code").toString(),
                 QStringLiteral("invalid_payload"));
        own.insert("turn_budget", 15);
        const QJsonObject newer = phone(fixture, "team.create", own);
        QVERIFY2(newer.value("ok").toBool(), qPrintable(text(newer)));
        QCOMPARE(newer.value("team").toObject().value("turn_budget").toInt(), 15);
        const QString id = older.value("team").toObject().value("id").toString();
        const QJsonObject changed = phone(
            fixture, "team.update",
            {{"team_id", id}, {"turn_budget", 50}, {"expected_revision", revision(fixture, id)}});
        QVERIFY2(changed.value("ok").toBool(), qPrintable(text(changed)));
        QCOMPARE(changed.value("team").toObject().value("turn_budget").toInt(), 50);
        QCOMPARE(phone(fixture, "team.settings.update", {{"turn_budget", 90}}).value("ok").toBool(),
                 false);
        // Nor through the kind that reads it: team.list takes no field.
        QCOMPARE(phone(fixture, "team.list", {{"turn_budget", 90}}).value("ok").toBool(), false);
        QCOMPARE(local(fixture, "team.settings.get", {})
                     .value("settings")
                     .toObject()
                     .value("turn_budget")
                     .toInt(),
                 30);
    }

    // ADR 0116: team.list carries the Mac's global budget and its bounds, as team.settings.get
    // answers them, so the phone's New team can say what an empty field means.
    void theDirectoryCarriesTheGlobalBudget() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const auto settings = [this, &fixture] {
            return phone(fixture, "team.list", {}).value("settings").toObject();
        };
        // How long updates are held for the leader is set on the Mac only.
        const auto global = [this, &fixture] {
            QJsonObject all = local(fixture, "team.settings.get", {}).value("settings").toObject();
            all.remove("leader_updates");
            all.remove("leader_updates_default");
            return all;
        };
        QCOMPARE(settings(), global());
        QCOMPARE(settings().value("turn_budget").toInt(), 40);
        QCOMPARE(settings().value("turn_budget_minimum").toInt(), 5);
        QCOMPARE(settings().value("turn_budget_maximum").toInt(), 200);
        QCOMPARE(settings().value("turn_budget_default").toInt(), 40);
        QVERIFY(local(fixture, "team.settings.update", {{"turn_budget", 70}}).value("ok").toBool());
        QCOMPARE(settings().value("turn_budget").toInt(), 70);
        QCOMPARE(settings(), global());
    }

    // A phone refuses a budget outside its bounds, and with it every team: without a limit it
    // reads the largest budget, all of it left, and the flag beside it.
    void aPhoneReadsNoLimitAsTheLargestBudget() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QJsonObject created = phone(fixture, "team.create", createPayload(fixture));
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        QVERIFY(!created.value("team").toObject().contains("turn_budget_unlimited"));
        const QString id = created.value("team").toObject().value("id").toString();
        QVERIFY(local(fixture, "team.update", {{"team_id", id}, {"turn_budget", 0}})
                    .value("ok")
                    .toBool());
        const QJsonObject team =
            phone(fixture, "team.get", {{"team_id", id}}).value("team").toObject();
        QCOMPARE(team.value("turn_budget").toInt(), 200);
        QCOMPARE(team.value("turns_left").toInt(), 200);
        QVERIFY(team.value("turn_budget_unlimited").toBool());

        QVERIFY(local(fixture, "team.settings.update", {{"turn_budget", 0}}).value("ok").toBool());
        const QJsonObject settings = phone(fixture, "team.list", {}).value("settings").toObject();
        QCOMPARE(settings.value("turn_budget").toInt(), 200);
        QVERIFY(settings.value("turn_budget_unlimited").toBool());
    }

    // The phone's contract takes one to five passes, so Unlimited reads as five on every path.
    void aPhoneReadsUnlimitedReviewPassesAsFive() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QJsonObject created = phone(fixture, "team.create", createPayload(fixture));
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString id = created.value("team").toObject().value("id").toString();
        const QJsonObject updated =
            local(fixture, "team.update", {{"team_id", id}, {"max_rounds", 0}});
        QVERIFY2(updated.value("ok").toBool(), qPrintable(text(updated)));
        const QJsonObject team =
            phone(fixture, "team.get", {{"team_id", id}}).value("team").toObject();
        QCOMPARE(team.value("max_rounds").toInt(), 5);
        QCOMPARE(remote::summary(updated.value("team").toObject(), {}).value("max_rounds").toInt(),
                 5);
    }

    // §3: each member carries {id, revision, role}; a member that leaves and a deleted team
    // lose it, and the change is announced.
    void theMetadataFollowsTheTeam() {
        Fixture fixture;
        QVERIFY(fixture.open());
        QSignalSpy changes(fixture.host.get(), &SessionHost::teamEvent);
        const Team team = create(fixture);
        QVERIFY(!changes.isEmpty());
        QHash<QString, QJsonObject> metadata = fixture.host->teamMetadata();
        QCOMPARE(metadata.size(), 3);
        QCOMPARE(metadata.value(team.developer).value("role"), QJsonValue("developer"));
        QCOMPARE(metadata.value(team.leader).value("id"), QJsonValue(team.id));
        const qint64 before = metadata.value(team.leader).value("revision").toInteger();
        const QJsonObject added = phone(fixture, "team.member.add",
                                        {{"team_id", team.id},
                                         {"name", "API"},
                                         {"paths", QJsonArray{"api"}},
                                         {"provider", "codex"},
                                         {"expected_revision", revision(fixture, team.id)}});
        QVERIFY2(added.value("ok").toBool(), qPrintable(text(added)));
        // T-10: a phone that still sends lane paths is answered; the paths are ignored.
        for (const auto& member : phone(fixture, "team.get", {{"team_id", team.id}})
                                      .value("team")
                                      .toObject()
                                      .value("members")
                                      .toArray())
            QVERIFY(!member.toObject().contains("paths"));
        metadata = fixture.host->teamMetadata();
        QCOMPARE(metadata.size(), 4);
        QVERIFY(metadata.value(team.leader).value("revision").toInteger() > before);
        const QJsonObject removed = phone(fixture, "team.member.remove",
                                          {{"team_id", team.id},
                                           {"session_id", team.developer},
                                           {"expected_revision", revision(fixture, team.id)}});
        QVERIFY2(removed.value("ok").toBool(), qPrintable(text(removed)));
        QVERIFY(!fixture.host->teamMetadata().contains(team.developer));
        changes.clear();
        // T-69: a phone's team.delete keeps its behavior; it cannot ask for the conversations.
        const qsizetype conversations =
            local(fixture, "session.list", {}).value("sessions").toArray().size();
        QCOMPARE(phone(fixture, "team.delete",
                       {{"team_id", team.id},
                        {"confirmation", "DELETE"},
                        {"delete_conversations", true},
                        {"expected_revision", revision(fixture, team.id)}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("invalid_payload"));
        QCOMPARE(phone(fixture, "team.delete",
                       {{"team_id", team.id},
                        {"confirmation", "DELETE"},
                        {"worktrees", QJsonArray{}},
                        {"expected_revision", revision(fixture, team.id)}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("invalid_payload"));
        const QJsonObject deleted = phone(fixture, "team.delete",
                                          {{"team_id", team.id},
                                           {"confirmation", "DELETE"},
                                           {"expected_revision", revision(fixture, team.id)}});
        QVERIFY2(deleted.value("ok").toBool(), qPrintable(text(deleted)));
        QVERIFY(fixture.host->teamMetadata().isEmpty());
        QCOMPARE(local(fixture, "session.list", {}).value("sessions").toArray().size(),
                 conversations);
        QVERIFY(!changes.isEmpty());
        QCOMPARE(phone(fixture, "team.list", {}).value("teams").toArray().size(), 0);
    }

    // T-18: a phone adds several developers in one change, as a local client does (T-4).
    void aPhoneAddsSeveralDevelopersAtOnce() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture);
        const auto developers = [&] {
            QStringList names;
            for (const QJsonValue& value : local(fixture, "team.get", {{"team_id", team.id}})
                                               .value("team")
                                               .toObject()
                                               .value("members")
                                               .toArray())
                if (value.toObject().value("role").toString() == "developer")
                    names.append(value.toObject().value("name").toString() + "/" +
                                 value.toObject().value("lane").toString());
            return names;
        };
        const QStringList before = developers();
        const qsizetype sessions = fixture.journal->sessions().size();
        const auto add = [&](const QJsonObject& extra) {
            QJsonObject payload{{"team_id", team.id},
                                {"provider", "codex"},
                                {"expected_revision", revision(fixture, team.id)}};
            for (auto it = extra.constBegin(); it != extra.constEnd(); ++it)
                payload.insert(it.key(), it.value());
            return phone(fixture, "team.member.add", payload);
        };
        const auto refused = [&](const QJsonObject& extra, const QString& code) {
            const QJsonObject reply = add(extra);
            QCOMPARE(reply.value("error_code").toString(), code);
            QCOMPARE(developers(), before);
            QCOMPARE(fixture.journal->sessions().size(), sessions);
        };
        const QJsonObject two{{"name", "Developer 2"}};
        // Developer 2 to Developer `last`.
        const auto named = [&](const int last) {
            QJsonArray rows{two};
            for (int number = 3; number <= last; ++number)
                rows.append(QJsonObject{{"name", QStringLiteral("Developer %1").arg(number)}});
            return rows;
        };
        // Shapes the contract does not allow are refused before the local path runs.
        refused({{"developers", QJsonArray{}}}, "invalid_payload");
        refused({{"developers", named(12)}}, "invalid_payload"); // eleven at once
        QCOMPARE(add({{"developers", named(12)}}).value("error_message").toString(),
                 QStringLiteral("Name one to ten developers to add."));
        refused({{"developers", two}}, "invalid_payload");
        refused({{"developers", QJsonArray{"Developer 2"}}}, "invalid_payload");
        refused({{"developers", QJsonArray{QJsonObject{{"lane", "Docs"}}}}}, "invalid_payload");
        refused({{"developers", QJsonArray{QJsonObject{{"name", 2}}}}}, "invalid_payload");
        refused({{"developers", QJsonArray{QJsonObject{{"name", "Developer 2"}, {"lane", 3}}}}},
                "invalid_payload");
        refused({{"developers", QJsonArray{QJsonObject{{"name", "Developer 2"}, {"role", "x"}}}}},
                "invalid_payload");
        refused({{"developers",
                  QJsonArray{QJsonObject{{"name", "Developer 2"}, {"lane", QString(121, 'x')}}}}},
                "invalid_payload");
        refused({{"developers", QJsonArray{two}}, {"name", "Developer 3"}}, "invalid_payload");
        refused({{"developers", QJsonArray{two}}, {"lane", "Docs"}}, "invalid_payload");
        refused({{"developers", QJsonArray{two}}, {"paths", QJsonArray{"docs"}}},
                "invalid_payload");
        refused({{"developers", QJsonArray{QJsonObject{{"name", QString(121, 'x')}}}}},
                "invalid_payload");
        // The checks of the local path: a name given twice, a lane the team has, no room.
        refused({{"developers", QJsonArray{two, two}}}, "invalid_payload");
        refused({{"developers", QJsonArray{QJsonObject{{"name", "Developer 2"}, {"lane", "Web"}}}}},
                "invalid_payload");
        // Ten at once is a shape the contract allows, but one developer leaves room for nine.
        refused({{"developers", named(11)}}, "team_full");

        const qint64 seen = revision(fixture, team.id);
        const QJsonObject added =
            add({{"developers",
                  QJsonArray{two, QJsonObject{{"name", "Developer 3"}, {"lane", "Docs"}}}}});
        QVERIFY2(added.value("ok").toBool(), qPrintable(text(added)));
        QVERIFY(added.value("team").isObject());
        const QStringList joined =
            before + QStringList{"Developer 2/Developer 2", "Developer 3/Docs"};
        QCOMPARE(developers(), joined);
        QCOMPARE(fixture.journal->sessions().size(), sessions + 2);
        // One change: the members moved by one revision.
        QCOMPARE(revision(fixture, team.id), seen + 1);
        // A single `name` still adds one.
        const QJsonObject single = add({{"name", "Developer 4"}});
        QVERIFY2(single.value("ok").toBool(), qPrintable(text(single)));
        QCOMPARE(developers().size(), before.size() + 3);
    }

    // T-18: a developer whose conversation cannot start leaves none of the others on the team.
    void aPhoneAddingDevelopersThatCannotStartLeavesNothing() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture);
        const qsizetype members = local(fixture, "team.get", {{"team_id", team.id}})
                                      .value("team")
                                      .toObject()
                                      .value("members")
                                      .toArray()
                                      .size();
        const qsizetype sessions = fixture.journal->sessions().size();
        // team.create answers before the new team's leader is briefed, and queuing and
        // delivering the brief each move the revision.
        QTRY_VERIFY([&] {
            const QJsonObject stored = fixture.journal->teamDocuments().value(0);
            return stored.value("leader_started").toBool() &&
                   stored.value("outbox").toArray().isEmpty();
        }());
        const qint64 seen = revision(fixture, team.id);
        // Windows does not delete a folder that is still in use, which the new team's checkout
        // can be for a moment. The path is taken once because repository() makes a missing checkout
        // again and QTRY_VERIFY evaluates its expression more than once.
        const QString checkout = repository(fixture);
        QTRY_VERIFY(QDir(checkout).removeRecursively());
        const QJsonObject reply =
            phone(fixture, "team.member.add",
                  {{"team_id", team.id},
                   {"provider", "codex"},
                   {"developers", QJsonArray{QJsonObject{{"name", "Developer 2"}},
                                             QJsonObject{{"name", "Developer 3"}}}},
                   {"expected_revision", seen}});
        QCOMPARE(reply.value("error_code").toString(), QStringLiteral("member_unavailable"));
        QVERIFY2(reply.value("error_message")
                     .toString()
                     .startsWith(QStringLiteral("No developer was added: Developer 2 could not "
                                                "start.")),
                 qPrintable(text(reply)));
        QCOMPARE(fixture.journal->sessions().size(), sessions);
        QCOMPARE(revision(fixture, team.id), seen);
        QCOMPARE(local(fixture, "team.get", {{"team_id", team.id}})
                     .value("team")
                     .toObject()
                     .value("members")
                     .toArray()
                     .size(),
                 members);
    }

    // T-69: a full team (its leader, ten developers and three reviewers) reaches the phone whole.
    // The last reviewer joins last, so a cap below fourteen members cut it off the phone's Home.
    void aFullTeamReachesThePhoneWithItsLastReviewer() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture);
        for (const QString& lane : QStringList{"api", "ios", "relay", "docs", "web", "android",
                                               "cli", "infra", "design"}) {
            const QJsonObject added = phone(fixture, "team.member.add",
                                            {{"team_id", team.id},
                                             {"name", lane},
                                             {"paths", QJsonArray{lane}},
                                             {"provider", "codex"},
                                             {"expected_revision", revision(fixture, team.id)}});
            QVERIFY2(added.value("ok").toBool(), qPrintable(text(added)));
        }
        for (int added = 0; added < 2; ++added) {
            const QJsonObject reviewer = phone(fixture, "team.member.add",
                                               {{"team_id", team.id},
                                                {"role", "reviewer"},
                                                {"provider", "claude"},
                                                {"expected_revision", revision(fixture, team.id)}});
            QVERIFY2(reviewer.value("ok").toBool(), qPrintable(text(reviewer)));
        }
        QCOMPARE(phone(fixture, "team.member.add",
                       {{"team_id", team.id},
                        {"role", "developer"},
                        {"name", "Extra developer"},
                        {"paths", QJsonArray{"extra"}},
                        {"provider", "codex"},
                        {"expected_revision", revision(fixture, team.id)}})
                     .value("error_code")
                     .toString(),
                 QString("team_full"));

        const auto members = [](const QJsonObject& team) {
            QStringList roles;
            for (const QJsonValue& member : team.value("members").toArray())
                roles.append(member.toObject().value("role").toString());
            return roles;
        };
        // The leader, the developers in the order they joined, then the reviewers.
        QStringList full{"leader"};
        for (int developer = 0; developer < 10; ++developer)
            full.append("developer");
        full << "reviewer" << "reviewer" << "reviewer";
        const QJsonObject list = phone(fixture, "team.list", {});
        const QJsonObject entry = list.value("teams").toArray().first().toObject();
        QCOMPARE(members(entry), full);
        const QJsonObject snapshot =
            phone(fixture, "team.get", {{"team_id", team.id}}).value("team").toObject();
        QCOMPARE(members(snapshot), full);
        QCOMPARE(snapshot.value("members").toArray().size(), remote::maximumMembers);
        // The member who joined last is the third reviewer, a Claude conversation of its own.
        const QJsonObject last = snapshot.value("members").toArray().last().toObject();
        QVERIFY(!last.value("session_id").toString().isEmpty());
        QVERIFY(last.value("session_id").toString() != team.reviewer);
    }

    // §6: a result stays within 384 KiB; answered decisions, then Updates, then done tasks go.
    void aResultIsShedInOrderOrRefused() {
        const QString big(4000, QLatin1Char('x'));
        QJsonArray decisions;
        for (int index = 0; index < 40; ++index)
            decisions.append(
                QJsonObject{{"state", index == 0 ? "open" : "answered"}, {"context", big}});
        QJsonArray updates;
        for (int index = 0; index < 40; ++index)
            updates.append(QJsonObject{{"text", big}});
        QJsonArray tasks;
        for (int index = 0; index < 60; ++index)
            tasks.append(QJsonObject{{"state", index < 2 ? "todo" : "done"}, {"title", big}});
        QJsonObject result{{"ok", true},
                           {"team", QJsonObject{{"decisions", decisions}, {"tasks", tasks}}},
                           {"updates", updates}};
        auto shed = remote::bounded(result);
        QVERIFY(shed);
        QCOMPARE(QJsonDocument(*shed).toJson(QJsonDocument::Compact).size() <=
                     remote::maximumResultBytes,
                 true);
        const QJsonObject team = shed->value("team").toObject();
        QVERIFY(team.value("decisions_truncated").toBool());
        QCOMPARE(team.value("decisions").toArray().size(), 1);
        QVERIFY(shed->value("updates_truncated").toBool());

        // Even shed, the open parts do not fit.
        QJsonArray open;
        for (int index = 0; index < 200; ++index)
            open.append(QJsonObject{{"state", "todo"}, {"title", big}});
        result.insert("team", QJsonObject{{"tasks", open}});
        QVERIFY(!remote::bounded(result));
        QVERIFY(remote::pullRequestNumber("https://example.invalid/pull/71") == 71);
        QVERIFY(!remote::pullRequestNumber("draft"));
    }

    // T-8: the directory says what each member does now and how many work, so Home shows a
    // working team without its page. The fields are additive; an older phone ignores them.
    void theDirectoryShowsWhatEachMemberDoes() {
        const QJsonObject team{
            {"id", "3"},
            {"repository", "/synthetic/execution"},
            {"members",
             QJsonArray{QJsonObject{{"session_id", "lead"},
                                    {"number", "1"},
                                    {"role", "leader"},
                                    {"idle", false},
                                    {"current_task", ""}},
                        QJsonObject{{"session_id", "dev1"},
                                    {"number", "2"},
                                    {"role", "developer"},
                                    {"idle", true},
                                    {"current_task", "T-1"}},
                        QJsonObject{{"session_id", "dev2"},
                                    {"number", "3"},
                                    {"role", "developer"},
                                    {"idle", false},
                                    {"current_task", "T-2"}},
                        QJsonObject{{"session_id", "dev3"},
                                    {"number", "4"},
                                    {"role", "developer"},
                                    {"idle", true},
                                    {"current_task", ""}},
                        // A member the host no longer knows has no idle flag: it is not working.
                        QJsonObject{{"session_id", "rev"}, {"number", "5"}, {"role", "reviewer"}}}},
            {"tasks",
             QJsonArray{QJsonObject{{"id", "T-1"}, {"owner", "dev1"}, {"state", "in_progress"}},
                        QJsonObject{{"id", "T-3"}, {"owner", "dev1"}, {"state", "blocked"}},
                        QJsonObject{{"id", "T-2"}, {"owner", "dev2"}, {"state", "in_progress"}},
                        QJsonObject{{"id", "T-4"}, {"owner", "dev3"}, {"state", "in_review"}}}}};
        const QJsonObject row = remote::directoryEntry(team, ids);
        const QJsonArray members = row.value("members").toArray();
        QCOMPARE(members.size(), 5);
        const auto at = [&](const int index, const char* key) {
            return members.at(index).toObject().value(key).toString();
        };
        QCOMPARE(at(0, "state"), QStringLiteral("working"));
        QCOMPARE(at(0, "task"), QString());
        QCOMPARE(at(1, "state"), QStringLiteral("blocked"));
        QCOMPARE(at(1, "task"), QStringLiteral("T-1"));
        QCOMPARE(at(2, "state"), QStringLiteral("working"));
        QCOMPARE(at(2, "task"), QStringLiteral("T-2"));
        QCOMPARE(at(3, "state"), QStringLiteral("waiting_for_review"));
        QCOMPARE(at(4, "state"), QStringLiteral("idle"));
        QCOMPARE(row.value("working").toInt(), 2);
        // The summary's members carry their own state; it has no count of its own.
        QVERIFY(!remote::summary(team, ids).contains("working"));
    }

    // status_task names the task each member's state speaks about; task, now and state keep
    // their meaning.
    void statusTaskSpeaksForTheMembersState() {
        const auto one = [](const QString& session, const QString& role, const bool idle,
                            const QString& current = {}) {
            return QJsonObject{
                {"session_id", session}, {"role", role}, {"idle", idle}, {"current_task", current}};
        };
        const auto owned = [](const QString& id, const QString& owner, const QString& state) {
            return QJsonObject{{"id", id}, {"owner", owner}, {"state", state}, {"title", id}};
        };
        const auto slot = [](const QString& reviewer, const QString& reviewing,
                             const QJsonArray& queue) {
            return QJsonObject{{"reviewer", reviewer}, {"reviewing", reviewing}, {"queue", queue}};
        };
        const QJsonObject team{
            {"members", QJsonArray{one("session-leader", "leader", true),
                                   one("session-dev-1", "developer", false, "T-3"),
                                   one("session-dev-2", "developer", true),
                                   one("session-dev-3", "developer", true),
                                   one("session-dev-4", "developer", true),
                                   one("session-reviewer-1", "reviewer", false),
                                   one("session-reviewer-2", "reviewer", false),
                                   one("session-reviewer-3", "reviewer", true)}},
            {"tasks",
             // A blocked task wins over one in review, as in `state`.
             QJsonArray{owned("T-3", "session-dev-1", "in_progress"),
                        owned("T-4", "session-dev-2", "in_review"),
                        owned("T-7", "session-dev-3", "in_review"),
                        owned("T-5", "session-dev-3", "blocked"),
                        owned("T-9", "session-dev-4", "done")}},
            {"reviews", QJsonArray{slot("session-reviewer-1", "T-4", {"T-8"}),
                                   slot("session-reviewer-2", "T-7", {}),
                                   slot("session-reviewer-3", "", {"T-8"})}}};
        const QJsonArray expected =
            contract().value("memberStatusTask").toObject().value("members").toArray();
        QCOMPARE(expected.size(), 8);
        const QJsonArray listed = remote::directoryEntry(team, ids).value("members").toArray();
        const QJsonArray read = remote::summary(team, ids).value("members").toArray();
        QCOMPARE(listed.size(), expected.size());
        QCOMPARE(read.size(), expected.size());
        for (qsizetype index = 0; index < expected.size(); ++index) {
            const QJsonObject want = expected.at(index).toObject();
            const QJsonObject row = listed.at(index).toObject();
            for (const auto* key : {"session_id", "role", "state", "task", "status_task"})
                QCOMPARE(row.value(key), want.value(key));
            const QJsonObject member = read.at(index).toObject();
            for (const auto* key : {"session_id", "role", "state", "status_task"})
                QCOMPARE(member.value(key), want.value(key));
            QCOMPARE(member.value("now").toObject().value("task_id").toString(),
                     want.value("task").toString());
        }
        // A turn that runs with no task in progress speaks about none, blocked or not.
        auto running = team;
        running.insert("members", QJsonArray{one("session-dev-3", "developer", false)});
        const QJsonObject busy =
            remote::directoryEntry(running, ids).value("members").toArray().first().toObject();
        QCOMPARE(busy.value("state").toString(), QStringLiteral("working"));
        QCOMPARE(busy.value("status_task").toString(), QString());
        // The leader's own task is no status of the leader.
        auto leading = team;
        leading.insert("members", QJsonArray{one("session-leader", "leader", true, "T-1")});
        leading.insert("tasks", QJsonArray{owned("T-1", "session-leader", "blocked")});
        const QJsonObject lead =
            remote::directoryEntry(leading, ids).value("members").toArray().first().toObject();
        QCOMPARE(lead.value("state").toString(), QStringLiteral("blocked"));
        QCOMPARE(lead.value("status_task").toString(), QString());
    }

    // T-8: a member's turn that starts or ends changes the team's activity in the sealed
    // metadata, which the heartbeat after a turn's start and end already carries; the
    // revision a phone's command is fenced on does not move for it.
    void aMembersTurnChangesTheTeamsActivity() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture);
        QVERIFY(!team.id.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(team.leader, "turn.completed") >= 1, 8000);
        const auto activity = [&] {
            return fixture.host->teamMetadata().value(team.developer).value("activity").toInteger();
        };
        const qint64 before = activity();
        QVERIFY(before >= 2); // the leader's first turn started and ended
        QCOMPARE(fixture.host->teamMetadata().value(team.leader).value("activity").toInteger(),
                 before);
        const int turns = fixture.count(team.developer, "turn.completed");
        QVERIFY(fixture
                    .agents(team.leader, "agents.send",
                            {{"to", fixture.number(team.developer)}, {"text", "Status?"}})
                    .value("ok")
                    .toBool());
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(team.developer, "turn.completed") > turns, 8000);
        QTRY_VERIFY_WITH_TIMEOUT(activity() >= before + 2, 5000);
        // The directory reads each member's state from the team's tasks.
        const QJsonObject list = phone(fixture, "team.list", {});
        const QJsonObject entry = list.value("teams").toArray().first().toObject();
        QVERIFY(entry.value("working").isDouble());
        for (const QJsonValue& value : entry.value("members").toArray()) {
            QVERIFY(value.toObject().value("state").isString());
            QVERIFY(value.toObject().value("task").isString());
        }
    }

    // B.3: the phone owner updates, closes, adds/removes steps, and decides open findings.
    void ownerControlsUpdateStepCloseAndReviewThroughRemote() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const Team team = create(fixture, QStringLiteral("codex"));
        QVERIFY(!team.id.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(team.leader, "turn.completed") >= 1, 8000);
        QVERIFY(phone(fixture, "team.update",
                      {{"team_id", team.id},
                       {"paused", true},
                       {"expected_revision", revision(fixture, team.id)}})
                    .value("ok")
                    .toBool());

        QVERIFY(
            fixture
                .agents(team.leader, "agents.team_task_create",
                        {{"title", "Cart"}, {"lane", "Web"}, {"criteria", QJsonArray{"Adds item"}}})
                .value("ok")
                .toBool());
        const auto taskDetail = [&](const QString& taskId) {
            return phone(fixture, "team.task.get", {{"team_id", team.id}, {"task_id", taskId}})
                .value("task")
                .toObject();
        };

        // 1. team.task.update: validation, mutation, stale_team fence, and idempotency.
        QCOMPARE(phone(fixture, "team.task.update",
                       {{"team_id", team.id},
                        {"task_id", "T-1"},
                        {"expected_revision", revision(fixture, team.id)}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("invalid_payload"));
        QCOMPARE(phone(fixture, "team.task.update",
                       {{"team_id", team.id},
                        {"task_id", "T-1"},
                        {"met", QJsonArray{QJsonObject{{"index", -1}, {"met", true}}}},
                        {"expected_revision", revision(fixture, team.id)}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("invalid_payload"));

        const qint64 beforeUpdate = taskDetail("T-1").value("changed_revision").toInteger();
        const QJsonObject updated =
            phone(fixture, "team.task.update",
                  {{"team_id", team.id},
                   {"task_id", "T-1"},
                   {"title", "Cart v2"},
                   {"description", "Updated remotely"},
                   {"lane", "Checkout"},
                   {"note", "Renamed by owner"},
                   {"met", QJsonArray{QJsonObject{{"index", 0}, {"met", true}}}},
                   {"expected_revision", beforeUpdate}},
                  QStringLiteral("owner-update-1"));
        QVERIFY2(updated.value("ok").toBool(), qPrintable(text(updated)));
        QCOMPARE(taskDetail("T-1").value("title").toString(), QStringLiteral("Cart v2"));
        QCOMPARE(taskDetail("T-1").value("lane").toString(), QStringLiteral("Checkout"));
        QVERIFY(
            taskDetail("T-1").value("criteria").toArray().first().toObject().value("met").toBool());
        // Idempotent redelivery with the same message_id keeps the first ok result.
        QVERIFY(phone(fixture, "team.task.update",
                      {{"team_id", team.id},
                       {"task_id", "T-1"},
                       {"title", "Cart v2"},
                       {"expected_revision", beforeUpdate}},
                      QStringLiteral("owner-update-1"))
                    .value("ok")
                    .toBool());
        // A new command drawn from the old task revision is stale.
        QCOMPARE(phone(fixture, "team.task.update",
                       {{"team_id", team.id},
                        {"task_id", "T-1"},
                        {"title", "Cart stale"},
                        {"expected_revision", beforeUpdate}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("stale_team"));

        // 2. team.task.step.add and team.task.step.remove.
        QCOMPARE(
            phone(fixture, "team.task.step.add",
                  {{"team_id", team.id},
                   {"task_id", "T-1"},
                   {"step", QJsonObject{{"title", "Empty criteria"}, {"criteria", QJsonArray{}}}},
                   {"expected_revision", taskDetail("T-1").value("changed_revision")}})
                .value("error_code")
                .toString(),
            QStringLiteral("invalid_payload"));
        const QJsonObject addedStep =
            phone(fixture, "team.task.step.add",
                  {{"team_id", team.id},
                   {"task_id", "T-1"},
                   {"step", QJsonObject{{"title", "Verify build"},
                                        {"kind", "verify"},
                                        {"criteria", QJsonArray{"Matrix passes"}}}},
                   {"expected_revision", taskDetail("T-1").value("changed_revision")}});
        QVERIFY2(addedStep.value("ok").toBool(), qPrintable(text(addedStep)));
        QCOMPARE(taskDetail("T-1").value("steps").toArray().size(), 2);

        QCOMPARE(phone(fixture, "team.task.step.remove",
                       {{"team_id", team.id},
                        {"task_id", "T-1"},
                        {"step", -1},
                        {"expected_revision", taskDetail("T-1").value("changed_revision")}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("invalid_payload"));
        const qint64 revBeforeRemove = taskDetail("T-1").value("changed_revision").toInteger();
        const QJsonObject removedStep = phone(fixture, "team.task.step.remove",
                                              {{"team_id", team.id},
                                               {"task_id", "T-1"},
                                               {"step", 1},
                                               {"expected_revision", revBeforeRemove}});
        QVERIFY2(removedStep.value("ok").toBool(), qPrintable(text(removedStep)));
        QCOMPARE(taskDetail("T-1").value("steps").toArray().size(), 1);
        QCOMPARE(phone(fixture, "team.task.step.remove",
                       {{"team_id", team.id},
                        {"task_id", "T-1"},
                        {"step", 0},
                        {"expected_revision", taskDetail("T-1").value("changed_revision")}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("invalid_payload"));

        // 3. team.review.decide: prepare reviewed task T-2 with structured finding f1.
        QVERIFY(
            fixture
                .agents(
                    team.leader, "agents.team_task_create",
                    {{"title", "Checkout"}, {"lane", "Web"}, {"criteria", QJsonArray{"Verified"}}})
                .value("ok")
                .toBool());
        QVERIFY(fixture
                    .agents(team.leader, "agents.team_task_assign",
                            {{"task_id", "T-2"}, {"owner", fixture.number(team.developer)}})
                    .value("ok")
                    .toBool());
        QVERIFY(phone(fixture, "team.decision.answer",
                      {{"team_id", team.id},
                       {"decision_id", "D-1"},
                       {"choice", "Start"},
                       {"expected_revision", revision(fixture, team.id)}})
                    .value("ok")
                    .toBool());
        QTRY_VERIFY_WITH_TIMEOUT(
            !local(fixture, "team.task.get", {{"team_id", team.id}, {"task_id", "T-2"}})
                 .value("task")
                 .toObject()
                 .value("worktree")
                 .toString()
                 .isEmpty(),
            10000);
        const QString wt2 =
            local(fixture, "team.task.get", {{"team_id", team.id}, {"task_id", "T-2"}})
                .value("task")
                .toObject()
                .value("worktree")
                .toString();
        QVERIFY(!wt2.isEmpty());
        QVERIFY(fixture
                    .agents(team.developer, "agents.team_task_update",
                            {{"task_id", "T-2"},
                             {"state", "in_progress"},
                             {"met", QJsonArray{QJsonObject{{"index", 0}, {"met", true}}}}})
                    .value("ok")
                    .toBool());
        QFile changed(QDir(wt2).filePath(QStringLiteral("checkout.txt")));
        QVERIFY(changed.open(QIODevice::WriteOnly));
        QCOMPARE(changed.write("checked\n"), 8);
        changed.close();
        git(wt2, {"add", "checkout.txt"});
        git(wt2, {"-c", "user.email=t@example.com", "-c", "user.name=T", "commit", "-qm",
                  "Checkout fix"});
        QProcess revParse;
        revParse.setWorkingDirectory(wt2);
        revParse.start(QStringLiteral("git"),
                       {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
        QVERIFY(revParse.waitForFinished(10000));
        const QString reviewedHead = QString::fromUtf8(revParse.readAllStandardOutput()).trimmed();
        QCOMPARE(reviewedHead.size(), 40);

        const QJsonObject finding{{"id", "f1"},
                                  {"severity", "p1"},
                                  {"impact", "behavior"},
                                  {"scope", "task"},
                                  {"evidence", QString(64, 'e')},
                                  {"close_when", "owner_accepts"},
                                  {"mandatory_rule", false}};
        const QByteArray reviewReply =
            "```faifocode-findings-v1\n" +
            QJsonDocument(QJsonObject{{"version", 1}, {"findings", QJsonArray{finding}}})
                .toJson(QJsonDocument::Compact) +
            "\n```\nVerdict: findings";
        QFile replyFile(fixture.codexLog + QStringLiteral(".reply"));
        QVERIFY(replyFile.open(QIODevice::WriteOnly));
        QCOMPARE(replyFile.write(reviewReply), reviewReply.size());
        replyFile.close();

        QVERIFY(fixture
                    .agents(team.developer, "agents.team_task_update",
                            {{"task_id", "T-2"}, {"state", "in_review"}})
                    .value("ok")
                    .toBool());
        QVERIFY(phone(fixture, "team.update",
                      {{"team_id", team.id},
                       {"paused", false},
                       {"expected_revision", revision(fixture, team.id)}})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(taskDetail("T-2").value("state").toString(),
                                  QStringLiteral("in_progress"), 15000);
        QVERIFY(phone(fixture, "team.update",
                      {{"team_id", team.id},
                       {"paused", true},
                       {"expected_revision", revision(fixture, team.id)}})
                    .value("ok")
                    .toBool());
        QVERIFY(
            !taskDetail("T-2").value("review_findings").toObject().value("legacy").toBool(true));

        QCOMPARE(phone(fixture, "team.review.decide",
                       {{"team_id", team.id},
                        {"task_id", "T-2"},
                        {"action", "resolve_findings"},
                        {"findings", QJsonArray{QJsonObject{{"id", "f1"}, {"status", "accepted"}}}},
                        {"note", "Trying leader receipt route"},
                        {"expected_revision", taskDetail("T-2").value("changed_revision")}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("role_forbidden"));
        QCOMPARE(phone(fixture, "team.review.decide",
                       {{"team_id", team.id},
                        {"task_id", "T-2"},
                        {"findings", QJsonArray{QJsonObject{{"id", "f1"}, {"status", "accepted"}}}},
                        {"note", " "},
                        {"expected_revision", taskDetail("T-2").value("changed_revision")}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("invalid_payload"));
        const QJsonObject decided =
            phone(fixture, "team.review.decide",
                  {{"team_id", team.id},
                   {"task_id", "T-2"},
                   {"findings", QJsonArray{QJsonObject{{"id", "f1"}, {"status", "accepted"}}}},
                   {"note", "Owner accepts p1 finding for follow-up"},
                   {"expected_revision", taskDetail("T-2").value("changed_revision")}});
        QVERIFY2(decided.value("ok").toBool(), qPrintable(text(decided)));
        QCOMPARE(taskDetail("T-2").value("state").toString(), QStringLiteral("ready"));

        // 4. team.task.close: requires note, fences stale revision, closes task cleanly.
        QCOMPARE(phone(fixture, "team.task.close",
                       {{"team_id", team.id},
                        {"task_id", "T-1"},
                        {"note", ""},
                        {"expected_revision", taskDetail("T-1").value("changed_revision")}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("invalid_payload"));
        const QJsonObject closed =
            phone(fixture, "team.task.close",
                  {{"team_id", team.id},
                   {"task_id", "T-1"},
                   {"note", "Owner closes T-1 after checks"},
                   {"expected_revision", taskDetail("T-1").value("changed_revision")}});
        QVERIFY2(closed.value("ok").toBool(), qPrintable(text(closed)));
        const QJsonObject detailClosed = taskDetail("T-1");
        QCOMPARE(detailClosed.value("state").toString(), QStringLiteral("done"));
        QCOMPARE(phone(fixture, "team.task.close",
                       {{"team_id", team.id},
                        {"task_id", "T-1"},
                        {"note", "Already closed"},
                        {"expected_revision", detailClosed.value("changed_revision")}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("invalid_transition"));
    }
};

QTEST_GUILESS_MAIN(TeamRemoteTest)
#include "TeamRemoteTest.moc"
