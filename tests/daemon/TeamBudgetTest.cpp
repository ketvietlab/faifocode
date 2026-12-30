// ADR 0114, open point 2: the automatic-turn budget. A global value the daemon keeps, which a
// team takes when it is created without its own, and each team's own value, which the user
// changes while it runs. The coordinator cases use a fake runtime; the protocol cases the
// scripted fake providers. No real provider is started.
#include "AgentTestFixture.h"
#include "TeamFakeHost.h"
#include "agents/AgentBroker.h"
#include "protocol/DaemonProtocol.h"
#include "storage/LocalJournal.h"

#include <QStandardPaths>
#include <QTest>

using namespace faifocode::daemon;
using namespace team_test;

namespace {

QJsonObject plan() {
    return {{"leader", QJsonObject{{"provider", "claude"}}},
            {"developers", QJsonObject{{"count", 1},
                                       {"provider", "codex"},
                                       {"members", QJsonArray{QJsonObject{{"lane", "Web"}}}}}},
            {"reviewer", QJsonObject{{"provider", "claude"}}}};
}

// Out of range, not whole or not a number: each is refused in words. 0 is no limit.
const QList<QJsonValue>& badBudgets() {
    static const QList<QJsonValue> values{QJsonValue(4),    QJsonValue(201),
                                          QJsonValue(1),    QJsonValue(-3),
                                          QJsonValue(7.5),  QJsonValue(QStringLiteral("40")),
                                          QJsonValue(true), QJsonValue(QJsonValue::Null)};
    return values;
}

const QString rangeMessage = QStringLiteral("Automatic turns are a whole number from 5 to 200.");

} // namespace

class BudgetHost final : public FakeHost {
  public:
    void holdTeamDelivery(const QString& sessionId, const bool hold) override {
        FakeHost::holdTeamDelivery(sessionId, hold);
        if (!hold) {
            qsizetype posted = 0;
            for (const auto& message : of("message_failed"))
                posted += message.toSession == sessionId;
            ordinaryMessagesAtRelease.insert(sessionId, posted);
        }
    }

    QHash<QString, qsizetype> ordinaryMessagesAtRelease;
};

class TeamBudgetTest final : public QObject {
    Q_OBJECT

  private:
    QTemporaryDir directory_;
    BudgetHost host_;
    std::unique_ptr<LocalJournal> journal_;
    std::unique_ptr<TeamCoordinator> teams_;
    qint64 team_{0};

    void start(const int budget, const bool planningDocument = false) {
        Team draft = standardTeam();
        draft.turnBudget = budget;
        draft.planningDocument = planningDocument;
        team_ = teams_->create(draft, "user").teamId;
        QVERIFY(team_ > 0);
    }
    QString task(const QString& title) {
        QString id;
        (void)teams_->createTask(team_, {.title = title, .lane = "Web"}, "lead", &id);
        return id;
    }
    const Team& team() { return *teams_->team(team_); }
    int openBudgetDecisions() {
        int open = 0;
        for (const Decision& decision : team().decisions)
            open += decision.kind == "budget" && decision.state == "open" ? 1 : 0;
        return open;
    }

    // Two automatic turns of a budget of 2: the third assignment is held and the team paused.
    void useTheBudget() {
        start(2);
        QStringList ids;
        for (int index = 0; index < 3; ++index)
            ids << task(QStringLiteral("Task %1").arg(index));
        QVERIFY(teams_->assignTask(team_, ids.at(0), "dev1", "lead").ok());
        QVERIFY(teams_->assignTask(team_, ids.at(1), "dev2", "lead").ok());
        QVERIFY(teams_->assignTask(team_, ids.at(2), "dev1", "lead").ok());
        QVERIFY(team().paused);
        QCOMPARE(team().pausedReason, QStringLiteral("budget"));
        QCOMPARE(team().automaticTurns, 2);
        QCOMPARE(openBudgetDecisions(), 1);
        QCOMPARE(host_.of("assignment").size(), 2);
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
        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), &host_);
        teams_->setQuietPeriod(60 * 60 * 1000);
        teams_->load();
    }

    // A budget that leaves turns withdraws the open question and resumes the team; the turns
    // used stay counted, and the "Continue" choice then offers the team's new budget.
    void aLargerBudgetWithdrawsTheQuestionAndResumes() {
        useTheBudget();
        const QString question = team().decisions.last().id;
        const auto result = teams_->update(team_, {{"turn_budget", 5}}, "user");
        QVERIFY2(result.ok(), qPrintable(result.error.value_or(TeamError{}).message));
        QVERIFY(!team().paused);
        QCOMPARE(team().turnBudget, 5);
        QCOMPARE(openBudgetDecisions(), 0);
        QCOMPARE(team().decision(question)->state, QStringLiteral("withdrawn"));
        QCOMPARE(team().decision(question)->reason,
                 QStringLiteral("The budget is now 5 automatic turns."));
        // The two turns used stay counted: the held assignment went out as the third of five.
        QCOMPARE(host_.of("assignment").size(), 3);
        QCOMPARE(team().automaticTurns, 3);
        // Two more turns, then the question again, now with the team's own budget.
        QStringList ids{task("Four"), task("Five"), task("Six")};
        for (const QString& id : ids)
            QVERIFY(teams_->assignTask(team_, id, "dev2", "lead").ok());
        QVERIFY(team().paused);
        QCOMPARE(team().automaticTurns, 5);
        QCOMPARE(team().decisions.last().question,
                 QStringLiteral("The team used its 5 automatic turns. Continue?"));
        QVERIFY(team().decisions.last().choices.contains("Continue (5 more turns)"));
    }

    // No limit: turns are counted and never pause the team, nor ask.
    void aTeamWithoutALimitNeverPausesForItsTurns() {
        start(unlimitedTurnBudget);
        for (int turn = 0; turn < 3 * maximumTurnBudget; ++turn)
            QCOMPARE(teams_->takeMemberTurn(turn % 2 ? "lead" : "dev1"), QString{});
        QVERIFY(!team().paused);
        QCOMPARE(team().automaticTurns, 3 * maximumTurnBudget);
        QCOMPARE(openBudgetDecisions(), 0);
        QVERIFY(teams_->assignTask(team_, task("Cart"), "dev1", "lead").ok());
        QCOMPARE(host_.of("assignment").size(), 1);
        // The user's own pause still holds it.
        QVERIFY(teams_->update(team_, {{"paused", true}}, "user").ok());
        QCOMPARE(teams_->takeMemberTurn("dev1"), QStringLiteral("team_paused"));
        QVERIFY(teams_->update(team_, {{"paused", false}}, "user").ok());
        // Back to a number the turns already used exceed: the next turn asks.
        QVERIFY(teams_->update(team_, {{"turn_budget", 5}}, "user").ok());
        QCOMPARE(team().turnBudget, 5);
        for (int turn = 0; turn < 6 && !team().paused; ++turn)
            (void)teams_->takeMemberTurn("dev1");
        QVERIFY(team().paused);
        QCOMPARE(team().pausedReason, QStringLiteral("budget"));
        QCOMPARE(openBudgetDecisions(), 1);
    }

    // Taking the limit off a team its budget paused resumes it and withdraws the question.
    void takingTheLimitOffResumesTheTeam() {
        useTheBudget();
        const QString question = team().decisions.last().id;
        const auto result = teams_->update(team_, {{"turn_budget", 0}}, "user");
        QVERIFY2(result.ok(), qPrintable(result.error.value_or(TeamError{}).message));
        QVERIFY(!team().paused);
        QCOMPARE(team().turnBudget, unlimitedTurnBudget);
        QCOMPARE(team().decision(question)->state, QStringLiteral("withdrawn"));
        QCOMPARE(team().decision(question)->reason,
                 QStringLiteral("Automatic turns now have no limit."));
        QCOMPARE(host_.of("assignment").size(), 3);
        // The setting is the journal's: a daemon that starts again reads the same.
        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), &host_);
        teams_->load();
        QCOMPARE(team().turnBudget, unlimitedTurnBudget);
    }

    // ADR 0114 §2: the budget counts the turns that start, not the messages queued. Messages the
    // team queues for one member count nothing until the broker starts the turn they share.
    void queuedMessagesAreNotTurns() {
        host_.countPostedTurns = false;
        start(5);
        QStringList ids;
        for (int index = 0; index < 3; ++index)
            ids << task(QStringLiteral("Task %1").arg(index));
        for (const QString& id : ids)
            QVERIFY(teams_->assignTask(team_, id, "dev1", "lead").ok());
        QCOMPARE(host_.of("assignment").size(), 3);
        QCOMPARE(team().automaticTurns, 0);
        // One batch of them is one turn.
        QCOMPARE(teams_->takeMemberTurn("dev1"), QString{});
        QCOMPARE(team().automaticTurns, 1);
    }

    // ADR 0114 §2: an idle developer with several messages waiting in the outbox receives them
    // after one quiet period, posted with its delivery held so that one turn serves them; a
    // single message, or the leader's, is not delayed.
    void anIdleMemberWithManyMessagesWaitsOneQuietPeriod() {
        teams_->setQuietPeriod(300);
        teams_->setDeferSending(true);
        start(10);
        teams_->outsideMessageFailed("dev1", "first-peer", "no_reply");
        teams_->outsideMessageFailed("dev1", "second-peer", "no_reply");
        teams_->outsideMessageFailed("dev2", "other-peer", "no_reply");
        QCOMPARE(team().outbox.size(), 3);
        const auto messages = [&] { return host_.of("message_failed"); };
        // The member with one message is served at once; the one with two waits.
        QTRY_COMPARE_WITH_TIMEOUT(messages().size(), 1, 2000);
        QCOMPARE(messages().first().toSession, QStringLiteral("dev2"));
        QTest::qWait(100);
        QCOMPARE(messages().size(), 1);
        QVERIFY(host_.holds.contains({"dev1", true}));
        QVERIFY(!host_.holds.contains({"dev1", false}));
        QTRY_COMPARE_WITH_TIMEOUT(messages().size(), 3, 3000);
        QTRY_VERIFY_WITH_TIMEOUT(host_.holds.contains({"dev1", false}), 2000);
        QCOMPARE(messages().at(1).toSession, QStringLiteral("dev1"));
        QVERIFY(messages().at(1).body.contains("first-peer"));
        QCOMPARE(messages().at(2).toSession, QStringLiteral("dev1"));
        QVERIFY(messages().at(2).body.contains("second-peer"));
        const QList<std::pair<QString, bool>> holds{{"dev1", true}, {"dev1", false}};
        QCOMPARE(host_.holds, holds);
        QCOMPARE(host_.ordinaryMessagesAtRelease.value("dev1"), 2);
    }

    // A quiet period long enough for a coarse timer (Qt may fire it up to 5% early): the burst
    // is released by the timer itself, so a timer that fires before its time leaves nothing
    // waiting. Before, every member's messages then stayed in the outbox until another team
    // message happened to be sent.
    void aQuietTimerThatFiresEarlyStillReleasesTheBurst() {
        teams_->setQuietPeriod(2600);
        teams_->setDeferSending(true);
        start(20);
        for (const QString& developer : {QStringLiteral("dev1"), QStringLiteral("dev2")}) {
            teams_->outsideMessageFailed(developer, "first-peer", "no_reply");
            teams_->outsideMessageFailed(developer, "second-peer", "no_reply");
        }
        QCOMPARE(team().outbox.size(), 4);
        const auto messages = [&] { return host_.of("message_failed"); };
        QTest::qWait(300);
        QCOMPARE(messages().size(), 0);
        QTRY_COMPARE_WITH_TIMEOUT(messages().size(), 4, 6000);
        QTRY_VERIFY_WITH_TIMEOUT(host_.holds.contains({"dev1", false}), 2000);
        QTRY_VERIFY_WITH_TIMEOUT(host_.holds.contains({"dev2", false}), 2000);
        QVERIFY(team().outbox.isEmpty());
        for (const QString& developer : {QStringLiteral("dev1"), QStringLiteral("dev2")}) {
            QStringList bodies;
            for (const auto& message : messages())
                if (message.toSession == developer)
                    bodies.append(message.body);
            QCOMPARE(bodies.size(), 2);
            QCOMPARE(host_.ordinaryMessagesAtRelease.value(developer), 2);
            QVERIFY(bodies.at(0).contains("first-peer"));
            QVERIFY(bodies.at(1).contains("second-peer"));
        }
        QCOMPARE(host_.holds.size(), 4);
    }

    void anOutboxBurstPassesABlockedAssignment_data() {
        QTest::addColumn<QString>("blocker");
        QTest::newRow("lane") << QStringLiteral("lane");
        QTest::newRow("dependency") << QStringLiteral("dependency");
        QTest::newRow("background-job") << QStringLiteral("background-job");
        QTest::newRow("planning") << QStringLiteral("planning");
    }

    void anOutboxBurstPassesABlockedAssignment() {
        QFETCH(QString, blocker);
        const bool planning = blocker == "planning";
        start(10, planning);
        const QString prerequisite = task("Prerequisite");
        if (blocker == "lane") {
            QVERIFY(teams_->assignTask(team_, prerequisite, "dev1", "lead").ok());
            QVERIFY(teams_->moveTask(team_, prerequisite, state::inProgress, "dev1").ok());
        }
        const auto checkout = host_.conversations.value("dev1").worktree;
        host_.messages.clear();
        teams_->setQuietPeriod(300);
        teams_->setDeferSending(true);
        host_.conversations["dev1"].backgroundJobs = blocker == "background-job";
        QString followUp;
        const QStringList dependencies =
            blocker == "dependency" ? QStringList{prerequisite} : QStringList{};
        QVERIFY(teams_
                    ->createTask(team_,
                                 {.title = "Follow-up", .lane = "Web", .dependsOn = dependencies},
                                 "lead", &followUp)
                    .ok());
        teams_->outsideMessageFailed("dev1", "first-peer", "no_reply");
        QVERIFY(teams_->assignTask(team_, followUp, "dev1", "lead").ok());
        teams_->outsideMessageFailed("dev1", "second-peer", "no_reply");
        QCOMPARE(team().outbox.size(), 3);
        if (planning) {
            QVERIFY(teams_->update(team_, {{"planning", true}}, "user").ok());
            QVERIFY(team().planningHolds(*team().task(followUp)));
        }
        QTest::qWait(100);
        QVERIFY(host_.messages.isEmpty());
        QVERIFY(host_.holds.contains({"dev1", true}));
        QTRY_COMPARE_WITH_TIMEOUT(host_.of("message_failed").size(), 2, 3000);
        QCOMPARE(host_.conversations.value("dev1").worktree, checkout);
        QVERIFY(host_.of("assignment").isEmpty());
        const QList<std::pair<QString, bool>> holds{{"dev1", true}, {"dev1", false}};
        QCOMPARE(host_.holds, holds);
        QCOMPARE(host_.ordinaryMessagesAtRelease.value("dev1"), 2);
        if (planning) {
            QVERIFY(team().outbox.isEmpty());
        } else {
            QCOMPARE(team().outbox.size(), 1);
            QCOMPARE(team().outbox.first().toObject().value("task_id"), QJsonValue(followUp));
        }
    }

    // ADR 0114 §2: a turn a teammate's message starts counts against the budget like a turn
    // the team starts. Once the budget is used up the team pauses and asks once; continuing
    // it releases the messages that waited for every member.
    void teammatesTurnsCountAgainstTheBudget() {
        start(5);
        for (int turn = 0; turn < 5; ++turn)
            QCOMPARE(teams_->takeMemberTurn(turn % 2 ? "lead" : "dev1"), QString{});
        QCOMPARE(team().automaticTurns, 5);
        QVERIFY(!team().paused);
        QCOMPARE(teams_->takeMemberTurn("lead"), QStringLiteral("team_budget"));
        QVERIFY(team().paused);
        QCOMPARE(team().pausedReason, QStringLiteral("budget"));
        QCOMPARE(teams_->takeMemberTurn("dev2"), QStringLiteral("team_budget"));
        QCOMPARE(openBudgetDecisions(), 1);
        QCOMPARE(team().automaticTurns, 5);
        // A conversation on no team is not the team's to count.
        QCOMPARE(teams_->takeMemberTurn("outsider"), QString{});
        QVERIFY(host_.released.isEmpty());

        QVERIFY(teams_
                    ->answerDecision(team_, team().decisions.last().id, "Continue (5 more turns)",
                                     "user")
                    .ok());
        QVERIFY(!team().paused);
        QVERIFY(team().automaticTurns < 5);
        QStringList members;
        for (const Member& member : team().members)
            members << member.sessionId;
        QCOMPARE(host_.released, members);

        // A pause by the user holds them as well, with its own reason.
        QVERIFY(teams_->update(team_, {{"paused", true}}, "user").ok());
        QCOMPARE(teams_->takeMemberTurn("dev1"), QStringLiteral("team_paused"));
        QVERIFY(teams_->update(team_, {{"paused", false}}, "user").ok());
        QCOMPARE(host_.released.size(), 2 * members.size());
        QCOMPARE(teams_->takeMemberTurn("dev1"), QString{});
    }

    // End to end with the scripted providers: inside a team no loop guard holds a message,
    // however deep its exchange. The team's budget does, and continuing the team delivers it.
    void insideATeamOnlyTheBudgetHoldsMessages() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const auto command = [&](const QString& type, const QJsonObject& payload) {
            return fixture.host->handleCommand(agent_test::request(type, payload), "desktop-test");
        };
        const QJsonObject created =
            command("team.create", {{"repository", fixture.directory.path()},
                                    {"name", "Budget"},
                                    {"integration_branch", "integration"},
                                    {"turn_budget", 5},
                                    {"plan", plan()}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        const QJsonValue teamId = created.value("team").toObject().value("id");
        const QJsonArray members = created.value("team").toObject().value("members").toArray();
        const QString leader = members.at(0).toObject().value("session_id").toString();
        const QString developer = members.at(1).toObject().value("session_id").toString();
        const auto team = [&] {
            return command("team.get", {{"team_id", teamId}}).value("team").toObject();
        };

        // A message deep in an exchange, as a long talk between teammates leaves it.
        AgentMessageRecord deep;
        deep.id = "deep-team-message";
        deep.chainId = "long-talk";
        deep.hop = AgentBroker::maximumAutomaticHop + 4;
        deep.fromSession = developer;
        deep.fromGeneration = 1;
        deep.fromNumber = fixture.number(developer);
        deep.fromTitle = "Developer 1";
        deep.toSession = leader;
        deep.toGeneration = 1;
        deep.toNumber = fixture.number(leader);
        deep.kind = "notice";
        deep.body = "T-1 is done.";
        deep.state = "queued";
        deep.createdAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
        QVERIFY(fixture.journal->insertAgentMessage(deep));
        fixture.restart();
        QTRY_COMPARE_WITH_TIMEOUT(fixture.journal->agentMessage(deep.id)->state,
                                  QStringLiteral("delivered"), 5000);
        QCOMPARE(fixture.journal->agentMessage(deep.id)->delivery, QStringLiteral("auto"));
        QVERIFY(team().value("automatic_turns").toInt() >= 1);
        // What the leader sends from that turn starts a new exchange.
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(leader, "turn.completed") >= 1, 5000);

        // Teammates talk until the budget is used up; the next message waits for the team.
        QString held;
        for (int sent = 0; sent < 10 && held.isEmpty(); ++sent) {
            const int turns = fixture.count(leader, "turn.completed");
            const QJsonObject reply =
                fixture.agents(developer, "agents.send",
                               {{"to", "leader"}, {"text", QStringLiteral("Update %1").arg(sent)}});
            QVERIFY2(reply.value("ok").toBool(), qPrintable(agent_test::text(reply)));
            const QString id = reply.value("message_id").toString();
            QTRY_VERIFY_WITH_TIMEOUT(fixture.journal->agentMessage(id)->state != "queued", 5000);
            if (fixture.journal->agentMessage(id)->state == "held") {
                held = id;
                break;
            }
            QCOMPARE(fixture.journal->agentMessage(id)->state, QStringLiteral("delivered"));
            QTRY_VERIFY_WITH_TIMEOUT(fixture.count(leader, "turn.completed") > turns, 5000);
        }
        QVERIFY(!held.isEmpty());
        QCOMPARE(fixture.journal->agentMessage(held)->error, QStringLiteral("team_budget"));
        QVERIFY(team().value("paused").toBool());
        QString question;
        for (const QJsonValue& value : team().value("decisions").toArray())
            if (value.toObject().value("kind") == "budget" &&
                value.toObject().value("state") == "open")
                question = value.toObject().value("id").toString();
        QVERIFY(!question.isEmpty());

        const QJsonObject answered =
            command("team.decision.answer", {{"team_id", teamId},
                                             {"decision_id", question},
                                             {"choice", "Continue (5 more turns)"}});
        QVERIFY2(answered.value("ok").toBool(), qPrintable(agent_test::text(answered)));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.journal->agentMessage(held)->state,
                                  QStringLiteral("delivered"), 5000);
        bool released = false;
        for (const QJsonObject& notice : fixture.payloads(leader, "agent_message.state"))
            released = released ||
                       (notice.value("message_id") == held && notice.value("state") == "released");
        QVERIFY(released);
    }

    // A team the user pauses in the same change stays paused: nothing held goes out.
    void aPauseByTheUserOutlastsANewBudget() {
        useTheBudget();
        QVERIFY(teams_->update(team_, {{"turn_budget", 5}, {"paused", true}}, "user").ok());
        QVERIFY(team().paused);
        QCOMPARE(team().pausedReason, QStringLiteral("user"));
        QCOMPARE(team().turnBudget, 5);
        QCOMPARE(host_.of("assignment").size(), 2);
    }

    // The value is checked before anything changes; the team is as it was.
    void anInvalidTeamBudgetIsRefusedInWords() {
        start(40);
        for (const QJsonValue& bad : badBudgets()) {
            const auto refused =
                teams_->update(team_, {{"turn_budget", bad}, {"paused", true}}, "user");
            QCOMPARE(refused.error.value_or(TeamError{}).code, QStringLiteral("invalid_payload"));
            QCOMPARE(refused.error.value_or(TeamError{}).message, rangeMessage);
            QCOMPARE(team().turnBudget, 40);
            QVERIFY(!team().paused);
        }
        for (const int edge : {5, 200})
            QVERIFY(teams_->update(team_, {{"turn_budget", edge}}, "user").ok());
        QCOMPARE(team().turnBudget, 200);
    }

    // The global value: 40 until changed, kept by the daemon, refused out of range, and the
    // value a team created without its own takes. Changing it changes no existing team.
    void theGlobalValueIsWhatANewTeamStartsFrom() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const auto command = [&](const QString& type, const QJsonObject& payload) {
            return fixture.host->handleCommand(agent_test::request(type, payload), "desktop-test");
        };
        const auto create = [&](const QString& name, const QJsonObject& extra = {}) {
            QJsonObject payload{{"repository", fixture.directory.path()},
                                {"name", name},
                                {"integration_branch", "integration"},
                                {"merge_policy", "leader"},
                                {"plan", plan()}};
            for (auto it = extra.constBegin(); it != extra.constEnd(); ++it)
                payload.insert(it.key(), it.value());
            return command("team.create", payload);
        };
        const auto budgetOf = [&](const QJsonObject& created) {
            const QJsonValue id = created.value("team").toObject().value("id");
            return command("team.get", {{"team_id", id}})
                .value("team")
                .toObject()
                .value("turn_budget")
                .toInt();
        };
        QVERIFY(protocol::features(1).contains("teams.settings/1"));
        const QJsonObject initial = command("team.settings.get", {});
        QVERIFY(initial.value("ok").toBool());
        QJsonObject budget = initial.value("settings").toObject();
        // Another setting of teams (TeamLeaderUpdatesTest).
        budget.remove("leader_updates");
        budget.remove("leader_updates_default");
        QCOMPARE(budget, (QJsonObject{{"turn_budget", 40},
                                      {"turn_budget_minimum", 5},
                                      {"turn_budget_maximum", 200},
                                      {"turn_budget_default", 40}}));
        for (const QJsonValue& bad : badBudgets()) {
            const QJsonObject refused = command("team.settings.update", {{"turn_budget", bad}});
            QCOMPARE(refused.value("error_code").toString(), QStringLiteral("invalid_payload"));
            QCOMPARE(refused.value("error_message").toString(), rangeMessage);
            const QJsonObject made = create("Refused", {{"turn_budget", bad}});
            QCOMPARE(made.value("error_code").toString(), QStringLiteral("invalid_payload"));
            QCOMPARE(made.value("error_message").toString(), rangeMessage);
        }
        QCOMPARE(
            command("team.settings.update", {{"colour", "red"}}).value("error_code").toString(),
            QStringLiteral("invalid_payload"));
        QCOMPARE(command("team.list", {}).value("teams").toArray().size(), 0);

        const QJsonObject first = create("First");
        QVERIFY2(first.value("ok").toBool(), qPrintable(first.value("error_message").toString()));
        QCOMPARE(budgetOf(first), 40);
        const QJsonObject changed = command("team.settings.update", {{"turn_budget", 60}});
        QVERIFY2(changed.value("ok").toBool(),
                 qPrintable(changed.value("error_message").toString()));
        QCOMPARE(changed.value("settings").toObject().value("turn_budget").toInt(), 60);
        QCOMPARE(command("team.settings.get", {})
                     .value("settings")
                     .toObject()
                     .value("turn_budget")
                     .toInt(),
                 60);
        const QJsonObject second = create("Second");
        const QJsonObject third = create("Third", {{"turn_budget", 12}});
        QCOMPARE(budgetOf(second), 60);
        QCOMPARE(budgetOf(third), 12);
        QVERIFY(command("team.settings.update", {{"turn_budget", 80}}).value("ok").toBool());
        QCOMPARE(budgetOf(first), 40);
        QCOMPARE(budgetOf(second), 60);
        QCOMPARE(budgetOf(third), 12);
        QVERIFY(command("team.settings.update", {{"turn_budget", 0}}).value("ok").toBool());
        QCOMPARE(budgetOf(create("Unlimited")), 0);
        // The team's own value over the protocol, in range only.
        const QJsonValue id = second.value("team").toObject().value("id");
        QCOMPARE(command("team.update", {{"team_id", id}, {"turn_budget", 300}})
                     .value("error_message")
                     .toString(),
                 rangeMessage);
        QCOMPARE(command("team.update", {{"team_id", id}, {"turn_budget", 25}})
                     .value("team")
                     .toObject()
                     .value("turn_budget")
                     .toInt(),
                 25);
    }

    // The global value is the daemon's, not a client's: a new coordinator reads it back.
    void theGlobalValueOutlivesTheDaemon() {
        QVERIFY(!teams_->updateTeamSettings({{"turn_budget", 75}}));
        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), &host_);
        teams_->load();
        QCOMPARE(teams_->turnBudgetSetting(), 75);
        QVERIFY(!teams_->updateTeamSettings({{"turn_budget", 0}}));
        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), &host_);
        teams_->load();
        QCOMPARE(teams_->turnBudgetSetting(), unlimitedTurnBudget);
        // A value outside the range in the journal (written by hand) counts as none.
        QVERIFY(journal_->saveTeamSettings({{"turn_budget", 9000}}));
        QCOMPARE(teams_->turnBudgetSetting(), 40);
    }
};

QTEST_GUILESS_MAIN(TeamBudgetTest)
#include "TeamBudgetTest.moc"
