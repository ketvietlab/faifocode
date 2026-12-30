// ADR 0114: the teams/1 protocol and the member scaffold, against a SessionHost with the
// scripted fake providers. No real provider is started and no turn runs.
#include "AgentTestFixture.h"
#include "agents/AgentMcpServer.h"
#include "runtime/TeamGit.h"
#include "runtime/TeamSddSnapshot.h"
#include "teams/Team.h"
#include "teams/TeamCompletionPolicy.h"
#include "teams/TeamContextReset.h"
#include "teams/TeamPlanningView.h"
#include "teams/TeamSddConvergence.h"
#include "teams/TeamSteps.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSet>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <memory>

using namespace agent_test;

namespace {

QJsonObject plan(const QString& reviewerProvider = QStringLiteral("claude"), int developers = 2) {
    return {{"leader", QJsonObject{{"provider", "claude"}, {"model", "opus"}, {"effort", "high"}}},
            {"developers", QJsonObject{{"count", developers},
                                       {"provider", "codex"},
                                       {"model", "gpt-5"},
                                       {"effort", "medium"},
                                       {"members", QJsonArray{QJsonObject{{"lane", "Web"}},
                                                              QJsonObject{{"lane", "Api"}}}}}},
            {"reviewer", QJsonObject{{"provider", reviewerProvider}, {"model", "sonnet"}}}};
}

// Puts a `git` that fails first on PATH while it lives; with a log, each call adds a line
// with its arguments.
struct FailingGit final {
    QByteArray path = qgetenv("PATH");
    bool installed = false;

    FailingGit(const QString& directory, const QString& log) {
        QFile script(directory + QStringLiteral("/git"));
        if (!QDir().mkpath(directory) || !script.open(QIODevice::WriteOnly))
            return;
        script.write("#!/bin/sh\n");
        if (!log.isEmpty())
            script.write("printf '%s\\n' \"$*\" >> '" + log.toUtf8() + "'\n");
        script.write("exit 1\n");
        script.close();
        installed = script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        qputenv("PATH", directory.toUtf8() + ':' + path);
    }
    ~FailingGit() { qputenv("PATH", path); }
    FailingGit(const FailingGit&) = delete;
    FailingGit& operator=(const FailingGit&) = delete;
};

} // namespace

class TeamProtocolTest final : public QObject {
    Q_OBJECT

  private:
    QJsonObject command(Fixture& fixture, const QString& type, const QJsonObject& payload,
                        const QString& client = QStringLiteral("desktop-test")) {
        return fixture.host->handleCommand(request(type, payload), client);
    }

    QJsonObject create(Fixture& fixture, const QJsonObject& teamPlan = plan()) {
        return command(fixture, "team.create",
                       {{"repository", fixture.directory.path()},
                        {"name", "Checkout"},
                        {"goal", "Ship the checkout"},
                        {"integration_branch", "integration"},
                        {"merge_policy", "leader"},
                        {"plan", teamPlan}});
    }

    int sessions(Fixture& fixture) {
        return command(fixture, "session.list", {}).value("sessions").toArray().size();
    }

  private slots:
    void planningRecoveryIsLocalAndRefusesUnverifiedRounds() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const auto created = create(fixture);
        QVERIFY(created.value("ok").toBool());
        const QJsonObject payload{{"team_id", created.value("team")["id"]},
                                  {"round", 1},
                                  {"pull_request", "https://github.com/example/shop/pull/42"}};
        const auto preview = [&](const QJsonObject& input, const QString& client) {
            QJsonObject reply;
            fixture.host->handleCommandDeferred(request("team.planning.sdd.recover.preview", input),
                                                client,
                                                [&](const QJsonObject& info) { reply = info; });
            return reply;
        };
        QCOMPARE(preview(payload, "cloud-control-v2").value("error_code"), QJsonValue("forbidden"));
        QCOMPARE(preview(payload, "desktop-test").value("error_code"),
                 QJsonValue("round_not_recoverable"));
        auto invalid = payload;
        invalid.insert("pull_request", "https://github.com/example/shop/pull/42?head=fake");
        QCOMPARE(preview(invalid, "desktop-test").value("error_code"),
                 QJsonValue("invalid_payload"));
    }

    // A branch name reaches git: one git would read as an option, or would not accept, is
    // refused, and a team that has an integration branch changes it rather than drops it.
    void aBranchGitWouldNotAcceptIsRefused() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const auto createWith = [&](const QString& branch) {
            return command(fixture, "team.create",
                           {{"repository", fixture.directory.path()},
                            {"name", "Checkout"},
                            {"integration_branch", branch},
                            {"merge_policy", "leader"},
                            {"plan", plan()}});
        };
        for (const QString& bad : {"-x", "--upload-pack=touch /tmp/x", "team..x", "a b",
                                   "refs/heads/.hidden", "x.lock", "@", "x@{1}"})
            QCOMPARE(createWith(bad).value("error_code").toString(),
                     QStringLiteral("invalid_payload"));
        QCOMPARE(sessions(fixture), 0);
        const QJsonObject made = createWith("release/2026.11");
        QVERIFY2(made.value("ok").toBool(), qPrintable(made.value("error_message").toString()));
        const QJsonValue id = made.value("team").toObject().value("id");
        QCOMPARE(command(fixture, "team.update", {{"team_id", id}, {"integration_branch", "-r"}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("invalid_payload"));
        QCOMPARE(command(fixture, "team.update", {{"team_id", id}, {"integration_branch", ""}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("invalid_payload"));
        QCOMPARE(command(fixture, "team.update", {{"team_id", id}, {"integration_branch", "main"}})
                     .value("team")
                     .toObject()
                     .value("integration_branch")
                     .toString(),
                 QStringLiteral("main"));
    }

    // ADR 0115: every page of Updates says whether an older one follows, the largest page too.
    // ADR 0114: a goal above the limit is refused with its size before any member starts.
    void aGoalAboveTheLimitStartsNoConversation() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QJsonObject refused = command(fixture, "team.create",
                                            {{"repository", fixture.directory.path()},
                                             {"name", "Checkout"},
                                             {"goal", QString(16001, QLatin1Char('x'))},
                                             {"merge_policy", "leader"},
                                             {"plan", plan()}});
        QCOMPARE(refused.value("error_code").toString(), QStringLiteral("invalid_payload"));
        QVERIFY(refused.value("error_message").toString().contains(QStringLiteral("16001")));
        QCOMPARE(sessions(fixture), 0);
    }

    // T-56 (ADR 0120): the team's language comes with team.create; another one is refused
    // before any member starts; omitted preferences follow the prompt.
    void theLanguageComesWithTheTeam() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const auto createIn = [&](const QJsonValue& language) {
            QJsonObject payload{{"repository", fixture.directory.path()},
                                {"name", "Checkout " + QString::number(sessions(fixture))},
                                {"merge_policy", "leader"},
                                {"plan", plan()}};
            if (!language.isUndefined())
                payload.insert("language", language);
            return command(fixture, "team.create", payload);
        };
        for (const QJsonValue& bad :
             {QJsonValue("fr"), QJsonValue("VI"), QJsonValue(""), QJsonValue(7)})
            QCOMPARE(createIn(bad).value("error_code").toString(),
                     QStringLiteral("invalid_payload"));
        QCOMPARE(sessions(fixture), 0);
        const QJsonObject automatic = createIn(QJsonValue(QJsonValue::Undefined));
        QVERIFY(automatic.value("ok").toBool());
        QCOMPARE(automatic.value("team").toObject().value("language").toString(), QString("auto"));
        const QJsonObject explicitAuto = createIn("auto");
        QVERIFY(explicitAuto.value("ok").toBool());
        QCOMPARE(explicitAuto.value("team").toObject().value("language").toString(),
                 QString("auto"));
        const QJsonObject made = createIn("vi");
        QVERIFY2(made.value("ok").toBool(), qPrintable(made.value("error_message").toString()));
        QCOMPARE(made.value("team").toObject().value("language").toString(), QStringLiteral("vi"));
        const QJsonValue id = made.value("team").toObject().value("id");
        QCOMPARE(command(fixture, "team.update", {{"team_id", id}, {"language", "en"}})
                     .value("team")
                     .toObject()
                     .value("language")
                     .toString(),
                 QStringLiteral("en"));
    }

    // Whether developers close minor findings themselves comes with team.create, checked as
    // team.update checks it: true or false, on when absent, and nothing else starts a member.
    void developersFixMinorFindingsAsTheTeamWasCreated() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const auto createWith = [&](const QJsonValue& value) {
            QJsonObject payload{{"repository", fixture.directory.path()},
                                {"name", "Checkout " + QString::number(sessions(fixture))},
                                {"merge_policy", "leader"},
                                {"plan", plan()}};
            if (!value.isUndefined())
                payload.insert("developer_fixes_minor", value);
            return command(fixture, "team.create", payload);
        };
        for (const QJsonValue& bad :
             {QJsonValue("false"), QJsonValue(0), QJsonValue(1), QJsonValue(QJsonValue::Null),
              QJsonValue(QJsonObject{}), QJsonValue(QJsonArray{})}) {
            const QJsonObject refused = createWith(bad);
            QVERIFY(!refused.value("ok").toBool());
            QCOMPARE(refused.value("error_code").toString(), QStringLiteral("invalid_payload"));
            QCOMPARE(refused.value("error_message").toString(),
                     QStringLiteral("developer_fixes_minor is true or false."));
        }
        QCOMPARE(sessions(fixture), 0);
        const QList<QPair<QJsonValue, bool>> cases{
            {QJsonValue(QJsonValue::Undefined), true}, {true, true}, {false, false}};
        for (const auto& [value, expected] : cases) {
            const QJsonObject made = createWith(value);
            QVERIFY2(made.value("ok").toBool(), qPrintable(made.value("error_message").toString()));
            const QJsonObject created = made.value("team").toObject();
            QCOMPARE(created.value("developer_fixes_minor"), QJsonValue(expected));
            const QJsonObject read = command(fixture, "team.get", {{"team_id", created["id"]}});
            QCOMPARE(read.value("team").toObject().value("developer_fixes_minor"),
                     QJsonValue(expected));
        }
    }

    void everyPageOfUpdatesSaysWhetherAnOlderOneFollows() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QJsonValue teamId = create(fixture).value("team").toObject().value("id");
        const qint64 id = teamId.toString().toLongLong();
        QVERIFY(id > 0);
        const int written = command(fixture, "team.updates.list", {{"team_id", teamId}})
                                .value("updates")
                                .toArray()
                                .size();
        constexpr int added = 2 * faifocode::daemon::teams::maximumPage + 7;
        for (int index = 0; index < added; ++index)
            QVERIFY(fixture.journal->appendTeamUpdate(
                {.teamId = id,
                 .at = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs),
                 .actor = QStringLiteral("daemon"),
                 .kind = QStringLiteral("note"),
                 .text = QStringLiteral("Update %1").arg(index)}));
        const QJsonObject read = command(fixture, "team.get", {{"team_id", teamId}});
        QCOMPARE(read.value("updates").toArray().size(), faifocode::daemon::teams::defaultPage);
        QVERIFY(read.value("updates_has_more").toBool());
        QSet<qint64> seen;
        qint64 before = 0;
        QList<int> pages;
        for (bool more = true; more;) {
            QJsonObject payload{{"team_id", teamId}, {"limit", 1000}};
            if (before > 0)
                payload.insert("before_id", before);
            const QJsonObject page = command(fixture, "team.updates.list", payload);
            QVERIFY(page.value("ok").toBool());
            const QJsonArray updates = page.value("updates").toArray();
            QVERIFY(!updates.isEmpty());
            for (const auto& update : updates) {
                const qint64 updateId = update.toObject().value("id").toInteger();
                QVERIFY(!seen.contains(updateId));
                seen.insert(updateId);
                before = updateId;
            }
            pages.append(updates.size());
            more = page.value("has_more").toBool();
        }
        QCOMPARE(seen.size(), written + added);
        QCOMPARE(pages.first(), faifocode::daemon::teams::maximumPage);
        QCOMPARE(pages.size(), 3);
    }

    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void featureIsAdvertised() {
        QVERIFY(protocol::features(1).contains("teams/1"));
        QVERIFY(protocol::features(1).contains("teams.planning/1"));
        QVERIFY(!protocol::features(0).contains("teams.planning/1"));
        QVERIFY(protocol::features(1).contains("teams.plan_document/1"));
        QVERIFY(protocol::features(1).contains("teams.planning_pr/1"));
        QVERIFY(protocol::features(1).contains("teams.context_limits/1"));
        QVERIFY(protocol::features(1).contains("teams.leader_limit_after_planning/1"));
        QVERIFY(!protocol::features(0).contains("teams.context_limits/1"));
    }

    // Planning is the leader's pull request (ADR 2026-12-14): the Markdown plan is read-only,
    // a client asking for the document gets planning by pull request, and the owner opens and
    // ends planning with team.update.
    void planningIsAPullRequestAndTheMarkdownPlanIsReadOnly() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const auto created = command(fixture, "team.create",
                                     {{"repository", fixture.directory.path()},
                                      {"name", "Checkout"},
                                      {"integration_branch", "integration"},
                                      {"plan", plan()},
                                      {"planning", true},
                                      {"planning_mode", "document"}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const auto team = created.value("team").toObject();
        QVERIFY(team.value("planning_document_mode").toBool());
        QVERIFY(team.value("planning").toBool());
        const auto id = team.value("id");
        const auto branch = QStringLiteral("team/%1/plan-1").arg(id.toVariant().toString());
        QCOMPARE(team.value("plan_pull_request").toObject().value("branch").toString(), branch);
        const auto call = [&](const QString& type, QJsonObject payload,
                              const QString& actor = "desktop-test") {
            payload.insert("team_id", id);
            const auto answer = std::make_shared<QJsonObject>();
            fixture.host->handleCommandDeferred(
                request(type, payload), actor,
                [answer](const QJsonObject& reply) { *answer = reply; });
            (void)QTest::qWaitFor([answer] { return !answer->isEmpty(); });
            return *answer;
        };
        const auto planArgs = [](qint64 revision, const QString& body) {
            return QJsonObject{{"expected_revision", revision}, {"markdown", body}};
        };
        const auto before = call("team.plan.get", {});
        QVERIFY(before.value("ok").toBool());
        QCOMPARE(before.value("revision").toInteger(), 0);
        QCOMPARE(call("team.plan.save", planArgs(0, "# Plan")).value("error_code"),
                 QJsonValue("plan_read_only"));
        QVERIFY(!call("team.plan.get", {}, "cloud-control-v2").value("ok").toBool());

        QString leader, developer;
        for (const auto& value : team.value("members").toArray()) {
            const auto member = value.toObject();
            if (member.value("role") == "leader")
                leader = member.value("session_id").toString();
            if (member.value("role") == "developer")
                developer = member.value("session_id").toString();
        }
        const auto agent = [&](const QString& session, const QString& operation,
                               const QJsonObject& payload = QJsonObject{}) {
            const auto answer = std::make_shared<QJsonObject>();
            fixture.host->handleAgentCommandDeferred(
                fixture.host->agentToken(session), operation, payload,
                [answer](const QJsonObject& reply) { *answer = reply; });
            (void)QTest::qWaitFor([answer] { return !answer->isEmpty(); });
            return *answer;
        };
        QCOMPARE(agent(developer, "agents.team_plan_read").value("error_code"),
                 QJsonValue("forbidden"));
        QCOMPARE(agent(leader, "agents.team_plan_write", planArgs(0, "# Plan")).value("error_code"),
                 QJsonValue("plan_read_only"));
        QCOMPARE(agent(leader, "agents.team_task_create", {{"title", "Measure inbox"}})
                     .value("error_code"),
                 QJsonValue("team_planning"));

        QVERIFY(call("team.update", {{"planning", false}}).value("ok").toBool());
        const auto task = agent(leader, "agents.team_task_create", {{"title", "Measure inbox"}});
        QVERIFY2(task.value("ok").toBool(), qPrintable(text(task)));
        QVERIFY(call("team.update", {{"planning", true}}).value("ok").toBool());
        fixture.restart();
        const auto reopened = call("team.get", {}).value("team").toObject();
        QVERIFY(reopened.value("planning").toBool());
        QCOMPARE(reopened.value("plan_pull_request").toObject().value("number").toInteger(), 2);
        QVERIFY(!reopened.contains("plan_markdown"));
    }

    void specDrivenWorkflowIsExplicitAndUsesTheLeaderCheckout_data() {
        QTest::addColumn<bool>("specKit");
        QTest::newRow("V1") << false;
        QTest::newRow("V2") << true;
    }

    void specDrivenWorkflowIsExplicitAndUsesTheLeaderCheckout() {
        QFETCH(bool, specKit);
        const auto versioned = [specKit](QJsonObject input) {
            if (specKit)
                input.insert("planning_sdd_version", 2);
            return input;
        };
        const QString identityKey = specKit ? "feature_id" : "change_id";
        const QString identity = specKit ? "001-task-filter" : "task-filter";
        const QString stage = specKit ? "specify" : "proposal";
        Fixture fixture;
        QVERIFY(fixture.open());
        const auto repository = fixture.directory.filePath("repo");
        QVERIFY(QDir().mkpath(repository));
        const auto git = [&](QStringList args, const QString& checkout = {}) {
            QProcess process;
            process.setWorkingDirectory(checkout.isEmpty() ? repository : checkout);
            process.start("git", QStringList{"-c", "user.name=Fixture", "-c",
                                             "user.email=test@example.invalid", "-c",
                                             "commit.gpgsign=false"} +
                                     args);
            if (!process.waitForFinished() || process.exitCode() != 0) {
                QTest::qFail(process.readAllStandardError().constData(), __FILE__, __LINE__);
                return QString{};
            }
            return QString::fromLatin1(process.readAllStandardOutput().trimmed());
        };
        git({"init", "-b", "integration"});
        QVERIFY(QDir().mkpath(repository + "/openspec"));
        git({"commit", "--allow-empty", "-m", "Base"});
        const auto head = git({"rev-parse", "HEAD"});
        QJsonObject args{{"repository", repository},
                         {"name", "Spec Workflow"},
                         {"goal", "Add a filter"},
                         {"integration_branch", "integration"},
                         {"plan", plan()},
                         {"planning", true},
                         {"planning_mode", "document"},
                         {"planning_workflow", "spec_driven"}};
        QCOMPARE(command(fixture, "team.create", args).value("error_code"),
                 QJsonValue("invalid_payload"));
        args.insert("planning_mode", "pull_request");
        auto invalid = args;
        invalid.insert("planning_sdd_version", 3);
        QCOMPARE(command(fixture, "team.create", invalid).value("error_code"),
                 QJsonValue("invalid_payload"));
        invalid.insert("planning_sdd_version", 2);
        invalid.insert("planning_workflow", "standard");
        QCOMPARE(command(fixture, "team.create", invalid).value("error_code"),
                 QJsonValue("invalid_payload"));
        const auto created = command(fixture, "team.create", versioned(args));
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const auto team = created.value("team").toObject();
        const auto id = team.value("id");
        QCOMPARE(team.value("planning_workflow"), QJsonValue("spec_driven"));
        QCOMPARE(team.value("plan_sdd").toObject().value("planning_sdd_version"),
                 specKit ? QJsonValue(2) : QJsonValue(QJsonValue::Undefined));
        QVERIFY(protocol::features(1).contains("teams.planning_sdd/1"));
        QVERIFY(protocol::features(1).contains("teams.planning_view/1"));
        QVERIFY(!protocol::features(0).contains("teams.planning_view/1"));
        QVERIFY(protocol::features(1).contains("teams.planning_sdd/2"));
        QVERIFY(!protocol::features(0).contains("teams.planning_sdd/2"));
        QVERIFY(protocol::features(1).contains("teams.sdd_follow_up/1"));
        QVERIFY(!protocol::features(0).contains("teams.sdd_follow_up/1"));
        QString leader;
        QString developer;
        for (const auto& item : team.value("members").toArray()) {
            const auto member = item.toObject();
            if (member.value("role") == "leader")
                leader = member.value("session_id").toString();
            if (member.value("role") == "developer")
                developer = member.value("session_id").toString();
        }
        const auto agent = [&](const QString& session, const QString& op,
                               const QJsonObject& input) {
            const auto reply = std::make_shared<QJsonObject>();
            fixture.host->handleAgentCommandDeferred(
                fixture.host->agentToken(session), op, input,
                [reply](const auto& value) { *reply = value; });
            (void)QTest::qWaitFor([reply] { return !reply->isEmpty(); });
            return *reply;
        };
        const auto declare = QStringLiteral("agents.team_planning_sdd_declare");
        auto input = versioned({{"number", 1},
                                {"expected_revision", 0},
                                {"head_commit", head},
                                {identityKey, identity}});
        if (specKit) {
            const QJsonObject legacy{{"number", 1},
                                     {"expected_revision", 0},
                                     {"head_commit", head},
                                     {"change_id", "task-filter"}};
            QCOMPARE(agent(leader, declare, legacy).value("error_code"),
                     QJsonValue("sdd_version_mismatch"));
        }
        QCOMPARE(agent(developer, declare, input).value("error_code"), QJsonValue("forbidden"));
        // Wait for the daemon's own linked checkout. A caller-supplied path is never accepted.
        input.insert("worktree", fixture.directory.path());
        QCOMPARE(agent(leader, declare, input).value("error_code"), QJsonValue("invalid_payload"));
        input.remove("worktree");
        QJsonObject declared;
        const bool ready = QTest::qWaitFor(
            [&] {
                declared = agent(leader, declare, input);
                return declared.value("ok").toBool();
            },
            10000);
        QVERIFY2(ready, qPrintable(text(declared)));
        QCOMPARE(declared.value("sdd").toObject().value(identityKey), QJsonValue(identity));
        const auto status = QStringLiteral("agents.team_planning_sdd_status");
        const auto currentRound = versioned({{"number", 1}, {"expected_revision", 1}});
        QCOMPARE(agent(developer, status, currentRound).value("error_code"),
                 QJsonValue("forbidden"));
        const auto initial =
            agent(leader, status, versioned({{"number", 1}, {"expected_revision", 0}}));
        if (specKit)
            QCOMPARE(initial.value("sdd").toObject().value("state"), QJsonValue("undeclared"));
        else
            QCOMPARE(initial.value("error_code"), QJsonValue("stale_revision"));
        QCOMPARE(agent(leader, status, versioned({{"number", 2}, {"expected_revision", 1}}))
                     .value("error_code"),
                 QJsonValue("stale_revision"));
        const auto recorded = agent(leader, status, currentRound);
        QVERIFY(recorded.value("ok").toBool());
        QCOMPARE(recorded.value("sdd"), declared.value("sdd"));
        input.remove(identityKey);
        QCOMPARE(agent(leader, "agents.team_planning_sdd_check", input).value("error_code"),
                 QJsonValue("stale_revision"));
        input.insert("expected_revision", 1);
        const auto checked = agent(leader, "agents.team_planning_sdd_check", input);
        QVERIFY2(checked.value("ok").toBool(), qPrintable(text(checked)));
        QCOMPARE(checked.value("validation").toObject().value(stage).toObject().value("presence"),
                 QJsonValue("missing"));
        const auto read = [&](int revision) {
            return command(
                fixture, "team.planning.sdd.get",
                versioned({{"team_id", id}, {"number", 1}, {"expected_revision", revision}}));
        };
        QCOMPARE(read(-1).value("error_code"), QJsonValue("invalid_payload"));
        if (specKit)
            QCOMPARE(read(1).value("sdd").toObject().value("state"), QJsonValue("declared"));
        else
            QCOMPARE(read(1).value("error_code"), QJsonValue("stale_revision"));
        const auto proposal = read(2).value("sdd").toObject();
        QCOMPARE(proposal.value("number"), QJsonValue(1));
        QCOMPARE(proposal.value("revision"), QJsonValue(2));
        QCOMPARE(proposal.value("head"), input.value("head_commit"));
        QCOMPARE(proposal.value("validation").toObject().value(stage),
                 checked.value("validation").toObject().value(stage));
        if (specKit) {
            QCOMPARE(proposal.value("convergence").toObject().value("state"),
                     QJsonValue("pending"));
            QVERIFY(
                !proposal.value("validation").toObject().value("diagnostics").toArray().isEmpty());
            QCOMPARE(command(fixture, "team.planning.sdd.get", {{"team_id", id}, {"number", 1}})
                         .value("error_code"),
                     QJsonValue("sdd_version_mismatch"));
        }
        const auto projected = command(fixture, "team.get", {{"team_id", id}})
                                   .value("team")
                                   .toObject()
                                   .value("plan_sdd")
                                   .toObject();
        QVERIFY(!projected.isEmpty());
        QVERIFY(!projected.contains("validation"));
        QVERIFY(!projected.contains("check_history"));
        QVERIFY(!projected.contains("convergence"));
        const QJsonObject ownerRequest{{"team_id", id}, {"number", 1}};
        QCOMPARE(agent(leader, "team.planning.sdd.get", ownerRequest).value("error_code"),
                 QJsonValue("unsupported_operation"));
        QCOMPARE(command(fixture, "team.planning.sdd.get", ownerRequest, "cloud-control-v2")
                     .value("error_code"),
                 QJsonValue("forbidden"));
        const auto listed = command(fixture, "team.list", {}).value("teams").toArray();
        QCOMPARE(listed.size(), 1);
        QVERIFY(!listed.first().toObject().value("plan_sdd").toObject().contains("validation"));
        const auto leaderStatus =
            agent(leader, status, versioned({{"number", 1}, {"expected_revision", 2}}));
        QVERIFY(leaderStatus.value("ok").toBool());
        QCOMPARE(leaderStatus.value("sdd").toObject().contains("validation"), specKit);

        QString checkout;
        const auto sessions = fixture.journal->readSessions();
        QVERIFY(sessions);
        for (const auto& session : *sessions)
            if (session.id == leader)
                checkout = session.worktreePath;
        QVERIFY(!checkout.isEmpty());
        QVERIFY(checkout != repository);
        const QString proposalDir =
            specKit ? "specs/001-task-filter" : "openspec/changes/task-filter";
        const QString proposalPath = proposalDir + (specKit ? "/spec.md" : "/proposal.md");
        if (specKit) {
            writeSpecKitFilter(checkout, QDir(checkout).filePath(proposalDir) + '/', false, false);
            git({"add", ".specify/memory/constitution.md", proposalDir}, checkout);
        } else {
            QVERIFY(QDir(checkout).mkpath(proposalDir));
            QFile draft(QDir(checkout).filePath(proposalPath));
            QVERIFY(draft.open(QIODevice::WriteOnly));
            QVERIFY(draft.write("# Incomplete proposal\n") > 0);
            draft.close();
            git({"add", proposalPath}, checkout);
        }
        git({"commit", "-m", "Draft proposal"}, checkout);
        const auto nextHead = git({"rev-parse", "HEAD"}, checkout);
        QVERIFY(!nextHead.isEmpty());
        QVERIFY(nextHead != head);
        input.insert("expected_revision", 2);
        input.insert("head_commit", nextHead);
        const auto rechecked = agent(leader, "agents.team_planning_sdd_check", input);
        QVERIFY2(rechecked.value("ok").toBool(), qPrintable(text(rechecked)));
        if (specKit)
            QCOMPARE(read(2).value("sdd"), QJsonValue(proposal));
        else
            QCOMPARE(read(2).value("error_code"), QJsonValue("stale_revision"));
        const auto revised = read(3).value("sdd").toObject();
        QCOMPARE(revised.value("revision"), QJsonValue(3));
        QCOMPARE(revised.value("head"), QJsonValue(nextHead));
        const auto validation = revised.value("validation").toObject();
        QCOMPARE(validation.value(stage).toObject().value("presence"), QJsonValue("present"));
        QVERIFY(revised.value("validation") != proposal.value("validation"));
        QVERIFY(!proposal.value("validation").toObject().contains("dependency_advice"));
        if (specKit) {
            const auto advice = validation.value("dependency_advice").toObject();
            QCOMPARE(advice.value("state"), QJsonValue("available"));
            QCOMPARE(advice.value("chain").toArray(), (QJsonArray{"logic", "board"}));
            QCOMPARE(advice.value("review_suggested"), QJsonValue(false));
            QCOMPARE(rechecked.value("validation").toObject().value("dependency_advice"),
                     QJsonValue(advice));
            QCOMPARE(revised.value("state"), QJsonValue("checked"));
        } else {
            QVERIFY(!validation.contains("dependency_advice"));
        }
        QVERIFY(command(fixture, "team.update", {{"team_id", id}, {"planning", false}})
                    .value("ok")
                    .toBool());
        QVERIFY(command(fixture, "team.update", {{"team_id", id}, {"planning", true}})
                    .value("ok")
                    .toBool());
        fixture.restart();
        const auto standard =
            command(fixture, "team.get", {{"team_id", id}}).value("team").toObject();
        QCOMPARE(standard.value("planning_workflow"), QJsonValue("standard"));
        QCOMPARE(standard.value("planning_workflow_preference"), QJsonValue("spec_driven"));
        QVERIFY(!standard.contains("plan_sdd"));
        const auto previous =
            command(fixture, "team.planning.sdd.get", versioned({{"team_id", id}, {"number", 1}}));
        QCOMPARE(previous.value("sdd").toObject().value("state"), QJsonValue("ended_manually"));
        QCOMPARE(previous.value("sdd").toObject().value("validation"), revised.value("validation"));
        QCOMPARE(previous.value("sdd").toObject().value("head"), QJsonValue(nextHead));
        if (specKit)
            QCOMPARE(read(2).value("sdd"), QJsonValue(proposal));
        QVERIFY(command(fixture, "team.update", {{"team_id", id}, {"planning", false}})
                    .value("ok")
                    .toBool());
        const auto opened = command(fixture, "team.update",
                                    {{"team_id", id},
                                     {"planning", true},
                                     {"planning_workflow", "spec_driven"},
                                     {"planning_sdd_version", 2}});
        QVERIFY2(opened.value("ok").toBool(), qPrintable(text(opened)));
        const auto next = command(fixture, "team.planning.sdd.get",
                                  {{"team_id", id}, {"number", 3}, {"planning_sdd_version", 2}});
        QCOMPARE(next.value("sdd").toObject().value("planning_sdd_version"), QJsonValue(2));
        if (!specKit)
            return;

        using namespace faifocode::daemon;
        // Seed only the verified base. The amendment must pass through the leader tools.
        const auto readBoard = [&] {
            return teams::teamFromJson(fixture.journal->teamDocuments().first());
        };
        auto board = readBoard();
        const auto branch = board.planBranch();
        QString amendmentCheckout;
        QVERIFY(QTest::qWaitFor(
            [&] {
                const auto all = fixture.journal->readSessions();
                if (!all)
                    return false;
                for (const auto& session : *all)
                    if (session.id == leader && !session.worktreePath.isEmpty() &&
                        QDir(session.worktreePath).exists() &&
                        git({"branch", "--show-current"}, session.worktreePath) == branch) {
                        amendmentCheckout = session.worktreePath;
                        return true;
                    }
                return false;
            },
            10000));
        const auto originalSnapshot = team_git::readSpecKitSnapshot(board, nextHead, identity);
        QVERIFY(originalSnapshot.valid);
        const QString newFeature = "002-amendment";
        const QString newFolder = "specs/" + newFeature;
        writeSpecKitFilter(amendmentCheckout, amendmentCheckout + '/' + newFolder + '/', false,
                           false, 2);
        git({"add", ".specify/memory/constitution.md", newFolder}, amendmentCheckout);
        git({"commit", "-m", "Proposed amendment"}, amendmentCheckout);
        const auto amendmentHead = git({"rev-parse", "HEAD"}, amendmentCheckout);
        board = readBoard();
        auto base = previous.value("sdd").toObject();
        base.insert("state", "approved");
        base.insert("number", 1);
        base.insert("revision", 3);
        base.insert("repository", board.repository);
        base.insert("repository_id", *team_git::completionOrigin(repository));
        base.insert("integration_branch", "integration");
        base.insert("merge_commit", nextHead);
        base.insert("artifacts", originalSnapshot.artifacts);
        base.insert("baselines", originalSnapshot.baselines);
        board.planSddHistory.replace(0, base);
        QString saveError;
        const auto save = [&] {
            const bool saved = fixture.journal->saveTeam(
                board.id, board.revision, teams::toJson(board), board.memberSessions(), &saveError);
            if (saved)
                fixture.restart();
            return saved;
        };
        QVERIFY2(save(), qPrintable(saveError));
        const auto proposed = versioned({{"number", 3},
                                         {"expected_revision", 0},
                                         {"feature_id", newFeature},
                                         {"head_commit", amendmentHead},
                                         {"amends_round", 1},
                                         {"amends_revision", 3}});
        const auto incomplete = agent(leader, declare, proposed);
        QCOMPARE(incomplete.value("error_code"), QJsonValue("incomplete_amendment_base"));

        board = readBoard();
        base.insert("expected_deliverables", QJsonArray{"board", "logic"});
        base.insert("task_links", QJsonObject{{"logic", QJsonObject{{"task", "T-90"}}},
                                              {"board", QJsonObject{{"task", "T-91"}}}});
        board.planSddHistory.replace(0, base);
        board.tasks.append({.id = "T-90", .state = teams::state::done});
        board.tasks.append({.id = "T-91", .state = teams::state::done});
        board.tasks.append({.id = "T-92", .title = "Unused follow-up"});
        QVERIFY2(save(), qPrintable(saveError));
        for (const QJsonObject& invalidBindings :
             {QJsonObject{{"absent", "T-92"}}, QJsonObject{{"logic", "T-92"}},
              QJsonObject{{"extra-1", "T-92"}, {"extra-2", "T-92"}},
              QJsonObject{{"extra-1", "T-missing"}}}) {
            auto invalidDeclaration = proposed;
            invalidDeclaration.insert("amends_bindings", invalidBindings);
            QCOMPARE(agent(leader, declare, invalidDeclaration).value("error_code"),
                     QJsonValue("invalid_amendment_bindings"));
        }
        auto validDeclaration = proposed;
        validDeclaration.insert("amends_bindings", QJsonObject{{"extra-1", "T-92"}});
        const auto declaredAmendment = agent(leader, declare, validDeclaration);
        QVERIFY2(declaredAmendment.value("ok").toBool(), qPrintable(text(declaredAmendment)));
        const auto checkAmendment = [&] {
            return agent(
                leader, "agents.team_planning_sdd_check",
                versioned(
                    {{"number", 3}, {"expected_revision", 1}, {"head_commit", amendmentHead}}));
        };
        board = readBoard();
        const auto adoption = *board.task("T-92");
        board.tasks.removeIf([](const teams::Task& task) { return task.id == "T-92"; });
        QVERIFY2(save(), qPrintable(saveError));
        QCOMPARE(checkAmendment().value("error_code"), QJsonValue("invalid_amendment_bindings"));
        board = readBoard();
        board.tasks.append(adoption);
        QVERIFY2(save(), qPrintable(saveError));
        const auto checkedAmendment = checkAmendment();
        QVERIFY2(checkedAmendment.value("ok").toBool(), qPrintable(text(checkedAmendment)));
        const auto ownerPreview =
            command(fixture, "team.planning.sdd.get",
                    versioned({{"team_id", id}, {"number", 3}, {"expected_revision", 2}}))
                .value("sdd")
                .toObject();
        QCOMPARE(ownerPreview.value("state"), QJsonValue("checked"));
        const auto groups = ownerPreview.value("amendment")["preview"]["groups"].toArray();
        QCOMPARE(groups.size(), 4);
        QVERIFY(std::ranges::any_of(groups, [](const QJsonValue& row) {
            return row["id"] == "extra-1" && row["change"] == "added" &&
                   row["adopt_task"] == "T-92";
        }));
        QVERIFY(std::ranges::any_of(groups, [](const QJsonValue& row) {
            return row["id"] == "logic" && row["change"] == "unchanged" &&
                   row["previous_task"] == "T-90";
        }));
    }

    void approvedSddHandoffSurvivesStaleIntegrationAndRejectsDrift_data() {
        QTest::addColumn<bool>("archive");
        QTest::addColumn<bool>("specKit");
        QTest::addColumn<bool>("overLimit");
        QTest::addColumn<bool>("largeBriefing");
        QTest::addColumn<bool>("recover");
        QTest::addColumn<bool>("automaticRecovery");
        QTest::newRow("handoff") << false << false << false << false << false << false;
        QTest::newRow("archive") << true << false << false << false << false << false;
        QTest::newRow("spec-kit") << false << true << false << false << false << false;
        QTest::newRow("spec-kit-large-briefing")
            << false << true << false << true << false << false;
        QTest::newRow("spec-kit-over-limit") << false << true << true << false << false << false;
#ifndef Q_OS_WIN
        QTest::newRow("spec-kit-recovery") << false << true << false << false << true << false;
#endif
        QTest::newRow("spec-kit-automatic-recovery")
            << false << true << false << false << false << true;
        QTest::newRow("spec-kit-21-groups-partial-retry")
            << false << true << false << true << false << true;
    }

    void approvedSddHandoffSurvivesStaleIntegrationAndRejectsDrift() {
        using namespace faifocode::daemon;
        QFETCH(bool, archive);
        QFETCH(bool, specKit);
        QFETCH(bool, overLimit);
        QFETCH(bool, largeBriefing);
        QFETCH(bool, recover);
        QFETCH(bool, automaticRecovery);
        const bool largeDispatch = automaticRecovery && largeBriefing;
        Fixture fixture;
        QVERIFY(fixture.open());
        const auto repo = fixture.directory.filePath("repo");
        QVERIFY(QDir().mkpath(repo));
        const auto git = [&](const QStringList& args) {
            QProcess p;
            p.setWorkingDirectory(repo);
            p.start("git",
                    QStringList{"-c", "user.name=Fixture", "-c", "user.email=test@example.invalid",
                                "-c", "commit.gpgsign=false"} +
                        args);
            if (!p.waitForFinished() || p.exitStatus() != QProcess::NormalExit || p.exitCode()) {
                QTest::qFail(p.readAllStandardError().constData(), __FILE__, __LINE__);
                return QString{};
            }
            return QString::fromLatin1(p.readAllStandardOutput().trimmed());
        };
        git({"init", "-b", "integration"});
        // The archive compares checkout bytes with the blobs; Git for Windows converts by default.
        git({"config", "core.autocrlf", "false"});
        git({"commit", "--allow-empty", "-m", "Base"});
        const auto base = git({"rev-parse", "HEAD"});
        const auto origin = QStringLiteral("https://github.com/example/sdd-fixture.git");
        git({"remote", "add", "origin", origin});
        const auto ref = QStringLiteral("refs/remotes/origin/integration");
        git({"update-ref", ref, base});

        const auto root =
            repo + (specKit ? "/specs/001-task-filter/" : "/openspec/changes/task-filter/");
        const auto specPath = specKit ? "spec.md" : "specs/task-filter/spec.md";
        if (specKit) {
            writeSpecKitFilter(repo, root, overLimit, largeBriefing, largeDispatch ? 19 : 0);
        } else {
            QFile contract(QFINDTESTDATA("../../tasks/team-sdd/artifacts.md"));
            QVERIFY(contract.open(QIODevice::ReadOnly));
            const auto markdown = contract.readAll().replace("\r\n", "\n");
            QVERIFY(QDir().mkpath(root + "specs/task-filter"));
            qsizetype cursor = 0;
            for (const auto& path :
                 {"proposal.md", "design.md", "specs/task-filter/spec.md", "tasks.md"}) {
                const auto opening = markdown.indexOf("```markdown\n", cursor);
                QVERIFY(opening >= 0);
                const auto start = opening + QByteArrayView("```markdown\n").size();
                const auto end = markdown.indexOf("\n```", start);
                QVERIFY(end > start);
                auto contents = markdown.sliced(start, end - start + 1);
                contents.replace("Developer 1", "Web").replace("Developer 2", "Api");
                QFile file(root + path);
                QVERIFY(file.open(QIODevice::WriteOnly));
                QCOMPARE(file.write(contents), contents.size());
                cursor = end + 4;
            }
        }
        git({"add", "."});
        git({"commit", "-m", "Approved SDD snapshot"});
        const auto merge = git({"rev-parse", "HEAD"});
        const auto created = command(fixture, "team.create",
                                     {{"repository", repo},
                                      {"integration_branch", "integration"},
                                      {"name", "SDD"},
                                      {"goal", "Filter tasks"},
                                      {"plan", plan()},
                                      {"planning", true},
                                      {"planning_mode", "pull_request"},
                                      {"planning_workflow", "spec_driven"}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const auto id = created.value("team").toObject().value("id");
        QJsonObject input{
            {"team_id", id}, {"number", 1}, {"expected_revision", 1}, {"merge_commit", merge}};
        const auto archiveInput = input;
        if (specKit)
            input.insert("planning_sdd_version", 2);
        const auto archiveRequest = [&](const QString& message, const QJsonObject& payload) {
            QJsonObject reply;
            fixture.host->handleCommandDeferred(request(message, payload), "desktop-test",
                                                [&](const auto& value) { reply = value; });
            return reply;
        };
        QCOMPARE(
            archiveRequest("team.planning.sdd.archive.create", archiveInput).value("error_code"),
            QJsonValue("stale_revision"));
        QCOMPARE(archiveRequest("team.planning.sdd.archive.prepare",
                                {{"team_id", id}, {"task_id", "T-1"}})
                     .value("error_code"),
                 QJsonValue("sdd_archive_not_ready"));
        const auto owner = [&](const QJsonObject& payload) {
            const auto reply = std::make_shared<QJsonObject>();
            fixture.host->handleCommandDeferred(request("team.planning.sdd.handoff", payload),
                                                "desktop-test",
                                                [reply](const auto& value) { *reply = value; });
            return reply;
        };
        QCOMPARE(owner(input)->value("error_code"), QJsonValue("stale_revision"));

        auto stored = teams::teamFromJson(fixture.journal->teamDocuments().first());
        const auto inspection =
            specKit ? team_git::readSpecKitSnapshot(stored, merge, "001-task-filter")
                    : team_git::readSddSnapshot(stored, merge, "task-filter");
        QVERIFY2(inspection.valid != overLimit, qPrintable(text(inspection.status)));
        stored.planning = false;
        stored.leaderWritesRequirements = automaticRecovery;
        stored.planMergeCommit = merge;
        stored.planSdd = {
            {"state", "approved"},
            {"number", 1},
            {"revision", 1},
            {"repository", stored.repository},
            {"repository_id", *team_git::completionOrigin(repo)},
            {"integration_branch", "integration"},
            {specKit ? "feature_id" : "change_id", specKit ? "001-task-filter" : "task-filter"},
            {"merge_commit", merge},
            {"artifacts", inspection.artifacts},
            {"baselines", inspection.baselines}};
        if (specKit)
            stored.planSdd.insert("planning_sdd_version", 2);
#ifndef Q_OS_WIN
        if (recover) {
            auto ended = stored;
            ended.planMergeCommit.clear();
            ended.planSdd.insert("state", "ended_manually");
            ended.planSdd.insert("manual_end_source",
                                 QJsonObject{{"integration_branch", "integration"}});
            ended.planSdd.insert("head", merge);
            ended.planSdd.insert("checked_artifacts", inspection.artifacts);
            ended.planSdd.insert("checked_baselines", inspection.baselines);
            ended.planSdd.remove("merge_commit");
            QVERIFY(inspection.feature);
            const auto validation = teams::sdd::spec_kit::describeHandoff(*inspection.feature);
            QCOMPARE(validation.deliverables.size(), 2);
            const auto& group = validation.deliverables.first();
            QCOMPARE(group.id, QString("logic"));
            const auto developer = ended.memberWithRole(teams::role::developer);
            QVERIFY(developer && developer->lane == group.lane);
            const auto taskFromGroup = [](const auto& source, const QString& id, bool met) {
                teams::Task task{.id = id, .title = source.title, .lane = source.lane};
                for (const auto& step : source.steps) {
                    QList<teams::Criterion> criteria;
                    for (const auto& criterion : step.criteria)
                        criteria.append({.text = criterion, .met = met});
                    teams::steps::append(
                        task,
                        {.title = step.title,
                         .kind = step.verify ? teams::step_kind::verify : teams::step_kind::plain},
                        criteria);
                }
                return task;
            };
            auto existing = taskFromGroup(group, "T-1", true);
            existing.owner = developer->sessionId;
            existing.state = teams::state::done;
            ended.tasks.append(existing);
            ended.nextTask = 2;
            ended.planSddHistory.append(ended.planSdd);
            ended.planSdd = {};
            ended.planNumber = 2;
            QVERIFY(fixture.journal->saveTeam(ended.id, ended.revision, teams::toJson(ended),
                                              ended.memberSessions()));
            fixture.restart();
            git({"update-ref", ref, merge});
            verifyRecoveryAgainstFakeHost(fixture, id, merge);
            if (QTest::currentTestFailed())
                return;
            const auto readTeam = [&] {
                return teams::teamFromJson(fixture.journal->teamDocuments().first());
            };
            const auto saveBoard = [&](const teams::Team& board) {
                return fixture.journal->saveTeam(board.id, board.revision, teams::toJson(board),
                                                 board.memberSessions());
            };
            auto board = readTeam();
            auto duplicate = taskFromGroup(validation.deliverables.last(), "T-2", false);
            duplicate.dependsOn = {"T-1"};
            board.tasks.append(duplicate);
            board.nextTask = 3;
            QVERIFY(saveBoard(board));
            fixture.restart();
            const auto refused = owner(input);
            QVERIFY(QTest::qWaitFor([&] { return !refused->isEmpty(); }, 12000));
            QCOMPARE(refused->value("error_code"), QJsonValue("sdd_handoff_conflict"));
            QVERIFY(refused->value("error_message").toString().contains("board"));
            QVERIFY(refused->value("error_message").toString().contains("T-2"));
            board = readTeam();
            QCOMPARE(board.nextTask, 3);
            QCOMPARE(board.tasks.size(), 2);
            board.tasks.removeLast();
            board.nextTask = 2;
            board.planMergeCommit = merge;
            board.planSdd = stored.planSdd;
            board.planSdd.insert("number", board.planNumber);
            auto laterRequest = input;
            laterRequest.remove("team_id");
            laterRequest.insert("number", board.planNumber);
            laterRequest.insert("repository_id", board.planSdd.value("repository_id"));
            laterRequest.insert("integration_branch", board.integrationBranch);
            laterRequest.insert("state", "retry");
            board.planSdd.insert("handoff_request", laterRequest);
            QCOMPARE(teams::TeamCoordinator::approvedSddHandoffRequest(board), laterRequest);
            QVERIFY(saveBoard(board));
            fixture.restart();
            auto dispatched = owner(input);
            QVERIFY(QTest::qWaitFor([&] { return !dispatched->isEmpty(); }, 12000));
            QVERIFY2(dispatched->value("ok").toBool(), qPrintable(text(*dispatched)));
            const auto result = teams::teamFromJson(fixture.journal->teamDocuments().first());
            QCOMPARE(result.tasks.size(), 2);
            QCOMPARE(result.task("T-1")->state, teams::state::done);
            QCOMPARE(result.task("T-2")->dependsOn, QStringList{"T-1"});
            QCOMPARE(result.planSdd.value("handoff_request").toObject(), laterRequest);
            QVERIFY(!result.planSdd.contains("task_links"));
            const auto savedRound = result.planSddHistory.first().toObject();
            QCOMPARE(dispatched->value("task_links"), savedRound.value("task_links"));
            QCOMPARE(dispatched->value("task_links").toObject().size(), 2);
            const auto convergence = savedRound.value("convergence").toObject();
            QCOMPARE(convergence.value("state"), QJsonValue("gaps"));
            const auto gaps = convergence.value("gaps").toArray();
            QCOMPARE(gaps.size(), 1);
            QCOMPARE(gaps.at(0).toObject().value("deliverable"), QJsonValue("logic"));
            QCOMPARE(gaps.at(0).toObject().value("reason"), QJsonValue("merge_evidence_missing"));
            fixture.restart();
            dispatched = owner(input);
            QVERIFY(QTest::qWaitFor([&] { return !dispatched->isEmpty(); }, 12000));
            QVERIFY2(dispatched->value("ok").toBool(), qPrintable(text(*dispatched)));
            const auto replay = teams::teamFromJson(fixture.journal->teamDocuments().first());
            QCOMPARE(replay.nextTask, result.nextTask);
            QCOMPARE(replay.planSddHistory.first().toObject().value("task_links"),
                     savedRound.value("task_links"));
            return;
        }
#endif
        if (automaticRecovery) {
            auto request = input;
            request.remove("team_id");
            request.insert("repository_id", stored.planSdd.value("repository_id"));
            request.insert("integration_branch", stored.integrationBranch);
            request.insert("state", "pending");
            stored.planSdd.insert("handoff_request", request);
        }
        QVERIFY(fixture.journal->saveTeam(stored.id, stored.revision, teams::toJson(stored),
                                          stored.memberSessions()));
        const auto leader = stored.memberWithRole(teams::role::leader)->sessionId;
        const auto developer = stored.memberWithRole(teams::role::developer)->sessionId;
        const auto connection = QStringLiteral("v2-automatic-handoff-interruption");
        const auto rejectTask = [&](bool reject) {
            auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
            db.setDatabaseName(fixture.directory.filePath("journal.sqlite3"));
            if (!db.open())
                return false;
            QSqlQuery sql(db);
            return sql.exec(reject ? "CREATE TRIGGER reject_automatic_task BEFORE INSERT ON "
                                     "team_updates WHEN NEW.kind = 'task_created' AND "
                                     "NEW.task_id = 'T-9' BEGIN SELECT RAISE(ABORT, 'retry'); END"
                                   : "DROP TRIGGER reject_automatic_task");
        };
        if (largeDispatch) {
            QVERIFY(rejectTask(true));
            QSqlDatabase::removeDatabase(connection);
        }
        fixture.restart();
        if (automaticRecovery) {
            const auto recorded = [&] {
                return teams::teamFromJson(fixture.journal->teamDocuments().first());
            };
            const auto status = [](const teams::Team& team) {
                return team.planSdd.value("handoff_request").toObject().value("state").toString();
            };
            if (!largeDispatch) {
                auto* coordinator = fixture.host->findChild<teams::TeamCoordinator*>();
                QVERIFY(coordinator);
                // Startup has asked Git. Queue another wake like the approval signal and
                // begin deletion before either callback can apply the handoff.
                emit coordinator->approvedSddHandoffReady(stored.id);
                coordinator->beginDeletion(stored.id);
                QTest::qWait(500);
                QVERIFY(recorded().tasks.isEmpty());
                QCOMPARE(status(recorded()), QStringLiteral("pending"));
                {
                    auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
                    db.setDatabaseName(fixture.directory.filePath("journal.sqlite3"));
                    QVERIFY(db.open());
                    QSqlQuery sql(db);
                    QVERIFY(sql.exec("CREATE TRIGGER reject_team_delete BEFORE DELETE ON teams "
                                     "BEGIN SELECT RAISE(ABORT, 'retry'); END"));
                    QVERIFY(coordinator->remove(stored.id).has_value());
                    QVERIFY(sql.exec("DROP TRIGGER reject_team_delete"));
                }
                QSqlDatabase::removeDatabase(connection);
                coordinator->endDeletion(stored.id);
            }
            QVERIFY(QTest::qWaitFor([&] { return status(recorded()) != "pending"; }, 15000));
            if (largeDispatch) {
                const auto partial = recorded();
                QCOMPARE(status(partial), QStringLiteral("retry"));
                QCOMPARE(partial.tasks.size(), 8);
                const auto partialLinks = partial.planSdd.value("task_links").toObject();
                QCOMPARE(partialLinks.size(), 8);
                QVERIFY(rejectTask(false));
                QSqlDatabase::removeDatabase(connection);
                fixture.restart();
                QCOMPARE(recorded().tasks.size(), 8);
                auto stale = input;
                stale.insert("expected_revision", 0);
                QCOMPARE(owner(stale)->value("error_code"), QJsonValue("stale_revision"));
                const auto resumed = owner(input);
                QVERIFY(QTest::qWaitFor([&] { return !resumed->isEmpty(); }, 30000));
                QVERIFY2(resumed->value("ok").toBool(), qPrintable(text(*resumed)));
                const auto allLinks = resumed->value("task_links").toObject();
                for (auto link = partialLinks.constBegin(); link != partialLinks.constEnd(); ++link)
                    QCOMPARE(allLinks.value(link.key()), link.value());
                QCOMPARE(allLinks.size(), 21);
                const auto pending = teams::TeamCoordinator::sddDispatchQueue(recorded());
                QCOMPARE(std::count_if(pending.cbegin(), pending.cend(),
                                       [](const auto& entry) {
                                           return entry.toObject().value("reason") ==
                                                  "dependencies";
                                       }),
                         20);
            }
            const auto dispatched = recorded();
            QCOMPARE(status(dispatched), QStringLiteral("complete"));
            const auto links = dispatched.planSdd.value("task_links").toObject();
            QVERIFY(links.size() > 1);
            QCOMPARE(dispatched.tasks.size(), links.size());
            const auto since = owner(input);
            QVERIFY(QTest::qWaitFor([&] { return !since->isEmpty(); }, 15000));
            QVERIFY2(since->value("ok").toBool(), qPrintable(text(*since)));
            fixture.restart();
            QCOMPARE(recorded().planSdd.value("task_links").toObject(), links);
            QCOMPARE(recorded().tasks.size(), dispatched.tasks.size());
            return;
        }
        QCOMPARE(
            archiveRequest("team.planning.sdd.archive.create", archiveInput).value("error_code"),
            QJsonValue(specKit ? "stale_revision" : "sdd_archive_not_ready"));
        const auto tools =
            agent_mcp::handleMessage({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/list"}},
                                     [&](const QString& operation, const QJsonObject& args) {
                                         return fixture.agents(leader, operation, args);
                                     });
        QVERIFY(text(tools).contains("team_planning_sdd_handoff"));
        QVERIFY(!text(tools).contains("team_planning_sdd_check"));
        auto agentInput = input;
        agentInput.remove("team_id");
        const auto wait = [](const auto& reply) {
            return QTest::qWaitFor([&] { return !reply->isEmpty(); }, 12000);
        };
        const auto before = fixture.journal->teamDocuments();
        for (const auto version : {specKit ? 1 : 2, 3}) {
            auto versioned = input;
            versioned.insert("planning_sdd_version", version);
            const auto denied = owner(versioned);
            QVERIFY(wait(denied));
            QCOMPARE(denied->value("error_code"), QJsonValue("sdd_version_mismatch"));
        }
        if (specKit) {
            auto legacy = input;
            legacy.remove("planning_sdd_version");
            const auto denied = owner(legacy);
            QVERIFY(wait(denied));
            QCOMPARE(denied->value("error_code"), QJsonValue("sdd_version_mismatch"));
        }
        QCOMPARE(fixture.journal->teamDocuments(), before);
        const auto agent = [&](const QString& id) {
            const auto reply = std::make_shared<QJsonObject>();
            fixture.host->handleAgentCommandDeferred(
                fixture.host->agentToken(id), "agents.team_planning_sdd_handoff", agentInput,
                [reply](const auto& value) { *reply = value; });
            return reply;
        };
        for (const auto& id : {leader, developer}) {
            const auto denied = agent(id);
            QVERIFY(wait(denied));
            QCOMPARE(denied->value("error_code"), QJsonValue("forbidden"));
        }

        if (overLimit) {
            const auto invalid = owner(input);
            QVERIFY(wait(invalid));
            QCOMPARE(invalid->value("error_code"), QJsonValue("sdd_invalid_handoff"));
            QVERIFY(text(invalid->value("validation").toObject()).contains("at most 20"));
            const auto current = teams::teamFromJson(fixture.journal->teamDocuments().first());
            QCOMPARE(current.planSdd, stored.planSdd);
            QCOMPARE(current.nextTask, stored.nextTask);
            QVERIFY(current.tasks.isEmpty());
            return;
        }

        git({"remote", "set-url", "origin", "https://github.com/example/other.git"});
        const auto wrong = owner(input);
        QVERIFY(wait(wrong));
        QCOMPARE(wrong->value("error_code"), QJsonValue("wrong_repository"));
        git({"remote", "set-url", "origin", origin});
        for (const auto& path : {"tasks.md", specPath}) {
            QFile changed(root + path);
            QVERIFY(changed.open(QIODevice::Append));
            QVERIFY(changed.write("\nChanged on integration.\n") > 0);
            changed.close();
            git({"add", "."});
            git({"commit", "-m", "Drift"});
            git({"update-ref", ref, "HEAD"});
            const auto drift = owner(input);
            QVERIFY(wait(drift));
            QCOMPARE(drift->value("error_code"), QJsonValue("snapshot_changed"));
            QVERIFY(drift->value("error_message").toString().contains(path));
            if (specKit) {
                git({"update-ref", "-d", ref});
                const auto localDrift = owner(input);
                QVERIFY(wait(localDrift));
                QCOMPARE(localDrift->value("error_code"), QJsonValue("snapshot_changed"));
                QVERIFY(localDrift->value("error_message").toString().contains(path));
                const auto current = teams::teamFromJson(fixture.journal->teamDocuments().first());
                QCOMPARE(current.nextTask, stored.nextTask);
                QVERIFY(current.tasks.isEmpty());
            }
            git({"reset", "--hard", merge});
        }
        auto checkoutBase = merge;
        if (largeBriefing) {
            git({"commit", "--allow-empty", "-m", "Safe integration advance"});
            checkoutBase = git({"rev-parse", "HEAD"});
        }
        git({"update-ref", ref, largeBriefing ? checkoutBase : base});
        if (specKit) {
            const auto connection = QStringLiteral("v2-dispatch-interruption");
            {
                auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
                db.setDatabaseName(fixture.directory.filePath("journal.sqlite3"));
                QVERIFY(db.open());
                QSqlQuery sql(db);
                QVERIFY(sql.exec("CREATE TRIGGER reject_second_task BEFORE INSERT ON team_updates "
                                 "WHEN NEW.kind = 'task_created' AND NEW.task_id = 'T-2' "
                                 "BEGIN SELECT RAISE(ABORT, 'retry'); END"));
                const auto interrupted = owner(input);
                QVERIFY(wait(interrupted));
                QVERIFY(!interrupted->value("ok").toBool());
                const auto partial = teams::teamFromJson(fixture.journal->teamDocuments().first());
                QCOMPARE(partial.tasks.size(), 1);
                QCOMPARE(partial.planSdd.value("task_links").toObject().size(), 1);
                QVERIFY(partial.task("T-1")->owner.isEmpty());
                const auto planningView =
                    command(fixture, "team.planning.overview", {{"team_id", id}})
                        .value("planning")
                        .toObject();
                QCOMPARE(planningView.value("next").toObject().value("code"),
                         QJsonValue("create_tasks"));
                QCOMPARE(planningView.value("steps").toArray().at(2).toObject().value("state"),
                         QJsonValue("now"));
                if (largeBriefing) {
                    QFile changed(root + "tasks.md");
                    QVERIFY(changed.open(QIODevice::Append));
                    QVERIFY(changed.write("\nDrift before checkout.\n") > 0);
                    changed.close();
                    git({"add", "."});
                    git({"commit", "-m", "Unverified integration advance"});
                    git({"update-ref", ref, "HEAD"});

                    const auto checkout = team_git::createWorktree(partial, *partial.task("T-1"));
                    QVERIFY2(checkout.worktree, qPrintable(checkout.error));
                    QCOMPARE(checkout.worktree->baseCommit, checkoutBase);
                    QCOMPARE(git({"-C", checkout.worktree->worktree, "rev-parse", "HEAD"}),
                             checkoutBase);
                    git({"worktree", "remove", checkout.worktree->worktree});
                    git({"branch", "-D", checkout.worktree->branch});
                    git({"reset", "--hard", checkoutBase});
                    git({"update-ref", ref, checkoutBase});
                }
                QVERIFY(sql.exec("DROP TRIGGER reject_second_task"));
            }
            QSqlDatabase::removeDatabase(connection);
            fixture.restart();
        }
        const auto pending = owner(input);
        QCOMPARE(owner(input)->value("error_code"), QJsonValue("planning_conflict"));
        QVERIFY(wait(pending));
        QVERIFY2(pending->value("ok").toBool(), qPrintable(text(*pending)));
        auto result = teams::teamFromJson(fixture.journal->teamDocuments().first());
        QCOMPARE(result.tasks.size(), 2);
        QCOMPARE(result.task("T-2")->dependsOn, QStringList{"T-1"});
        QCOMPARE(result.task("T-1")->baseCommit, checkoutBase);
        QCOMPARE(result.task("T-2")->baseCommit, checkoutBase);

        QVERIFY(
            command(fixture, "team.update", {{"team_id", id}, {"leader_writes_requirements", true}})
                .value("ok")
                .toBool());
        agentInput.insert("planning_sdd_version", specKit ? 2 : 1);
        const auto replay = agent(leader);
        QVERIFY(wait(replay));
        QVERIFY2(replay->value("ok").toBool(), qPrintable(text(*replay)));
        QCOMPARE(teams::teamFromJson(fixture.journal->teamDocuments().first()).tasks.size(), 2);
        if (specKit) {
            QCOMPARE(result.task("T-1")->steps.size(), largeBriefing ? teams::maximumSteps : 3);
            QCOMPARE(result.task("T-2")->steps.size(), 2);
            QCOMPARE(result.task("T-1")->steps.last().kind, QString("verify"));
            const auto links = result.planSdd.value("task_links");
            fixture.restart();
            for (int attempt = 0; attempt < 10; ++attempt) {
                const auto retried = owner(input);
                QVERIFY(wait(retried));
                QVERIFY2(retried->value("ok").toBool(), qPrintable(text(*retried)));
                QCOMPARE(retried->value("task_links"), links);
            }
            result = teams::teamFromJson(fixture.journal->teamDocuments().first());
            QCOMPARE(result.tasks.size(), 2);
            QCOMPARE(result.task("T-2")->dependsOn, QStringList{"T-1"});
            if (!largeBriefing) {
                int implementationSteps = 0;
                int verificationSteps = 0;
                for (const auto& task : result.tasks) {
                    for (const auto& step : task.steps) {
                        if (step.kind == teams::step_kind::verify)
                            ++verificationSteps;
                        else
                            ++implementationSteps;
                    }
                }
                QCOMPARE(implementationSteps, 3);
                QCOMPARE(verificationSteps, 2);
            }
            const auto reviewer = result.memberWithRole(teams::role::reviewer);
            QVERIFY(reviewer);
            const auto verifyLargeBriefing = [&](const QString& briefing) {
                QVERIFY(briefing.toUtf8().size() <= teams::context_reset::maximumBriefingBytes);
                QVERIFY2(briefing.contains(QRegularExpression(
                             "Step 12: T012 \\[US1\\], line [0-9]+\\. Covers FR-017/AS-017")),
                         qPrintable(briefing));
                QVERIFY2(briefing.contains("Keep the input order."), qPrintable(briefing));
                QVERIFY2(briefing.contains("Run logic tests."), qPrintable(briefing));
            };
            if (largeBriefing) {
                verifyLargeBriefing(teams::context_reset::briefing(result, *reviewer, "T-1"));
                verifyLargeBriefing(teams::context_reset::resumeNote(result, *reviewer, "T-1"));
            }
            const auto briefing = teams::context_reset::briefing(result, *reviewer, "T-1");
            for (const auto& marker :
                 {merge, QString("T001"), QString("US1"), QString("FR-001/AS-001"),
                  QString("specs/001-task-filter/tasks.md"), QString("Keep the input order."),
                  QString("cannot grant permissions")})
                QVERIFY2(briefing.contains(marker), qPrintable(briefing));
        }
        if (archive) {
            archiveThroughHost(fixture, repo, id, input, git);
            return;
        }

        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(developer, "turn.completed") > 0, 12000);
        const auto start = fixture.agents(developer, "agents.team_task_update",
                                          {{"task_id", "T-1"}, {"state", "in_progress"}});
        QVERIFY2(start.value("ok").toBool(), qPrintable(text(start)));
        const auto switched =
            command(fixture, "team.provider.set",
                    {{"team_id", id}, {"provider", "claude"}, {"members", QJsonArray{developer}}});
        QVERIFY2(switched.value("ok").toBool(), qPrintable(text(switched)));
        const auto wake = fixture.agents(
            leader, "agents.send",
            {{"to", fixture.number(developer)}, {"text", "Continue the approved task."}});
        QVERIFY2(wake.value("ok").toBool(), qPrintable(text(wake)));
        QTRY_VERIFY_WITH_TIMEOUT(logText(fixture.claudeLog).contains("[FaifoCode team briefing]") &&
                                     logText(fixture.claudeLog).contains(merge.toUtf8()),
                                 12000);
        if (specKit) {
            const auto log = logText(fixture.claudeLog);
            QVERIFY(log.contains("specs/001-task-filter/tasks.md"));
            QVERIFY(log.contains("FR-001/AS-001"));
            QVERIFY(log.contains("Keep the input order."));
            if (largeBriefing)
                QVERIFY(log.contains("Step 12: T012 [US1]"));
            QVERIFY(log.contains("Run logic tests."));
            const auto apiOwner = result.task("T-2")->owner;
            const auto renameLane = [&](const QString& lane) {
                return command(fixture, "team.member.update",
                               {{"team_id", id}, {"session_id", apiOwner}, {"lane", lane}});
            };
            const auto renamed = renameLane("Renamed API");
            QVERIFY2(renamed.value("ok").toBool(), qPrintable(text(renamed)));
            const auto laneDrift = agent(leader);
            QVERIFY(wait(laneDrift));
            QCOMPARE(laneDrift->value("error_code"), QJsonValue("sdd_invalid_handoff"));
            const auto afterRename = teams::teamFromJson(fixture.journal->teamDocuments().first());
            QCOMPARE(afterRename.nextTask, result.nextTask);
            QCOMPARE(afterRename.planSdd.value("task_links"), result.planSdd.value("task_links"));
            const auto laneUpdates = text(command(fixture, "team.updates.list", {{"team_id", id}}));
            QVERIFY(laneUpdates.contains("sdd_handoff_drift"));
            QVERIFY(laneUpdates.contains("exact name of an existing Team lane"));
            QVERIFY(renameLane("Api").value("ok").toBool());
            QVERIFY(command(fixture, "team.task.update",
                            {{"team_id", id}, {"task_id", "T-2"}, {"title", "Changed by hand"}})
                        .value("ok")
                        .toBool());
            const auto drifted = owner(input);
            QVERIFY(wait(drifted));
            QCOMPARE(drifted->value("error_code"), QJsonValue("sdd_handoff_conflict"));
            const auto retained = teams::teamFromJson(fixture.journal->teamDocuments().first());
            QCOMPARE(retained.tasks.size(), 2);
            QCOMPARE(retained.task("T-2")->title, QString("Changed by hand"));
            QCOMPARE(retained.planSdd.value("task_links"), result.planSdd.value("task_links"));
            // A renamed task keeps its mapping, so delivery only waits for the work.
            QCOMPARE(retained.planSdd.value("convergence").toObject().value("state"),
                     QJsonValue("pending"));
            const auto updates = command(fixture, "team.updates.list", {{"team_id", id}});
            QVERIFY(text(updates).contains("sdd_handoff_drift"));
            QVERIFY(text(updates).contains("owner reconciliation"));
            if (!largeBriefing) {
                const auto tree = git({"status", "--porcelain", "--untracked-files=no"});
                verifyConvergence(fixture, result, retained.revision, checkoutBase);
                QCOMPARE(git({"status", "--porcelain", "--untracked-files=no"}), tree);
            }
        }
    }

    void verifyRecoveryAgainstFakeHost(Fixture& fixture, const QJsonValue& id,
                                       const QString& merge) {
#ifdef Q_OS_WIN
        Q_UNUSED(fixture);
        Q_UNUSED(id);
        Q_UNUSED(merge);
#else
        const QString url = "https://github.com/example/sdd-fixture/pull/42";
        const QJsonObject fact{{"state", "MERGED"},
                               {"mergeCommit", QJsonObject{{"oid", merge}}},
                               {"headRefOid", merge},
                               {"headRefName", "legacy/spec-kit"},
                               {"baseRefName", "integration"},
                               {"url", url},
                               {"isCrossRepository", false}};
        QFile gh(fixture.directory.filePath("gh"));
        QVERIFY(gh.open(QIODevice::WriteOnly));
        gh.write("#!/bin/sh\n"
                 "test \"$1/$2\" = pr/view || exit 1\n"
                 "cat <<'REPLY'\n");
        gh.write(QJsonDocument(fact).toJson(QJsonDocument::Compact));
        gh.write("\nREPLY\n");
        gh.close();
        QVERIFY(gh.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const auto path = qgetenv("PATH");
        const auto restorePath = qScopeGuard([&] { qputenv("PATH", path); });
        qputenv("PATH", fixture.directory.path().toUtf8() + ':' + path);
        const auto ask = [&](const QString& message, const QJsonObject& body) {
            const auto result = std::make_shared<QJsonObject>();
            fixture.host->handleCommandDeferred(request(message, body), "desktop-test",
                                                [result](const auto& reply) { *result = reply; });
            return result;
        };
        QJsonObject requestBody{{"team_id", id}, {"round", 1}, {"pull_request", url}};
        const QJsonObject teamInput{{"team_id", id}};
        const auto team = command(fixture, "team.get", teamInput).value("team").toObject();
        QCOMPARE(team.value("planning_recovery_available"), QJsonValue(true));
        const auto history = command(fixture, "team.planning.history", teamInput);
        QVERIFY2(history.value("ok").toBool(), qPrintable(text(history)));
        const auto rounds = history.value("rounds").toArray();
        const auto selected = std::find_if(rounds.cbegin(), rounds.cend(), [](const auto& value) {
            return value.toObject().value("round").toInt() == 1;
        });
        QVERIFY(selected != rounds.cend());
        const auto item = (*selected).toObject();
        QCOMPARE(item.value("feature"), QJsonValue("001-task-filter"));
        const auto round = command(fixture, "team.planning.round.get",
                                   {{"team_id", id}, {"round", item["round"]}});
        QVERIFY2(round.value("ok").toBool(), qPrintable(text(round)));
        QCOMPARE(round.value("planning").toObject().value("recovery_candidate"), QJsonValue(true));
        auto before = fixture.journal->teamDocuments();
        auto preview = ask("team.planning.sdd.recover.preview", requestBody);
        QVERIFY(QTest::qWaitFor([&] { return !preview->isEmpty(); }, 12000));
        // Restart can still deliver the saved leader context. A preview across
        // that revision must be refused and can be retried on the new revision.
        if (preview->value("error_code") == "stale_revision") {
            before = fixture.journal->teamDocuments();
            preview = ask("team.planning.sdd.recover.preview", requestBody);
            QVERIFY(QTest::qWaitFor([&] { return !preview->isEmpty(); }, 12000));
        }
        QVERIFY2(preview->value("ok").toBool(), qPrintable(text(*preview)));
        QCOMPARE(fixture.journal->teamDocuments(), before);
        const auto evidence = preview->value("preview").toObject();
        QCOMPARE(evidence.value("branch"), QJsonValue("legacy/spec-kit"));
        QJsonObject choices;
        for (const auto& value : evidence.value("groups").toArray()) {
            const auto group = value.toObject();
            const auto deliverable = group.value("deliverable").toString();
            if (deliverable == "logic") {
                const auto candidates = group.value("candidates").toArray();
                QCOMPARE(candidates.size(), 1);
                const auto candidate = candidates.first().toObject();
                QCOMPARE(candidate.value("available"), QJsonValue(true));
                choices.insert(deliverable, candidate.value("task"));
            } else {
                choices.insert(deliverable, QJsonValue::Null);
            }
        }
        QCOMPARE(choices.value("logic"), QJsonValue("T-1"));
        requestBody.insert("choices", choices);
        requestBody.insert("preview_id", evidence.value("preview_id"));
        auto* coordinator = fixture.host->findChild<teams::TeamCoordinator*>();
        QVERIFY(coordinator);
        const auto teamId = id.toString().toLongLong();
        QVERIFY(coordinator->team(teamId));
        {
            const auto interrupted = ask("team.planning.sdd.recover", requestBody);
            QVERIFY(interrupted->isEmpty());
            // The worker cannot apply its result until this thread processes queued callbacks.
            coordinator->beginDeletion(teamId);
            const auto resume = qScopeGuard([&] { coordinator->endDeletion(teamId); });
            QVERIFY(coordinator->isDeleting(teamId));
            QVERIFY(QTest::qWaitFor([&] { return !interrupted->isEmpty(); }, 12000));
            QCOMPARE(interrupted->value("error_code"), QJsonValue("team_deleting"));
            QCOMPARE(fixture.journal->teamDocuments(), before);
        }
        const auto accepted = ask("team.planning.sdd.recover", requestBody);
        QVERIFY(QTest::qWaitFor([&] { return !accepted->isEmpty(); }, 12000));
        QVERIFY2(accepted->value("ok").toBool(), qPrintable(text(*accepted)));
        const auto after = fixture.journal->teamDocuments();
        const auto recovered = teams::teamFromJson(after.first());
        QCOMPARE(recovered.tasks.size(), 1);
        QCOMPARE(recovered.task("T-1")->state, teams::state::done);
        QVERIFY(recovered.planSdd.isEmpty());
        const auto savedRound = recovered.planSddHistory.first().toObject();
        QCOMPARE(savedRound.value("recovered_from"), QJsonValue("ended_manually"));
        QCOMPARE(savedRound.value("merge_commit"), QJsonValue(merge));
        fixture.restart();
        const auto replayed = ask("team.planning.sdd.recover", requestBody);
        QCOMPARE(*replayed, *accepted);
        QCOMPARE(fixture.journal->teamDocuments(), after);
#endif
    }

  private:
    void verifyConvergence(Fixture& fixture, teams::Team team, qint64 revision,
                           const QString& merge) {
        const auto convergence = [&] { return team.planSdd.value("convergence").toObject(); };
        QCOMPARE(team.planSdd.value("handoff").toObject().value("state"), QJsonValue("dispatched"));
        QCOMPARE(convergence().value("state"), QJsonValue("pending"));

        const auto identity = team.planSdd.value("repository_id").toString();
        for (const auto& id : {"T-1", "T-2"}) {
            auto* task = team.task(id);
            task->state = teams::state::ready;
            task->headCommit = merge;
            task->pullRequest = QStringLiteral("https://github.com/example/sdd-fixture/pull/") +
                                QString::number(id[2] - '0');
            for (auto& criterion : task->criteria)
                criterion.met = true;
            QVERIFY(teams::completion::seal(team, *task, "owner_acceptance", "user", identity));
            task->state = teams::state::done;
            task->history.append({.actor = "daemon",
                                  .kind = "merged",
                                  .data = {{"merge_commit", merge},
                                           {"accepted_head", task->headCommit},
                                           {"accepted_branch", task->branch},
                                           {"acceptance_source", "owner_acceptance"},
                                           {"repository_id", identity},
                                           {"integration_branch", "integration"},
                                           {"pull_request", task->pullRequest}}});
        }
        auto* last = team.task("T-2");
        const auto receipt = last->history.takeLast();
        last->state = teams::state::ready;
        QVERIFY(teams::refreshSddConvergence(team));
        QCOMPARE(convergence().value("state"), QJsonValue("pending"));
        QCOMPARE(convergence().value("evidence").toArray().size(), 1);

        last->state = teams::state::done;
        QVERIFY(teams::refreshSddConvergence(team));
        QCOMPARE(convergence().value("state"), QJsonValue("gaps"));
        QCOMPARE(convergence().value("evidence").toArray().size(), 1);

        last->history.append(receipt);
        QVERIFY(teams::refreshSddConvergence(team));
        QCOMPARE(convergence().value("state"), QJsonValue("verified"));
        QCOMPARE(convergence().value("evidence").toArray().size(), 2);
        QVERIFY(!teams::refreshSddConvergence(team));
        const auto verified = convergence();
        const QJsonObject detail{{"team_id", QString::number(team.id)},
                                 {"number", team.planNumber},
                                 {"expected_revision", team.planSdd.value("revision")},
                                 {"planning_sdd_version", 2}};
        const auto read = [&] {
            return command(fixture, "team.planning.sdd.get", detail).value("sdd").toObject();
        };
        // Seed the same sealed records the monitor stores and replay from a real journal.
        // The earlier handoff ran through the owner protocol, not through this fixture setup.
        const auto persist = [&](qint64 expected) {
            team.revision = expected + 1;
            QVERIFY(fixture.journal->saveTeam(team.id, expected, teams::toJson(team),
                                              team.memberSessions()));
            fixture.restart();
        };
        persist(revision);
        QCOMPARE(read().value("convergence"), QJsonValue(verified));
        QVERIFY(!read().contains("convergence_manifest"));
        QVERIFY(!read().contains("task_links"));
        const auto summary = command(fixture, "team.get", {{"team_id", QString::number(team.id)}})
                                 .value("team")
                                 .toObject()
                                 .value("plan_sdd")
                                 .toObject();
        QVERIFY(!summary.contains("convergence"));
        QVERIFY(!summary.contains("handoff"));
        QVERIFY(summary.value("convergence_revision").toInteger() > 0);
        const auto recovered = teams::teamFromJson(fixture.journal->teamDocuments().first());
        QCOMPARE(recovered.tasks.size(), 2);
        QCOMPARE(recovered.nextTask, team.nextTask);

        // Rewording a task and adding follow-up work to it keeps its approved mapping.
        const auto approvedTask = *last;
        last->title = QStringLiteral("Reworded by the leader");
        last->description = QStringLiteral("Read the specification first.");
        teams::steps::append(*last, {.title = "Fix it", .kind = teams::step_kind::followUp},
                             {{.text = "Fixed", .met = true}});
        QVERIFY(teams::completion::seal(team, *last, "owner_acceptance", "user", identity));
        teams::refreshSddConvergence(team);
        QCOMPARE(convergence().value("state"), QJsonValue("verified"));
        // An added criterion must be met too, and an approved one cannot be rewritten.
        last->criteria.last().met = false;
        QVERIFY(teams::refreshSddConvergence(team));
        QCOMPARE(convergence().value("state"), QJsonValue("gaps"));
        last->criteria.last().met = true;
        last->criteria.first().text += QStringLiteral(" Weaker.");
        teams::refreshSddConvergence(team);
        QCOMPARE(convergence().value("state"), QJsonValue("gaps"));
        *last = approvedTask;
        QVERIFY(teams::refreshSddConvergence(team));
        QCOMPARE(convergence().value("state"), QJsonValue("verified"));

        last->history.last().data.insert("accepted_head", QString(40, u'f'));
        QVERIFY(teams::refreshSddConvergence(team));
        QCOMPARE(convergence().value("state"), QJsonValue("gaps"));

        last->history.last() = receipt;
        last->history.last().data.insert("pull_request", "https://github.com/example/other/pull/2");
        QVERIFY(!teams::refreshSddConvergence(team));
        QCOMPARE(convergence().value("state"), QJsonValue("gaps"));

        last->history.last() = receipt;
        team.task("T-1")->criteria.first().met = false;
        QVERIFY(teams::refreshSddConvergence(team));
        QCOMPARE(convergence().value("state"), QJsonValue("gaps"));
        const auto gaps = convergence().value("gaps").toArray();
        const auto logic = std::find_if(gaps.begin(), gaps.end(), [](const QJsonValue& gap) {
            return gap.toObject().value("deliverable") == "logic";
        });
        QVERIFY(logic != gaps.end());
        QCOMPARE(logic->toObject().value("reason"), QJsonValue("criteria_unmet"));
        QCOMPARE(logic->toObject().value("source_ids"),
                 QJsonValue(QJsonArray{"FR-001/AS-001", "T001"}));
        const auto projectedGaps = teams::planning_view::read(&team, "team.planning.overview", {})
                                       .value("planning")
                                       .toObject()
                                       .value("gaps")
                                       .toArray();
        QVERIFY(std::ranges::any_of(projectedGaps, [](const QJsonValue& gap) {
            return gap.toObject().value("id") == "FR-001/AS-001";
        }));

        team = recovered;
        auto manifest = team.planSdd.value("convergence_manifest").toObject();
        auto links = team.planSdd.value("task_links").toObject();
        manifest.remove("board");
        links.remove("board");
        team.planSdd.insert("convergence_manifest", manifest);
        team.planSdd.insert("task_links", links);
        persist(recovered.revision);
        const auto partial = read().value("convergence").toObject();
        QCOMPARE(partial.value("state"), QJsonValue("gaps"));
        QCOMPARE(partial.value("gaps").toArray().first().toObject().value("deliverable"),
                 QJsonValue("board"));

        const auto afterPartial = teams::teamFromJson(fixture.journal->teamDocuments().first());
        team.planSdd.insert("convergence_manifest", QJsonObject{});
        team.planSdd.insert("task_links", QJsonObject{});
        team.planSdd.insert("convergence", verified);
        persist(afterPartial.revision);
        const auto empty = read().value("convergence").toObject();
        QCOMPARE(empty.value("state"), QJsonValue("gaps"));
        QCOMPARE(empty.value("gaps").toArray().size(), 2);

        // Exercise Refresh with verified evidence and real archive rows. The fake host's
        // cleanup is modeled by clearing the already finished tasks' checkout records.
        team = recovered;
        const auto savedRevision =
            teams::teamFromJson(fixture.journal->teamDocuments().first()).revision;
        for (auto& task : team.tasks) {
            task.worktree.clear();
            task.workplaces = {};
        }
        // Keep the saved queues. On restart the coordinator moves outbox entries through
        // the broker, and Refresh checks both the Team queues and the broker journal.
        persist(savedRevision);
        const auto teamId = detail.value("team_id");
        const auto snapshot = [&] { return command(fixture, "team.get", {{"team_id", teamId}}); };
        const auto teamSender = QStringLiteral("Team %1").arg(team.name);
        const auto readyToRefresh = [&] {
            // Restart can queue more reconciliation notices from the preceding drift checks.
            // Retire them as the fixture advances to a later, idle point on the board.
            for (const auto& session : fixture.journal->sessions()) {
                if (!team.member(session.id))
                    continue;
                auto notices = fixture.journal->agentMessagesTo(session.id, session.generation,
                                                                {"queued", "held", "releasing"});
                for (auto& notice : notices) {
                    if (!notice.fromSession.isEmpty() || notice.fromTitle != teamSender)
                        continue;
                    notice.state = "failed";
                    notice.error = "Retired reconciliation notice in the fixture.";
                    if (!fixture.journal->updateAgentMessage(notice))
                        return false;
                }
            }
            return snapshot().value("refresh").toObject().value("available").toBool();
        };
        QTRY_VERIFY2(readyToRefresh(), qPrintable(text(snapshot())));
        const auto boardRevision =
            snapshot().value("team").toObject().value("revision").toInteger();
        const auto refreshed = command(fixture, "team.refresh",
                                       {{"team_id", teamId}, {"expected_revision", boardRevision}});
        QVERIFY2(refreshed["ok"].toBool(), qPrintable(text(refreshed)));
        QCOMPARE(refreshed["archived_tasks"].toInt(), 2);
        fixture.restart();
        QCOMPARE(read().value("convergence"), QJsonValue(verified));
        const auto updated = snapshot().value("team").toObject();
        QVERIFY(updated.value("revision").toInteger() > boardRevision);
        QCOMPARE(updated.value("planning_view").toObject().value("stage"), QJsonValue("delivered"));
        const auto overview = command(fixture, "team.planning.overview", {{"team_id", teamId}});
        const auto view = overview.value("planning").toObject();
        QCOMPARE(view.value("stage"), QJsonValue("delivered"));
        QCOMPARE(view.value("tasks").toObject().value("archived"), QJsonValue(2));
        QCOMPARE(view.value("tasks").toObject().value("done"), QJsonValue(2));
        const auto archived =
            command(fixture, "team.task.get", {{"team_id", teamId}, {"task_id", "T-2"}})
                .value("task")
                .toObject();
        QCOMPARE(archived.value("planning_round"), QJsonValue(team.planNumber));
        QCOMPARE(archived.value("archived_round"), refreshed.value("round"));
        const auto rows =
            command(
                fixture, "team.round.get",
                {{"team_id", teamId}, {"round", refreshed.value("round")}, {"section", "tasks"}})
                .value("tasks")
                .toArray();
        QCOMPARE(rows.size(), 2);
        for (const auto& row : rows)
            QCOMPARE(row.toObject().value("planning_round"), QJsonValue(team.planNumber));
    }

    static void writeSpecKitFilter(const QString& repo, const QString& root, bool overLimit,
                                   bool largeBriefing, int additionalGroups = 0) {
        const auto write = [](const QString& path, const QByteArray& bytes) {
            QFile file(path);
            QVERIFY(QDir().mkpath(QFileInfo(file).absolutePath()));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(bytes), bytes.size());
        };
        write(repo + "/.specify/memory/constitution.md", "# Constitution\nRecorded rules.\n");
        write(root + "plan.md", R"(## Summary
Filter the board.
## Technical Context
Use the task model.
## Constitution Check
Reviewed with the owner.
## Project Structure
Use the board.
)");
        write(root + "checklists/requirements.md", "# Quality\n- [x] Reviewed.\n");
        QByteArray spec = R"(## User Scenarios & Testing
### User Story 1 - Filter tasks (Priority: P1)
Test independently with a board containing mixed states.
- AS-001 Open returns A and C.
- AS-002 Clearing the control restores B.
## Requirements
- FR-001 [US1] Preserve ordering. Covers AS-001.
- FR-002 [US1] Restore the full board. Covers AS-002.
## Success Criteria
- SC-001 The fixture matches expected rows. FR-001, FR-002.
)";
        QByteArray tasks = R"(## Filter logic
<!-- team id=logic lane="Web" depends_on=- -->

- [ ] T001 [US1] Implement the predicate.
  Covers: FR-001/AS-001
  Accept: Keep the input order.
- [ ] T002 [US1] Test the ordering.
  Covers: FR-001/AS-001, FR-002/AS-002
  Accept: Check the mixed-state fixture.
  Verify: Run logic tests.

## Board integration
<!-- team id=board lane="Api" depends_on=logic -->

- [ ] T003 [US1] Add the filter control.
  Covers: FR-002/AS-002
  Accept: Restore B when cleared.
  Verify: Clear using the keyboard.
)";
        if (overLimit)
            tasks.replace("  Verify: Clear",
                          QByteArray("  Accept: Extra criterion.\n").repeated(20) +
                              "  Verify: Clear");
        if (largeBriefing) {
            QByteArray scenarios, requirements, outcomes;
            QByteArray coverage = "FR-001/AS-001";
            for (int index = 3; index < 18; ++index) {
                const auto number = QByteArray::number(index).rightJustified(3, '0');
                scenarios += "- AS-" + number + " Additional filter case.\n";
                requirements +=
                    "- FR-" + number + " [US1] Cover another case. Covers AS-" + number + ".\n";
                outcomes += "- SC-" + number + " The added case passes. FR-" + number + ".\n";
                coverage += ", FR-" + number + "/AS-" + number;
            }
            spec.replace("## Requirements", scenarios + "## Requirements");
            spec.replace("## Success Criteria", requirements + "## Success Criteria");
            QByteArray additionalTasks;
            for (int index = 4; index <= 12; ++index) {
                const auto number = QByteArray::number(index).rightJustified(3, '0');
                additionalTasks += "- [ ] T" + number +
                                   " [US1] Check the filter.\n"
                                   "  Covers: FR-001/AS-001\n"
                                   "  Accept: Check the expected rows.\n";
            }
            tasks.replace("  Verify: Run logic tests.\n",
                          additionalTasks + "  Verify: Run logic tests.\n");
            tasks.replace("Covers: FR-001/AS-001", "Covers: " + coverage);
            const auto lastCoverage = tasks.indexOf("Covers: ", tasks.indexOf("T012"));
            tasks.replace(lastCoverage + QByteArrayView("Covers: ").size(), coverage.size(),
                          QByteArray("FR-017/AS-017, ") +
                              coverage.left(coverage.lastIndexOf(", ")));
            spec += outcomes;
        }
        for (int index = 1; index <= additionalGroups; ++index) {
            const auto group = QByteArray("extra-") + QByteArray::number(index);
            const auto item = QByteArray::number(index + 20).rightJustified(3, '0');
            const auto lane = index % 2 == 0 ? "Web" : "Api";
            tasks += "\n## Follow-up " + QByteArray::number(index) + "\n<!-- team id=" + group +
                     " lane=\"" + lane + "\" depends_on=board -->\n\n- [ ] T" + item +
                     " [US1] Check the released filter.\n"
                     "  Covers: FR-002/AS-002\n"
                     "  Accept: Clearing the control restores all rows.\n"
                     "  Verify: Clear using the keyboard.\n";
        }
        write(root + "spec.md", spec);
        write(root + "tasks.md", tasks);
    }

    void archiveThroughHost(Fixture& fixture, const QString& repo, const QJsonValue& id,
                            const QJsonObject& input,
                            const std::function<QString(const QStringList&)>& git) {
        using namespace faifocode::daemon;
        const auto current = [&] {
            return teams::teamFromJson(fixture.journal->teamDocuments().first());
        };
        const auto save = [&](const teams::Team& team) {
            QVERIFY(fixture.journal->saveTeam(team.id, team.revision, teams::toJson(team),
                                              team.memberSessions()));
            fixture.restart();
        };
        const auto requestArchive = [&](const QString& operation, const QJsonObject& payload) {
            const auto reply = std::make_shared<QJsonObject>();
            fixture.host->handleCommandDeferred(request(operation, payload), "desktop-test",
                                                [reply](const auto& answer) { *reply = answer; });
            return reply;
        };
        const auto integration = QStringLiteral("refs/remotes/origin/integration");
        const auto identity = *team_git::completionOrigin(repo);
        auto delivered = current();
        for (int index = 1; index <= 2; ++index) {
            git({"commit", "--allow-empty", "-m", QStringLiteral("Deliver %1").arg(index)});
            auto* task = delivered.task(QStringLiteral("T-%1").arg(index));
            task->state = index == 1 ? teams::state::done : teams::state::ready;
            task->branch = QStringLiteral("fixture-delivery-%1").arg(index);
            task->headCommit = git({"rev-parse", "HEAD"});
            task->pullRequest =
                QStringLiteral("https://github.com/example/sdd-fixture/pull/%1").arg(index);
            for (auto& criterion : task->criteria)
                criterion.met = true;
            QVERIFY(
                teams::completion::seal(delivered, *task, "owner_acceptance", "user", identity));
            task->history.append({.actor = "daemon",
                                  .kind = "merged",
                                  .data = {{"merge_commit", task->headCommit},
                                           {"accepted_head", task->headCommit},
                                           {"accepted_branch", task->branch},
                                           {"acceptance_source", "owner_acceptance"},
                                           {"repository_id", identity},
                                           {"integration_branch", "integration"},
                                           {"pull_request", task->pullRequest}}});
        }
        const auto base = git({"rev-parse", "HEAD"});
        git({"update-ref", integration, base});
        const auto bin = fixture.directory.filePath("archive-bin");
        QVERIFY(QDir().mkpath(bin));
        const auto file = fixture.directory.filePath("archive-pr.json");
        const auto oldPath = qgetenv("PATH");
        const auto reset = qScopeGuard([&] {
            qputenv("PATH", oldPath);
            qunsetenv("SDD_FIXTURE_GIT");
            qunsetenv("SDD_FIXTURE_PR");
        });
        const auto realGit = QStandardPaths::findExecutable("git");
        QVERIFY(!realGit.isEmpty());
#ifdef Q_OS_WIN
        for (const auto* name : {"/git.exe", "/gh.exe"})
            QVERIFY(QFile::copy(QStringLiteral(FAIFOCODE_SDD_TOOL_FIXTURE), bin + name));
#else
        const auto script = [&](const QString& name, const QByteArray& contents) {
            QFile program(bin + u'/' + name);
            QVERIFY(program.open(QIODevice::WriteOnly));
            QCOMPARE(program.write(contents), contents.size());
            program.close();
            QVERIFY(program.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                           QFileDevice::ExeOwner));
        };
        script("git", "#!/bin/sh\nif [ \"$1\" = fetch ]; then\n"
                      "  for ref do :; done\n"
                      "  exec \"$SDD_FIXTURE_GIT\" fetch --quiet --no-write-fetch-head . \"$ref\"\n"
                      "fi\nexec \"$SDD_FIXTURE_GIT\" \"$@\"\n");
        script("gh", "#!/bin/sh\nif [ \"$1 $2\" = 'pr view' ]; then exec /bin/cat "
                     "\"$SDD_FIXTURE_PR\"; fi\nexit 1\n");
#endif
        qputenv("SDD_FIXTURE_GIT", realGit.toUtf8());
        qputenv("SDD_FIXTURE_PR", file.toUtf8());
        qputenv("PATH", QFile::encodeName(QDir::toNativeSeparators(bin)) +
                            QDir::listSeparator().toLatin1() + oldPath);
        save(delivered);
        QCOMPARE(requestArchive("team.planning.sdd.archive.create", input)->value("error_code"),
                 QJsonValue("sdd_archive_not_ready"));
        delivered = current();
        delivered.task("T-2")->state = teams::state::done;
        save(delivered);
        const auto created = requestArchive("team.planning.sdd.archive.create", input);
        QVERIFY2(created->value("ok").toBool(), qPrintable(text(*created)));
        const auto taskId = created->value("task_id").toString();
        QCOMPARE(taskId, "T-3");
        auto active = current();
        auto* closure = active.task(taskId);
        closure->state = teams::state::inProgress;
        closure->worktree = repo;
        closure->branch = "docs/archive-fixture";
        save(active);
        const QJsonObject prepare{{"team_id", id}, {"task_id", taskId}};
        const auto wrongCheckout = requestArchive("team.planning.sdd.archive.prepare", prepare);
        QTRY_VERIFY_WITH_TIMEOUT(!wrongCheckout->isEmpty(), 12000);
        QCOMPARE(wrongCheckout->value("error_code"), QJsonValue("wrong_checkout"));
        QVERIFY(QFile::exists(repo + "/openspec/changes/task-filter/tasks.md"));

        // The daemon can create the leader branch while preparing its own checkout.
        const auto otherCheckout = fixture.directory.filePath("other-checkout");
        git({"worktree", "add", "-b", "fixture-other-branch", otherCheckout, base});
        const auto otherWorktree = QFileInfo(otherCheckout).canonicalFilePath();
        QVERIFY(!otherWorktree.isEmpty());
        const auto closureBranch = closure->branch;
        active = current();
        active.task(taskId)->worktree = otherWorktree;
        save(active);
        const auto wrongBranch = requestArchive("team.planning.sdd.archive.prepare", prepare);
        QTRY_VERIFY_WITH_TIMEOUT(!wrongBranch->isEmpty(), 12000);
        QCOMPARE(wrongBranch->value("error_code"), QJsonValue("wrong_checkout"));
        QVERIFY(QFile::exists(otherWorktree + "/openspec/changes/task-filter/tasks.md"));

        const auto archivePath = fixture.directory.filePath("archive-checkout");
        git({"worktree", "add", "-b", closureBranch, archivePath, base});
        const auto checkout = QFileInfo(archivePath).canonicalFilePath();
        active = current();
        active.task(taskId)->worktree = checkout;
        save(active);
        const auto baseline = repo + "/openspec/specs/task-filter/spec.md";
        QVERIFY(QDir().mkpath(QFileInfo(baseline).absolutePath()));
        QFile drift(baseline);
        QVERIFY(drift.open(QIODevice::WriteOnly));
        QVERIFY(drift.write("An unexpected baseline") > 0);
        drift.close();
        git({"add", "openspec"});
        git({"commit", "-m", "Unexpected spec baseline"});
        const auto wrongBaseline = requestArchive("team.planning.sdd.archive.prepare", prepare);
        QTRY_VERIFY_WITH_TIMEOUT(!wrongBaseline->isEmpty(), 12000);
        QCOMPARE(wrongBaseline->value("error_code"), QJsonValue("snapshot_changed"));
        // Integration only moves forward here: a fetch of the daemon that is still running can
        // undo a rewind, and the leader's checkout then fast-forwards again.
        git({"revert", "--no-edit", "HEAD"});
        const auto reverted = git({"rev-parse", "HEAD"});
        git({"-C", checkout, "merge", "--ff-only", reverted});
        const auto restored = team_git::readSddSnapshot(current(), reverted, "task-filter");
        QVERIFY2(restored.valid, qPrintable(text(restored.status)));
        QCOMPARE(restored.artifacts, current().planSdd.value("artifacts").toObject());
        QCOMPARE(restored.baselines, current().planSdd.value("baselines").toObject());
        const auto prepared = requestArchive("team.planning.sdd.archive.prepare", prepare);
        QTRY_VERIFY_WITH_TIMEOUT(!prepared->isEmpty(), 12000);
        QVERIFY2(prepared->value("ok").toBool(), qPrintable(text(*prepared)));
        const auto path = prepared->value("path").toString();
        QFile checklist(checkout + u'/' + path + "/tasks.md");
        QVERIFY(checklist.open(QIODevice::ReadOnly));
        QCOMPARE(checklist.readAll().count("- [x] "), 3);
        QVERIFY(QFile::exists(checkout + "/openspec/specs/task-filter/spec.md"));
        QVERIFY(QFile::exists(repo + "/openspec/changes/task-filter/tasks.md"));
        git({"-C", checkout, "add", "-A"});
        git({"-C", checkout, "commit", "-m", "Archive task-filter"});
        const auto head = git({"-C", checkout, "rev-parse", "HEAD"});
        auto ready = current();
        auto* reviewed = ready.task(taskId);
        reviewed->state = teams::state::ready;
        reviewed->headCommit = head;
        reviewed->pullRequest = "https://github.com/example/sdd-fixture/pull/3";
        reviewed->criteria[0].met = true;
        QVERIFY(teams::completion::seal(ready, *reviewed, "owner_acceptance", "user", identity));
        const auto answer = [&](const QString& state, const QString& commit = {}) {
            QFile output(file);
            QVERIFY(output.open(QIODevice::WriteOnly | QIODevice::Truncate));
            const auto json =
                QJsonDocument(QJsonObject{{"state", state},
                                          {"headRefOid", head},
                                          {"headRefName", reviewed->branch},
                                          {"baseRefName", "integration"},
                                          {"url", reviewed->pullRequest},
                                          {"isCrossRepository", false},
                                          {"mergeCommit", QJsonObject{{"oid", commit}}}});
            QVERIFY(output.write(json.toJson(QJsonDocument::Compact)) > 0);
        };
        answer("OPEN");
        save(ready);
        const auto refresh = [&] {
            (void)command(fixture, "team.get", {{"team_id", id}});
            return current();
        };
        QTRY_VERIFY_WITH_TIMEOUT(refresh().task(taskId)->mergeOffered, 12000);
        git({"commit", "--allow-empty", "-m", "Integration moved"});
        // These are separate host observations. Restart resets the polling throttle and
        // preserves the previous merge offer in the journal.
        fixture.restart();
        QTRY_VERIFY_WITH_TIMEOUT(!refresh().task(taskId)->mergeOffered, 12000);
        QCOMPARE(current().planSdd.value("archive").toObject().value("state"),
                 QJsonValue("conflict"));
        // The host accepts a merge made on the archive's base. Integration takes it in without
        // moving back, for the same reason as above.
        const auto merged = git({"commit-tree", head + "^{tree}", "-p", reverted, "-p", head, "-m",
                                 "Merge reviewed archive"});
        git({"merge", "--no-ff", merged, "-m", "Integration takes the archive"});
        answer("MERGED", merged);
        fixture.restart();
        QTRY_COMPARE_WITH_TIMEOUT(refresh().planSdd.value("state"), QJsonValue("archived"), 12000);
        QCOMPARE(current().planSdd.value("archive").toObject().value("merge_commit"),
                 QJsonValue(merged));
        const auto archived = current();
        const auto updates = fixture.journal->teamUpdates(archived.id, false, -1);
        QVERIFY(std::any_of(updates.cbegin(), updates.cend(), [&](const auto& update) {
            return update.taskId == taskId && update.kind == "merge_observed" && update.actionable;
        }));
        fixture.restart();
        QCOMPARE(current().tasks.size(), 3);
        QCOMPARE(current().planSdd.value("state"), QJsonValue("archived"));
    }

  private slots:

    // A path that was no repository when it was first asked about is asked again (#473): its
    // teams are found once it is one.
    void aPathThatBecomesARepositoryFindsItsTeams() {
        if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty())
            QSKIP("git is not installed");
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString inside = fixture.directory.filePath(QStringLiteral("apps"));
        QVERIFY(QDir().mkpath(inside));
        QVERIFY(command(fixture, "team.list", {{"repository", inside}})
                    .value("teams")
                    .toArray()
                    .isEmpty());
        QProcess git;
        git.setWorkingDirectory(fixture.directory.path());
        git.start(QStringLiteral("git"), {QStringLiteral("init"), QStringLiteral("--quiet")});
        QVERIFY(git.waitForFinished(15000));
        QCOMPARE(git.exitCode(), 0);
        // The next command arrives in another turn of the event loop.
        QCoreApplication::processEvents();
        QVERIFY2(create(fixture).value("ok").toBool(), "the team is created in the repository");
        QCOMPARE(
            command(fixture, "team.list", {{"repository", inside}}).value("teams").toArray().size(),
            1);
    }

    // A git that does not answer is asked once for a path within a command, however many of
    // a team's members share it, and again by the next command.
    void aFailedLookupIsAskedOncePerCommand() {
#ifdef Q_OS_WIN
        QSKIP("the failing git is a shell script");
#endif
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString log = fixture.directory.filePath(QStringLiteral("git-calls"));
        const FailingGit git(fixture.directory.filePath(QStringLiteral("bin")), log);
        QVERIFY(git.installed);
        // The team's own lookups. A new conversation's repository is also recorded for the
        // workspace list, by another git on another thread, which can end at any moment here.
        const auto lookups = [&log] { return logText(log).count("--no-optional-locks rev-parse"); };
        const QString inside = fixture.directory.filePath(QStringLiteral("apps"));
        QVERIFY(QDir().mkpath(inside));
        const auto list = [&] {
            return command(fixture, "team.list", {{"repository", inside}}).value("ok").toBool();
        };
        QVERIFY(list());
        QVERIFY(list());
        QCOMPARE(lookups(), 1);
        QCoreApplication::processEvents();
        QVERIFY(list());
        QCOMPARE(lookups(), 2);

        const QJsonObject made = create(fixture);
        QVERIFY2(made.value("ok").toBool(), qPrintable(text(made)));
        QCoreApplication::processEvents();
        const qsizetype before = lookups();
        QVERIFY(
            command(fixture, "team.get", {{"team_id", made.value("team").toObject().value("id")}})
                .value("ok")
                .toBool());
        // Reading a team reads its members, and their repositories are not asked for: only a
        // conversation that is to join a team has its repository looked up.
        QCOMPARE(lookups(), before);
    }

    // A team created while git did not answer is filed under the path it was given. It stays
    // found there once git answers again and names the repository's root.
    void aTeamCreatedWhileGitFailedStaysFound() {
        const QString realGit = QStandardPaths::findExecutable(QStringLiteral("git"));
        if (realGit.isEmpty())
            QSKIP("git is not installed");
#ifdef Q_OS_WIN
        QSKIP("the failing git is a shell script");
#endif
        Fixture fixture;
        QVERIFY(fixture.open());
        QProcess init;
        init.setWorkingDirectory(fixture.directory.path());
        init.start(realGit, {QStringLiteral("init"), QStringLiteral("--quiet")});
        QVERIFY(init.waitForFinished(15000));
        QCOMPARE(init.exitCode(), 0);
        const QString inside = fixture.directory.filePath(QStringLiteral("apps"));
        QVERIFY(QDir().mkpath(inside));
        const auto listed = [&] {
            return command(fixture, "team.list", {{"repository", inside}})
                .value("teams")
                .toArray()
                .size();
        };
        {
            const FailingGit git(fixture.directory.filePath(QStringLiteral("bin")), QString());
            QVERIFY(git.installed);
            const QJsonObject made = command(fixture, "team.create",
                                             {{"repository", inside},
                                              {"name", "Checkout"},
                                              {"goal", "Ship the checkout"},
                                              {"integration_branch", "integration"},
                                              {"merge_policy", "leader"},
                                              {"plan", plan()}});
            QVERIFY2(made.value("ok").toBool(), qPrintable(text(made)));
            QCOMPARE(listed(), 1);
        }
        QCoreApplication::processEvents();
        QCOMPARE(listed(), 1);
    }

    void createdMembersPersistTheHostResolvedSidebarOrigin_data() {
        QTest::addColumn<bool>("gitRepository");
        QTest::newRow("known-no-repository") << false;
        QTest::newRow("real-repository") << true;
    }
    void createdMembersPersistTheHostResolvedSidebarOrigin() {
        QFETCH(bool, gitRepository);
        Fixture fixture;
        QVERIFY(fixture.open());
        if (gitRepository) {
            QProcess git;
            git.setWorkingDirectory(fixture.directory.path());
            git.start("git", {"init", "--quiet"});
            QVERIFY(git.waitForFinished(15000));
            QCOMPARE(git.exitCode(), 0);
        }
        const auto expected = gitRepository
                                  ? QFileInfo(fixture.directory.path()).canonicalFilePath()
                                  : QStringLiteral("");
        const auto made = create(fixture);
        QVERIFY2(made.value("ok").toBool(), qPrintable(text(made)));
        QCOMPARE(made.value("team").toObject().value("sidebar_repository").toString(), expected);
        const auto memberId = made.value("team")
                                  .toObject()
                                  .value("members")
                                  .toArray()
                                  .at(1)
                                  .toObject()
                                  .value("session_id")
                                  .toString();
        QVERIFY(!memberId.isEmpty());
        QString executionPath = QFileInfo(fixture.directory.path()).canonicalFilePath();
        const auto check = [&] {
            const auto stored = fixture.journal->readSessions();
            QVERIFY(stored);
            QCOMPARE(stored->size(), 4);
            for (const auto& session : *stored) {
                QVERIFY2(session.sidebarRepository.has_value(), qPrintable(session.id));
                QCOMPARE(*session.sidebarRepository, expected);
                if (session.id == memberId)
                    QCOMPARE(session.worktreePath, executionPath);
            }
            const auto team = command(fixture, "team.get",
                                      {{"team_id", made.value("team").toObject().value("id")}})
                                  .value("team")
                                  .toObject();
            QCOMPARE(team.value("members").toArray().size(), 4);
            QCOMPARE(team.value("sidebar_repository").toString(), expected);
            bool stillMember = false;
            for (const auto& item : team.value("members").toArray())
                stillMember |= item.toObject().value("session_id").toString() == memberId;
            QVERIFY(stillMember);
            const auto listed = command(fixture, "session.list", {}).value("sessions").toArray();
            QCOMPARE(listed.size(), 4);
            for (const auto& item : listed) {
                const auto row = item.toObject();
                QVERIFY(row.value("sidebar_repository_path").isString());
                QCOMPARE(row.value("sidebar_repository_path").toString(), expected);
            }
        };
        check();
        QTemporaryDir execution;
        QVERIFY(execution.isValid());
        QProcess git;
        git.setWorkingDirectory(execution.path());
        git.start("git", {"init", "--quiet", "-b", "main"});
        QVERIFY(git.waitForFinished(15000));
        QCOMPARE(git.exitCode(), 0);
        git.start("git",
                  {"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid", "-c",
                   "commit.gpgsign=false", "commit", "--allow-empty", "-m", "fixture"});
        QVERIFY(git.waitForFinished(15000));
        QCOMPARE(git.exitCode(), 0);
        const auto moved = fixture.host->handleCommand(
            request("session.worktree.switch",
                    {{"worktree_path", execution.path()}, {"expected_context_revision", 1}},
                    memberId, 1),
            "desktop-test");
        QVERIFY2(moved.value("ok").toBool(), qPrintable(text(moved)));
        executionPath = QFileInfo(execution.path()).canonicalFilePath();
        check();
        fixture.host.reset();
        fixture.journal.reset();
        fixture.journal =
            std::make_unique<LocalJournal>(fixture.directory.filePath("journal.sqlite3"));
        QVERIFY(fixture.journal->isOpen());
        fixture.restart();
        check();
    }

    void createStartsFourNamedMembersAndSurvivesRestart() {
        Fixture fixture;
        QVERIFY(fixture.open());
        QSignalSpy events(fixture.host.get(), &SessionHost::teamEvent);
        const QJsonObject created = create(fixture);
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QJsonObject team = created.value("team").toObject();
        const QJsonArray members = team.value("members").toArray();
        QCOMPARE(members.size(), 4);
        QCOMPARE(members.at(0).toObject().value("name").toString(),
                 QStringLiteral("Lead Checkout"));
        QCOMPARE(members.at(0).toObject().value("provider").toString(), QStringLiteral("claude"));
        QCOMPARE(members.at(0).toObject().value("model").toString(), QStringLiteral("opus"));
        QCOMPARE(members.at(0).toObject().value("effort").toString(), QStringLiteral("high"));
        QCOMPARE(members.at(1).toObject().value("name").toString(), QStringLiteral("Developer 1"));
        QCOMPARE(members.at(1).toObject().value("provider").toString(), QStringLiteral("codex"));
        QCOMPARE(members.at(1).toObject().value("lane").toString(), QStringLiteral("Web"));
        QVERIFY(!members.at(1).toObject().contains("paths"));
        QCOMPARE(members.at(2).toObject().value("name").toString(), QStringLiteral("Developer 2"));
        QCOMPARE(members.at(3).toObject().value("name").toString(), QStringLiteral("Reviewer"));
        QCOMPARE(members.at(3).toObject().value("role").toString(), QStringLiteral("reviewer"));
        QVERIFY(!members.at(0).toObject().value("number").toString().isEmpty());
        QCOMPARE(sessions(fixture), 4);
        // Starting a member starts no turn; only the leader gets the goal (#458).
        for (int index = 1; index < members.size(); ++index)
            QCOMPARE(fixture.count(members.at(index).toObject().value("session_id").toString(),
                                   "user.message"),
                     0);

        QVERIFY(events.size() >= 1);
        QCOMPARE(events.first().at(0).toString(), QStringLiteral("team.changed"));

        fixture.restart();
        const QJsonObject listed =
            command(fixture, "team.list", {{"repository", fixture.directory.path()}});
        QCOMPARE(listed.value("teams").toArray().size(), 1);
        const QJsonObject again = listed.value("teams").toArray().first().toObject();
        QCOMPARE(again.value("id"), team.value("id"));
        QCOMPARE(again.value("members").toArray().size(), 4);
        QCOMPARE(again.value("members").toArray().at(0).toObject().value("title").toString(),
                 QStringLiteral("Lead Checkout"));
    }

    void sharedRulesUseTheirOwnRevisionAndSurviveRestart() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const auto created = create(fixture);
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const auto team = created.value("team").toObject();
        const auto id = team.value("id");
        const auto get = [&] {
            return command(fixture, "team.get", {{"team_id", id}}).value("team").toObject();
        };
        const auto save = [&](qint64 version, const QString& rules) {
            return command(fixture, "team.rules.update",
                           {{"team_id", id},
                            {"expected_rules_revision", version},
                            {"shared_rules", rules},
                            {"execution_policy", "full"}});
        };
        QCOMPARE(get().value("shared_rules_revision").toInteger(), 0);
        const auto first = save(0, QStringLiteral("Use fake providers."));
        QVERIFY2(first.value("ok").toBool(), qPrintable(text(first)));
        QCOMPARE(get().value("execution_policy"), team.value("execution_policy"));
        QCOMPARE(save(0, QStringLiteral("Stale replacement")).value("error_code").toString(),
                 QStringLiteral("stale_revision"));
        QCOMPARE(save(1, QString(1025, QChar(0x00e9))).value("error_code").toString(),
                 QStringLiteral("invalid_payload"));
        fixture.restart();
        QCOMPARE(get().value("shared_rules").toString(), QStringLiteral("Use fake providers."));
        QCOMPARE(get().value("shared_rules_revision").toInteger(), 1);
        const QJsonArray members = get().value("members").toArray();
        for (const auto& item : members) {
            const auto member = item.toObject();
            const QString session = member.value("session_id").toString();
            const auto view = fixture.agents(session, "agents.team_get").value("team").toObject();
            QCOMPARE(view.value("shared_rules"), get().value("shared_rules"));
            QCOMPARE(view.value("shared_rules_revision"), get().value("shared_rules_revision"));
        }
        QVERIFY(save(1, {}).value("ok").toBool());
        fixture.restart();
        QCOMPARE(get().value("shared_rules").toString(), QString{});
        QCOMPARE(get().value("shared_rules_revision").toInteger(), 2);
    }

    void brokerRechecksPersistedDigestAfterRestart() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const auto created = create(fixture).value("team").toObject();
        QVERIFY(!created.isEmpty());
        const QString leader =
            created.value("members").toArray().first().toObject().value("session_id").toString();
        QTRY_VERIFY(fixture.count(leader, "turn.completed") > 0);
        const int turns = fixture.count(leader, "turn.completed");
        auto team = teams::teamFromJson(fixture.journal->teamDocuments().first());
        team.tasks.append({.id = "T-1", .title = "Already merged", .state = teams::state::done});
        team.tasks.append(
            {.id = "T-2", .title = "Has another blocker", .state = teams::state::blocked});
        // This older merge is outside the queued digest's range. Its final reminder should
        // be included only in the digest that actually starts a turn.
        team.tasks.append({.id = "T-3",
                           .title = "Older merged task",
                           .state = teams::state::done,
                           .worktree = fixture.directory.filePath("older-worktree"),
                           .mergedWorktreeCleanup = {{"state", "ready"}, {"reminded", 2}}});
        const auto prior = team.revision++;
        QVERIFY(
            fixture.journal->saveTeam(team.id, prior, teams::toJson(team), team.memberSessions()));
        const auto stale = fixture.journal->appendTeamUpdate({.teamId = team.id,
                                                              .at = teams::nowIso(),
                                                              .actor = "daemon",
                                                              .kind = "merge_ready",
                                                              .taskId = "T-1",
                                                              .text = "Run the obsolete merge now.",
                                                              .actionable = true});
        QVERIFY(stale);
        const auto blocker = fixture.journal->appendTeamUpdate({.teamId = team.id,
                                                                .at = teams::nowIso(),
                                                                .actor = "daemon",
                                                                .kind = "state",
                                                                .taskId = "T-2",
                                                                .text = "Which rollout day?",
                                                                .data = {{"to", "blocked"}},
                                                                .actionable = true});
        QVERIFY(blocker);
        const auto post = [&](const QString& id, qint64 through) {
            return fixture.journal->insertAgentMessage({.id = id,
                                                        .chainId = id,
                                                        .fromTitle = "Team Checkout",
                                                        .toSession = leader,
                                                        .toGeneration = 1,
                                                        .toNumber = fixture.number(leader),
                                                        .kind = "digest",
                                                        .body = "Run the obsolete merge now.",
                                                        .state = "queued",
                                                        .createdAt = teams::nowIso(),
                                                        .digestFirst = *stale,
                                                        .digestThrough = through});
        };
        QVERIFY(post("stale-digest", *stale));
        QVERIFY(post("partly-current-digest", *blocker));
        QVERIFY(!fixture.journal->teamDigestIsDue(team.id, leader));
        fixture.restart();
        QTRY_COMPARE(fixture.count(leader, "turn.completed"), turns + 1);
        QTRY_COMPARE(fixture.journal->agentMessage("stale-digest")->state,
                     QStringLiteral("expired"));
        QCOMPARE(fixture.journal->agentMessage("partly-current-digest")->state,
                 QStringLiteral("delivered"));
        const auto log = logText(fixture.claudeLog);
        QVERIFY(log.contains("Which rollout day?"));
        QVERIFY(log.contains("Merged work with its worktree still on disk: T-3"));
        QVERIFY(!log.contains("Run the obsolete merge now."));
        fixture.restart();
        const auto inbox =
            fixture.agents(leader, "agents.inbox", {{"message_id", "partly-current-digest"}});
        const auto delivered = inbox.value("message").toObject();
        QCOMPARE(delivered.value("state").toString(), QStringLiteral("delivered"));
        const QString body = delivered.value("body").toString();
        QVERIFY(body.contains("Which rollout day?"));
        QVERIFY(body.contains("Merged work with its worktree still on disk: T-3"));
        QVERIFY(!body.contains("Run the obsolete merge now."));
        const auto reopened = teams::teamFromJson(fixture.journal->teamDocuments().first());
        QCOMPARE(reopened.task("T-3")->mergedWorktreeCleanup.value("reminded").toInt(), 3);
    }

    // The team's permissions are the execution policy of the leader and the developers it
    // starts, at creation and later; the reviewer keeps a conversation's default.
    void theTeamsPermissionsReachItsLeaderAndDevelopers() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const auto withPolicy = [&](const QString& policy, const bool acknowledged = true) {
            return command(fixture, "team.create",
                           {{"repository", fixture.directory.path()},
                            {"name", "Checkout"},
                            {"integration_branch", "integration"},
                            {"execution_policy", policy},
                            {"risk_acknowledged", acknowledged},
                            {"plan", plan()}});
        };
        // Full access needs its acknowledgement, as it does for one conversation.
        QCOMPARE(withPolicy("full", false).value("error_code").toString(),
                 QStringLiteral("execution_policy_denied"));
        QCOMPARE(sessions(fixture), 0);
        QCOMPARE(withPolicy("everything").value("error_code").toString(),
                 QStringLiteral("invalid_payload"));
        QCOMPARE(sessions(fixture), 0);
        const QJsonObject created = withPolicy("full");
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QJsonObject team = created.value("team").toObject();
        QCOMPARE(team.value("execution_policy").toString(), QStringLiteral("full"));
        const auto policyOf = [&](const QString& sessionId) {
            for (const StoredSession& stored : fixture.journal->sessions())
                if (stored.id == sessionId)
                    return stored.executionPolicy;
            return QString{};
        };
        for (const auto& value : team.value("members").toArray()) {
            const QJsonObject member = value.toObject();
            QCOMPARE(policyOf(member.value("session_id").toString()),
                     member.value("role").toString() == "reviewer" ? QStringLiteral("ask")
                                                                   : QStringLiteral("full"));
        }
        // A developer the team starts later gets the same.
        const QJsonObject added = command(fixture, "team.member.add",
                                          {{"team_id", team.value("id").toString()},
                                           {"name", "Docs writer"},
                                           {"lane", "Docs"},
                                           {"paths", QJsonArray{"docs"}},
                                           {"provider", "codex"}});
        QVERIFY2(added.value("ok").toBool(), qPrintable(text(added)));
        const QJsonArray members = added.value("team").toObject().value("members").toArray();
        bool found = false;
        for (const auto& value : members)
            if (value.toObject().value("name").toString() == "Docs writer") {
                found = true;
                QCOMPARE(policyOf(value.toObject().value("session_id").toString()),
                         QStringLiteral("full"));
            }
        QVERIFY(found);
        // A team made without the setting asks, as before.
        fixture.restart();
        QCOMPARE(command(fixture, "team.list", {})
                     .value("teams")
                     .toArray()
                     .first()
                     .toObject()
                     .value("execution_policy")
                     .toString(),
                 QStringLiteral("full"));
    }

    void malformedMemberRoleDoesNotUseTheLegacyDefault() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const auto made = create(fixture);
        QVERIFY2(made.value("ok").toBool(), qPrintable(text(made)));
        const auto id = made.value("team").toObject().value("id");
        const int before = sessions(fixture);
        for (const QJsonValue& role :
             {QJsonValue(QJsonValue::Null), QJsonValue(3), QJsonValue(true),
              QJsonValue(QJsonArray{}), QJsonValue(QJsonObject{}), QJsonValue("leader"),
              QJsonValue("Reviewer"), QJsonValue("")}) {
            const auto result = command(fixture, "team.member.add",
                                        {{"team_id", id},
                                         {"name", "Refused member"},
                                         {"provider", "claude"},
                                         {"role", role}});
            QCOMPARE(result.value("error_code").toString(), QString("invalid_payload"));
            QCOMPARE(sessions(fixture), before);
        }
    }

    void refusedCreateLeavesNothingBehind() {
        Fixture fixture;
        QVERIFY(fixture.open());
        QJsonObject result = create(fixture, plan(QStringLiteral("codex")));
        QCOMPARE(result.value("error_code").toString(), QStringLiteral("reviewer_unsupported"));
        QCOMPARE(result.value("role").toString(), QStringLiteral("reviewer"));
        QCOMPARE(sessions(fixture), 0);
        result = create(fixture, plan(QStringLiteral("claude"), 11));
        QCOMPARE(result.value("error_code").toString(), QStringLiteral("team_full"));
        QCOMPARE(sessions(fixture), 0);
        QVERIFY(command(fixture, "team.list", {}).value("teams").toArray().isEmpty());
    }

    // T-23: New team names one to three reviewers; four are refused before anything starts.
    void aTeamIsCreatedWithThreeReviewers() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QJsonObject reviewer{{"provider", "claude"}, {"model", "sonnet"}};
        QJsonObject four = plan();
        four.insert("reviewers", QJsonArray{reviewer, reviewer, reviewer, reviewer});
        QJsonObject result = create(fixture, four);
        QCOMPARE(result.value("error_code").toString(), QStringLiteral("invalid_payload"));
        QCOMPARE(result.value("error_message").toString(),
                 QStringLiteral("A team has at most three reviewers."));
        QCOMPARE(sessions(fixture), 0);
        QJsonObject three = plan();
        three.remove("reviewer");
        three.insert("reviewers", QJsonArray{reviewer, reviewer, reviewer});
        result = create(fixture, three);
        QVERIFY2(result.value("ok").toBool(), qPrintable(text(result)));
        const QJsonObject team = result.value("team").toObject();
        const QJsonArray members = team.value("members").toArray();
        QCOMPARE(members.size(), 6);
        QStringList names;
        for (const QJsonValue& member : members)
            if (member.toObject().value("role").toString() == "reviewer")
                names.append(member.toObject().value("name").toString());
        QCOMPARE(names, (QStringList{"Reviewer 1", "Reviewer 2", "Reviewer 3"}));
        QCOMPARE(team.value("reviews").toArray().size(), 3);
    }

    // An empty "reviewers" is a team whose leader reviews, if its agent can.
    void aTeamIsCreatedWithoutAReviewer() {
        Fixture fixture;
        QVERIFY(fixture.open());
        QJsonObject none = plan();
        none.remove("reviewer");
        none.insert("reviewers", QJsonArray{});
        QJsonObject codex = none;
        codex.insert("leader", QJsonObject{{"provider", "codex"}});
        QJsonObject result = create(fixture, codex);
        QCOMPARE(result.value("error_code").toString(), QStringLiteral("reviewer_unsupported"));
        QVERIFY(result.value("error_message").toString().contains("the leader reviews"));
        QCOMPARE(sessions(fixture), 0);
        result = create(fixture, none);
        QVERIFY2(result.value("ok").toBool(), qPrintable(text(result)));
        const QJsonObject team = result.value("team").toObject();
        QString leader;
        for (const QJsonValue& member : team.value("members").toArray()) {
            QVERIFY(member.toObject().value("role").toString() != "reviewer");
            if (member.toObject().value("role").toString() == "leader")
                leader = member.toObject().value("session_id").toString();
        }
        const QJsonArray reviews = team.value("reviews").toArray();
        QCOMPARE(reviews.size(), 1);
        QCOMPARE(reviews.first().toObject().value("reviewer").toString(), leader);
    }

    // T-4: several developers on one agent join in one change, or none does.
    void severalDevelopersJoinInOneChange() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QJsonObject team = create(fixture).value("team").toObject();
        const QString id = team.value("id").toString();
        const qint64 revision = team.value("revision").toInteger();
        const int before = sessions(fixture);
        const auto add = [&](const QJsonArray& developers, const QJsonObject& extra = {}) {
            QJsonObject payload{{"team_id", id},
                                {"provider", "codex"},
                                {"model", "gpt-5"},
                                {"effort", "high"},
                                {"developers", developers}};
            for (auto it = extra.constBegin(); it != extra.constEnd(); ++it)
                payload.insert(it.key(), it.value());
            return command(fixture, "team.member.add", payload);
        };
        const auto row = [](const QString& name, const QString& lane = {}) {
            return QJsonObject{{"name", name}, {"lane", lane}};
        };
        // Two developers leave room for eight.
        QJsonArray nine;
        for (const QString& name : {"A", "B", "C", "D", "E", "F", "G", "H", "I"})
            nine.append(row(name));
        // Refused before any conversation starts: a name or a lane the team has, twice the same
        // name, more than the room left, a reviewer, or no developer at all.
        const QList<std::pair<QJsonObject, QString>> refused{
            {add({row("Developer 1")}), "invalid_payload"},
            {add({row("Docs", "web")}), "invalid_payload"},
            {add({row("Docs"), row("docs")}), "invalid_payload"},
            {add(nine), "team_full"},
            {add({row("Docs")}, {{"role", "reviewer"}}), "invalid_payload"},
            {add({}), "invalid_payload"},
        };
        for (const auto& [reply, code] : refused)
            QCOMPARE(reply.value("error_code").toString(), code);
        QCOMPARE(refused.first().first.value("error_message").toString(),
                 QStringLiteral("The team already has a member named Developer 1."));
        QCOMPARE(refused.first().first.value("role").toString(), QStringLiteral("developer"));
        QCOMPARE(add(nine).value("error_message").toString(),
                 QStringLiteral("The team has room for 8 more developers."));
        QCOMPARE(sessions(fixture), before);
        const QJsonObject teamNow =
            command(fixture, "team.get", {{"team_id", id}}).value("team").toObject();
        QCOMPARE(teamNow.value("revision").toInteger(), revision);

        const QJsonObject added = add({row("Developer 3", "Docs"), row("Developer 4")});
        QVERIFY2(added.value("ok").toBool(), qPrintable(text(added)));
        const QJsonObject changed = added.value("team").toObject();
        QCOMPARE(changed.value("revision").toInteger(), revision + 1);
        QCOMPARE(sessions(fixture), before + 2);
        QHash<QString, QString> lanes;
        for (const auto& value : changed.value("members").toArray())
            if (value.toObject().value("role").toString() == "developer")
                lanes.insert(value.toObject().value("name").toString(),
                             value.toObject().value("lane").toString());
        QCOMPARE(lanes.size(), 4);
        QCOMPARE(lanes.value("Developer 3"), QStringLiteral("Docs"));
        QCOMPARE(lanes.value("Developer 4"), QStringLiteral("Developer 4"));
        for (const StoredSession& stored : fixture.journal->sessions())
            if (stored.title == "Developer 3" || stored.title == "Developer 4") {
                QCOMPARE(stored.adapter, QStringLiteral("codex"));
                QCOMPARE(stored.model, QStringLiteral("gpt-5"));
                QCOMPARE(stored.effort, QStringLiteral("high"));
            }
        // One update for each, in the one change.
        const QJsonArray updates =
            command(fixture, "team.get", {{"team_id", id}}).value("updates").toArray();
        int joined = 0;
        for (const auto& value : updates)
            joined += value.toObject().value("kind").toString() == "member_added" ? 1 : 0;
        QCOMPARE(joined, 2);
    }

    // T-4: a developer whose conversation cannot start leaves none of the others behind.
    void developersThatCannotStartLeaveNothing() {
        Fixture fixture;
        QVERIFY(fixture.open());
        // The team's repository, apart from the fixture's directory that holds the journal.
        QTemporaryDir repository;
        QVERIFY(repository.isValid());
        const QJsonObject created = command(fixture, "team.create",
                                            {{"repository", repository.path()},
                                             {"name", "Checkout"},
                                             {"goal", "Ship the checkout"},
                                             {"integration_branch", "integration"},
                                             {"merge_policy", "leader"},
                                             {"plan", plan()}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(text(created)));
        const QString id = created.value("team").toObject().value("id").toString();
        const qsizetype before = fixture.journal->sessions().size();
        QVERIFY(repository.remove());
        const QJsonObject reply =
            command(fixture, "team.member.add",
                    {{"team_id", id},
                     {"provider", "codex"},
                     {"developers", QJsonArray{QJsonObject{{"name", "Developer 3"}},
                                               QJsonObject{{"name", "Developer 4"}}}}});
        QCOMPARE(reply.value("error_code").toString(), QStringLiteral("member_unavailable"));
        QVERIFY2(reply.value("error_message")
                     .toString()
                     .startsWith(QStringLiteral("No developer was added: Developer 3 could not "
                                                "start.")),
                 qPrintable(text(reply)));
        QCOMPARE(fixture.journal->sessions().size(), before);
        QCOMPARE(command(fixture, "team.get", {{"team_id", id}})
                     .value("team")
                     .toObject()
                     .value("members")
                     .toArray()
                     .size(),
                 4);
    }

    void membersAreAddedJoinedChangedAndRemoved() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QJsonObject team = create(fixture).value("team").toObject();
        const QString id = team.value("id").toString();
        QJsonObject added = command(fixture, "team.member.add",
                                    {{"team_id", id},
                                     {"name", "Docs writer"},
                                     {"lane", "Docs"},
                                     {"paths", QJsonArray{"docs"}},
                                     {"provider", "codex"}});
        QVERIFY2(added.value("ok").toBool(), qPrintable(text(added)));
        QCOMPARE(added.value("team").toObject().value("members").toArray().size(), 5);
        QCOMPARE(command(fixture, "team.member.add", {{"team_id", id}, {"provider", "codex"}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("invalid_payload"));
        // An existing conversation joins as a developer.
        const QString loner = fixture.start("codex", "Fix the footer");
        QVERIFY(!loner.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(fixture.host->handleCommand(request("session.list"), "t")
                                      .value("sessions")
                                      .toArray()
                                      .size(),
                                  6, 5000);
        QJsonObject joined =
            command(fixture, "team.member.join",
                    {{"team_id", id}, {"session_id", loner}, {"paths", QJsonArray{"web/footer"}}});
        QVERIFY2(joined.value("ok").toBool(), qPrintable(text(joined)));
        const auto developerCount = [](const QJsonObject& value) {
            int total = 0;
            for (const auto& member : value.value("members").toArray())
                total += member.toObject().value("role").toString() == "developer" ? 1 : 0;
            return total;
        };
        QCOMPARE(developerCount(joined.value("team").toObject()), 4);
        QCOMPARE(command(fixture, "team.member.join", {{"team_id", id}, {"session_id", loner}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("already_member"));
        // A member's own reviewer setting and archiving are refused.
        QCOMPARE(fixture.host
                     ->handleCommand(
                         request("session.reviewer.set", {{"new_provider", "claude"}}, loner, 1),
                         "desktop-test")
                     .value("error_code")
                     .toString(),
                 QStringLiteral("team_member"));
        QCOMPARE(
            fixture.host
                ->handleCommand(request("session.set_archived", {{"archived", true}}, loner, 1),
                                "desktop-test")
                .value("error_code")
                .toString(),
            QStringLiteral("team_member"));
        const auto laneOf = [](const QJsonObject& value, const QString& session) {
            for (const auto& member : value.value("team").toObject().value("members").toArray())
                if (member.toObject().value("session_id").toString() == session)
                    return member.toObject().value("lane").toString();
            return QString{};
        };
        // T-10: an older client still sends paths; they are ignored, never refused.
        const QString laneBefore = laneOf(joined, loner);
        QJsonObject changed =
            command(fixture, "team.member.update",
                    {{"team_id", id}, {"session_id", loner}, {"paths", QJsonArray{"apps/web/x"}}});
        QVERIFY2(changed.value("ok").toBool(), qPrintable(text(changed)));
        QCOMPARE(laneOf(command(fixture, "team.get", {{"team_id", id}}), loner), laneBefore);
        changed = command(fixture, "team.member.update",
                          {{"team_id", id},
                           {"session_id", loner},
                           {"lane", "Footer"},
                           {"paths", QJsonArray{"web/footer", "web/header"}},
                           {"reason", "header too"}});
        QVERIFY2(changed.value("ok").toBool(), qPrintable(text(changed)));
        QCOMPARE(laneOf(command(fixture, "team.get", {{"team_id", id}}), loner),
                 QStringLiteral("Footer"));
        QCOMPARE(command(fixture, "team.member.update",
                         {{"team_id", id}, {"session_id", loner}, {"lane", " "}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("invalid_payload"));
        const QString leader =
            team.value("members").toArray().first().toObject().value("session_id").toString();
        QCOMPARE(command(fixture, "team.member.remove", {{"team_id", id}, {"session_id", leader}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("role_required"));
        QVERIFY(command(fixture, "team.member.remove", {{"team_id", id}, {"session_id", loner}})
                    .value("ok")
                    .toBool());
        // Removed, it is an ordinary conversation again.
        QVERIFY(fixture.host
                    ->handleCommand(request("session.set_archived", {{"archived", true}}, loner, 1),
                                    "desktop-test")
                    .value("ok")
                    .toBool());
        const QJsonObject read = command(fixture, "team.get", {{"team_id", id}});
        QVERIFY(read.value("updates").toArray().size() >= 4);
        // Update and delete; the conversations stay.
        QVERIFY(command(fixture, "team.update",
                        {{"team_id", id}, {"merge_policy", "user"}, {"goal", "New"}})
                    .value("team")
                    .toObject()
                    .value("merge_policy")
                    .toString() == "user");
        QCOMPARE(command(fixture, "team.update", {{"team_id", id}, {"merge_policy", "nobody"}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("invalid_payload"));
        QSignalSpy events(fixture.host.get(), &SessionHost::teamEvent);
        QVERIFY(command(fixture, "team.delete", {{"team_id", id}}).value("ok").toBool());
        QCOMPARE(events.size(), 1);
        QCOMPARE(events.first().at(0).toString(), QStringLiteral("team.removed"));
        QCOMPARE(sessions(fixture), 6);
        QCOMPARE(command(fixture, "team.get", {{"team_id", id}}).value("error_code").toString(),
                 QStringLiteral("team_not_found"));
    }

    void otherRepositoriesAndRemoteClientsAreRefused() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QString id = create(fixture).value("team").toObject().value("id").toString();
        QTemporaryDir other;
        const QString stranger = fixture.start("codex", "Elsewhere", {}, other.path());
        QVERIFY(!stranger.isEmpty());
        QCOMPARE(command(fixture, "team.member.join", {{"team_id", id}, {"session_id", stranger}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("other_repository"));
        QCOMPARE(command(fixture, "team.list", {}, QStringLiteral("cloud-control-v2"))
                     .value("error_code")
                     .toString(),
                 QStringLiteral("forbidden"));
    }

    void startAtIsRefusedBeforeAnyConversation() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const auto past =
            command(fixture, "team.create",
                    {{"name", "Checkout"},
                     {"repository", "/tmp/not-a-repo"},
                     {"plan", plan()},
                     {"start_at", QJsonObject{{"at", "2020-01-01T00:00"}, {"timezone", "UTC"}}}});
        QCOMPARE(past.value("error_code").toString(), QStringLiteral("start_at_too_soon"));
        const QDateTime late = QDateTime::currentDateTimeUtc().addDays(31);
        const auto tooLate = command(
            fixture, "team.create",
            {{"name", "Checkout"},
             {"repository", "/tmp/not-a-repo"},
             {"plan", plan()},
             {"start_at", QJsonObject{{"at", late.toString(QStringLiteral("yyyy-MM-ddTHH:mm"))},
                                      {"timezone", "UTC"}}}});
        QCOMPARE(tooLate.value("error_code").toString(), QStringLiteral("start_at_too_late"));
        const auto bad = command(
            fixture, "team.create",
            {{"name", "Checkout"},
             {"repository", "/tmp/not-a-repo"},
             {"plan", plan()},
             {"start_at", QJsonObject{{"at", "2026-11-14T09:00"}, {"timezone", "Not/AZone"}}}});
        QCOMPARE(bad.value("error_code").toString(), QStringLiteral("start_at_invalid"));
    }
};

QTEST_GUILESS_MAIN(TeamProtocolTest)
#include "TeamProtocolTest.moc"
