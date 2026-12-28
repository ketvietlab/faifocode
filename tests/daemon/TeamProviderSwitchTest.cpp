// T-2: team.provider.set moves a team's members to another provider through the provider
// handoff, never interrupting a turn. Only the scripted fake providers run; no quota is spent.
#include "AgentTestFixture.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTest>

using namespace agent_test;

namespace {

QJsonObject plan() {
    return {{"leader", QJsonObject{{"provider", "claude"}, {"model", "opus"}}},
            {"developers",
             QJsonObject{{"count", 2},
                         {"provider", "codex"},
                         {"model", "gpt-5"},
                         {"effort", "medium"},
                         {"members", QJsonArray{QJsonObject{{"paths", QJsonArray{"apps/web"}}},
                                                QJsonObject{{"paths", QJsonArray{"apps/api"}}}}}}},
            {"reviewer", QJsonObject{{"provider", "claude"}, {"model", "sonnet"}}}};
}

} // namespace

class TeamProviderSwitchTest final : public QObject {
    Q_OBJECT

  private:
    QJsonObject command(Fixture& fixture, const QString& type, const QJsonObject& payload) {
        return fixture.host->handleCommand(request(type, payload), "desktop-test");
    }

    QJsonObject create(Fixture& fixture, const QString& policy = QStringLiteral("ask")) {
        return command(fixture, "team.create",
                       {{"repository", fixture.directory.path()},
                        {"name", "Checkout"},
                        {"integration_branch", "integration"},
                        {"execution_policy", policy},
                        {"risk_acknowledged", policy == "full"},
                        {"plan", plan()}});
    }

    static QString memberWith(const QJsonObject& team, const QString& name) {
        for (const QJsonValue& value : team.value("members").toArray())
            if (value.toObject().value("name").toString() == name)
                return value.toObject().value("session_id").toString();
        return {};
    }

    static QJsonObject memberOf(const QJsonObject& team, const QString& sessionId) {
        for (const QJsonValue& value : team.value("members").toArray())
            if (value.toObject().value("session_id").toString() == sessionId)
                return value.toObject();
        return {};
    }

    static QJsonObject resultFor(const QJsonObject& answer, const QString& sessionId) {
        for (const QJsonValue& value : answer.value("results").toArray())
            if (value.toObject().value("session_id").toString() == sessionId)
                return value.toObject();
        return {};
    }

    static StoredSession stored(Fixture& fixture, const QString& sessionId) {
        for (const StoredSession& session : fixture.journal->sessions())
            if (session.id == sessionId)
                return session;
        return {};
    }

    QJsonObject team(Fixture& fixture, const QJsonObject& created) {
        return command(fixture, "team.get", {{"team_id", created.value("id").toString()}})
            .value("team")
            .toObject();
    }

    QStringList updateKinds(Fixture& fixture, const QJsonObject& created) {
        QStringList kinds;
        for (const QJsonValue& value :
             command(fixture, "team.get", {{"team_id", created.value("id").toString()}})
                 .value("updates")
                 .toArray())
            kinds.append(value.toObject().value("kind").toString());
        return kinds;
    }

    // A turn of the member, as the desktop sends one: no provider in the options.
    bool turn(Fixture& fixture, const QString& sessionId, const QString& prompt,
              const QJsonObject& extra = {}) {
        const int before = fixture.count(sessionId, "turn.completed");
        QJsonObject payload = extra;
        payload.insert("prompt", prompt);
        const QJsonObject started = fixture.host->handleCommand(
            request("session.start_turn", payload, sessionId, 1), "desktop-test");
        if (!started.value("ok").toBool()) {
            qWarning("%s", qPrintable(text(started)));
            return false;
        }
        return QTest::qWaitFor([&] { return fixture.count(sessionId, "turn.completed") > before; },
                               10000);
    }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    // Codex -> Claude for the whole team, then Claude -> Codex for one developer. Each next
    // turn runs on the new provider in a fresh native context, pointed at the transcript.
    void theWholeTeamMovesAndBack() {
        const auto oldInputLog = qgetenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT");
        qputenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT", "1");
        const auto restoreLog = qScopeGuard([oldInputLog] {
            if (oldInputLog.isNull())
                qunsetenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT");
            else
                qputenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT", oldInputLog);
        });
        Fixture fixture;
        QVERIFY(fixture.open());
        const QJsonObject created = create(fixture).value("team").toObject();
        QVERIFY(!created.isEmpty());
        const QString developer = memberWith(created, "Developer 1");
        const QString other = memberWith(created, "Developer 2");
        const QString reviewer = memberWith(created, "Reviewer");
        QVERIFY(turn(fixture, developer, "First question"));
        QCOMPARE(stored(fixture, developer).adapter, QStringLiteral("codex"));

        const QJsonObject switched =
            command(fixture, "team.provider.set",
                    {{"team_id", created.value("id").toString()}, {"provider", "claude"}});
        QVERIFY2(switched.value("ok").toBool(), qPrintable(text(switched)));
        QCOMPARE(resultFor(switched, developer).value("status").toString(),
                 QStringLiteral("pending"));
        QCOMPARE(resultFor(switched, developer).value("applies").toString(),
                 QStringLiteral("next_turn"));
        QCOMPARE(resultFor(switched, reviewer).value("status").toString(),
                 QStringLiteral("unchanged"));
        const QJsonObject after = switched.value("team").toObject();
        QCOMPARE(after.value("provider").toString(), QStringLiteral("claude"));
        QCOMPARE(memberOf(after, developer).value("pending_switch").toObject().value("provider"),
                 QJsonValue("claude"));
        QVERIFY(!memberOf(after, reviewer).contains("pending_switch"));
        QVERIFY(updateKinds(fixture, created).contains("provider_set"));
        // Nothing moved yet, and the pending switch survives a restart.
        QCOMPARE(stored(fixture, developer).adapter, QStringLiteral("codex"));
        fixture.restart();
        QCOMPARE(memberOf(team(fixture, created), other)
                     .value("pending_switch")
                     .toObject()
                     .value("provider"),
                 QJsonValue("claude"));
        QVERIFY(command(fixture, "team.rules.update",
                        {{"team_id", created.value("id")},
                         {"expected_rules_revision", 0},
                         {"shared_rules", "Check with the fake provider only."}})
                    .value("ok")
                    .toBool());

        QVERIFY(turn(fixture, developer, "Carry on"));
        const StoredSession moved = stored(fixture, developer);
        QCOMPARE(moved.adapter, QStringLiteral("claude"));
        // The Codex model does not carry over; the new provider's default applies.
        QVERIFY(moved.model.isEmpty());
        QVERIFY(moved.effort.isEmpty());
        QCOMPARE(fixture.count(developer, "session.provider_changed"), 1);
        // The turn reports the model it left (gpt-5 -> Claude's default) as changed.
        const QList<QJsonObject> configured =
            fixture.payloads(developer, "session.configuration_changed");
        QVERIFY(!configured.isEmpty());
        QVERIFY(configured.last().value("changed").toArray().contains(QJsonValue("model")));
        QCOMPARE(configured.last().value("adapter").toString(), QStringLiteral("claude"));
        const QString transcript =
            QDir(fixture.directory.path())
                .filePath(QStringLiteral("handoff/%1/transcript.md").arg(developer));
        QVERIFY(QFileInfo::exists(transcript));
        QVERIFY(logText(transcript).contains("First question"));
        const QByteArray claudeSeen = logText(fixture.claudeLog);
        QVERIFY(claudeSeen.contains("[FaifoCode handoff]"));
        QVERIFY(claudeSeen.contains(transcript.toUtf8()));
        QVERIFY(claudeSeen.contains("Check with the fake provider only."));
        QVERIFY(!memberOf(team(fixture, created), developer).contains("pending_switch"));
        QVERIFY(updateKinds(fixture, created).contains("provider_switched"));
        // A developer added later starts on the team's provider.
        const QJsonObject added = command(fixture, "team.member.add",
                                          {{"team_id", created.value("id").toString()},
                                           {"name", "Docs writer"},
                                           {"paths", QJsonArray{"docs"}}});
        QVERIFY2(added.value("ok").toBool(), qPrintable(text(added)));
        QCOMPARE(memberOf(added.value("team").toObject(),
                          memberWith(added.value("team").toObject(), "Docs writer"))
                     .value("provider")
                     .toString(),
                 QStringLiteral("claude"));

        // Back to Codex for one developer only, with a model of its own.
        const QJsonObject back = command(fixture, "team.provider.set",
                                         {{"team_id", created.value("id").toString()},
                                          {"provider", "codex"},
                                          {"model", "gpt-5"},
                                          {"members", QJsonArray{developer}}});
        QVERIFY2(back.value("ok").toBool(), qPrintable(text(back)));
        QCOMPARE(back.value("results").toArray().size(), 1);
        // A chosen part of the team leaves the team's provider as it was.
        QCOMPARE(back.value("team").toObject().value("provider").toString(),
                 QStringLiteral("claude"));
        QVERIFY(memberOf(back.value("team").toObject(), other).contains("pending_switch"));
        QVERIFY(command(fixture, "team.rules.update",
                        {{"team_id", created.value("id")},
                         {"expected_rules_revision", 1},
                         {"shared_rules", ""}})
                    .value("ok")
                    .toBool());
        const qsizetype codexTurns = logText(fixture.codexLog).count("turn:");
        QVERIFY(turn(fixture, developer, "Back again"));
        QCOMPARE(stored(fixture, developer).adapter, QStringLiteral("codex"));
        QCOMPARE(stored(fixture, developer).model, QStringLiteral("gpt-5"));
        QCOMPARE(fixture.count(developer, "session.provider_changed"), 2);
        QCOMPARE(logText(fixture.codexLog).count("turn:"), codexTurns + 1);
        QJsonArray lastInput;
        for (const auto& line : logText(fixture.codexLog).split('\n'))
            if (line.startsWith("input:"))
                lastInput = QJsonDocument::fromJson(line.mid(6)).array();
        QVERIFY(std::any_of(lastInput.cbegin(), lastInput.cend(), [](const QJsonValue& block) {
            const QString input = block.toObject().value("text").toString();
            if (!input.startsWith("FaifoCode shared Team rules for this turn"))
                return false;
            const auto rules = QJsonDocument::fromJson(input.section(u'\n', 1).toUtf8()).object();
            return rules.value("rules") == QJsonValue(QStringLiteral("")) &&
                   rules.value("version").toInteger() == 2;
        }));
    }

    // T-59: what the user chooses in the member's conversation after a team-wide change wins.
    // A composer that still names the agent the member runs on chooses nothing.
    void aDirectChoiceWinsOverAPendingSwitch() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QJsonObject created = create(fixture).value("team").toObject();
        const QString teamId = created.value("id").toString();
        const QString developer = memberWith(created, "Developer 1");
        const QString other = memberWith(created, "Developer 2");
        QVERIFY(turn(fixture, developer, "First question"));
        const QJsonObject toClaude{{"team_id", teamId}, {"provider", "claude"}};
        QVERIFY(command(fixture, "team.provider.set", toClaude).value("ok").toBool());

        // Model and effort changed in the conversation keep its agent.
        const QJsonObject applied = fixture.host->handleCommand(
            request("session.configuration.apply",
                    {{"desktop_selection", true},
                     {"expected_revision", stored(fixture, developer).configurationRevision},
                     {"model", "gpt-5"},
                     {"effort", "high"}},
                    developer, 1),
            "desktop-test");
        QVERIFY2(applied.value("ok").toBool(), qPrintable(text(applied)));
        QVERIFY(!memberOf(team(fixture, created), developer).contains("pending_switch"));
        QVERIFY(memberOf(team(fixture, created), other).contains("pending_switch"));
        QCOMPARE(team(fixture, created).value("provider").toString(), QStringLiteral("claude"));
        fixture.restart();
        QVERIFY(turn(fixture, developer, "Carry on"));
        QCOMPARE(stored(fixture, developer).adapter, QStringLiteral("codex"));
        QCOMPARE(stored(fixture, developer).effort, QStringLiteral("high"));

        // A composer's stale options leave the team's change in place.
        QVERIFY(command(fixture, "team.provider.set", toClaude).value("ok").toBool());
        const QJsonObject stale{{"options", QJsonObject{{"provider", "codex"}}}};
        QVERIFY(turn(fixture, developer, "Stale", stale));
        QCOMPARE(stored(fixture, developer).adapter, QStringLiteral("claude"));
    }

    // A composer can still hold an agent the team asked for earlier. Without `agent_chosen`
    // the turn's options never cancel the switch that waits.
    void staleOptionsNeverCancelALaterSwitch() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QJsonObject created = create(fixture).value("team").toObject();
        const QString teamId = created.value("id").toString();
        const QString developer = memberWith(created, "Developer 1");
        QVERIFY(turn(fixture, developer, "First question"));
        for (const auto* provider : {"claude", "cursor"})
            QVERIFY(command(fixture, "team.provider.set",
                            {{"team_id", teamId},
                             {"provider", provider},
                             {"members", QJsonArray{developer}}})
                        .value("ok")
                        .toBool());
        QVERIFY(turn(fixture, developer, "Still typing",
                     {{"options", QJsonObject{{"provider", "claude"}}}}));
        QCOMPARE(stored(fixture, developer).adapter, QStringLiteral("cursor"));
        QVERIFY(!memberOf(team(fixture, created), developer).contains("pending_switch"));
    }

    // The choice may be another model of the waiting agent, or going back to the running one.
    void aChosenTurnWinsOnTheSameAgentToo() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QJsonObject created = create(fixture).value("team").toObject();
        const QString teamId = created.value("id").toString();
        const QString developer = memberWith(created, "Developer 1");
        QVERIFY(turn(fixture, developer, "First question"));
        const QJsonObject toClaude{{"team_id", teamId},
                                   {"provider", "claude"},
                                   {"model", "opus"},
                                   {"members", QJsonArray{developer}}};
        QVERIFY(command(fixture, "team.provider.set", toClaude).value("ok").toBool());
        QVERIFY(turn(
            fixture, developer, "Smaller",
            {{"options",
              QJsonObject{{"provider", "claude"}, {"model", "sonnet"}, {"agent_chosen", true}}}}));
        QCOMPARE(stored(fixture, developer).adapter, QStringLiteral("claude"));
        QCOMPARE(stored(fixture, developer).model, QStringLiteral("sonnet"));
        QVERIFY(!memberOf(team(fixture, created), developer).contains("pending_switch"));

        QVERIFY(
            command(
                fixture, "team.provider.set",
                {{"team_id", teamId}, {"provider", "cursor"}, {"members", QJsonArray{developer}}})
                .value("ok")
                .toBool());
        QVERIFY(turn(fixture, developer, "Stay",
                     {{"options", QJsonObject{{"provider", "claude"}, {"agent_chosen", true}}}}));
        QCOMPARE(stored(fixture, developer).adapter, QStringLiteral("claude"));
        QVERIFY(!memberOf(team(fixture, created), developer).contains("pending_switch"));
    }

    // A paired device chooses another agent with the turn it sends.
    void aTurnThatNamesAnotherAgentWinsOverAPendingSwitch() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QJsonObject created = create(fixture).value("team").toObject();
        const QString teamId = created.value("id").toString();
        const QString developer = memberWith(created, "Developer 1");
        const QString reviewer = memberWith(created, "Reviewer");
        QVERIFY(turn(fixture, developer, "First question"));
        QVERIFY(
            command(
                fixture, "team.provider.set",
                {{"team_id", teamId}, {"provider", "cursor"}, {"members", QJsonArray{developer}}})
                .value("ok")
                .toBool());
        QVERIFY(turn(
            fixture, developer, "Mine",
            {{"options",
              QJsonObject{{"provider", "claude"}, {"model", "opus"}, {"agent_chosen", true}}}}));
        QCOMPARE(stored(fixture, developer).adapter, QStringLiteral("claude"));
        QVERIFY(!memberOf(team(fixture, created), developer).contains("pending_switch"));
        QVERIFY(turn(fixture, developer, "And the next"));
        QCOMPARE(stored(fixture, developer).adapter, QStringLiteral("claude"));

        // A reviewer is not taken to an agent that cannot review it.
        const QJsonObject refused = fixture.host->handleCommand(
            request("session.start_turn",
                    {{"prompt", "Switch"},
                     {"options", QJsonObject{{"provider", "codex"}, {"agent_chosen", true}}}},
                    reviewer, 1),
            "desktop-test");
        QCOMPARE(refused.value("error_code").toString(), QStringLiteral("reviewer_unsupported"));
        QCOMPARE(stored(fixture, reviewer).adapter, QStringLiteral("claude"));
    }

    // A member whose turn waits for an approval keeps it; its switch applies to the next one.
    void aRunningTurnIsNeverInterrupted() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QJsonObject created = create(fixture).value("team").toObject();
        const QString developer = memberWith(created, "Developer 1");
        QVERIFY(fixture.host
                    ->handleCommand(
                        request("session.start_turn", {{"prompt", "approve"}}, developer, 1),
                        "desktop-test")
                    .value("ok")
                    .toBool());
        QString approvalId;
        QVERIFY(QTest::qWaitFor(
            [&] {
                for (const QJsonObject& payload : fixture.payloads(developer, "approval.requested"))
                    approvalId = payload.value("approval_id").toString();
                return !approvalId.isEmpty();
            },
            10000));
        const QJsonObject switched =
            command(fixture, "team.provider.set",
                    {{"team_id", created.value("id").toString()}, {"provider", "claude"}});
        QVERIFY2(switched.value("ok").toBool(), qPrintable(text(switched)));
        QCOMPARE(resultFor(switched, developer).value("applies").toString(),
                 QStringLiteral("after_current_turn"));
        QCOMPARE(memberOf(switched.value("team").toObject(), developer).value("idle"),
                 QJsonValue(false));
        QCOMPARE(fixture.count(developer, "turn.interrupted"), 0);
        // A start_turn the busy member refuses leaves the switch pending.
        QCOMPARE(fixture.host
                     ->handleCommand(
                         request("session.start_turn", {{"prompt", "Too soon"}}, developer, 1),
                         "desktop-test")
                     .value("error_code")
                     .toString(),
                 QStringLiteral("session_busy"));
        QVERIFY(memberOf(team(fixture, created), developer).contains("pending_switch"));
        QCOMPARE(stored(fixture, developer).adapter, QStringLiteral("codex"));
        QVERIFY(fixture.host
                    ->handleCommand(request("approval.resolve",
                                            {{"approval_id", approvalId},
                                             {"resolution", QJsonObject{{"decision", "accept"}}}},
                                            developer, 1),
                                    "desktop-test")
                    .value("ok")
                    .toBool());
        QVERIFY(QTest::qWaitFor([&] { return fixture.count(developer, "turn.completed") == 1; },
                                10000));
        // The turn finished on Codex; the switch still waits for the next one.
        QCOMPARE(stored(fixture, developer).adapter, QStringLiteral("codex"));
        QVERIFY(memberOf(team(fixture, created), developer).contains("pending_switch"));
        QVERIFY(turn(fixture, developer, "Next"));
        QCOMPARE(stored(fixture, developer).adapter, QStringLiteral("claude"));
    }

    // A Codex reviewer needs the team's Full access; it is never granted without asking.
    void aCodexReviewerNeedsFullAccess() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QJsonObject created = create(fixture).value("team").toObject();
        const QString reviewer = memberWith(created, "Reviewer");
        const QJsonObject refused =
            command(fixture, "team.provider.set",
                    {{"team_id", created.value("id").toString()}, {"provider", "codex"}});
        QCOMPARE(refused.value("error_code").toString(), QStringLiteral("reviewer_unsupported"));
        QCOMPARE(refused.value("session_id").toString(), reviewer);
        const QJsonObject unchanged = team(fixture, created);
        QCOMPARE(unchanged.value("execution_policy").toString(), QStringLiteral("ask"));
        for (const QJsonValue& value : unchanged.value("members").toArray())
            QVERIFY(!value.toObject().contains("pending_switch"));

        // With Full access chosen for the team, the reviewer takes it as a Codex reviewer.
        Fixture full;
        QVERIFY(full.open());
        const QJsonObject trusted = create(full, "full").value("team").toObject();
        const QString fullReviewer = memberWith(trusted, "Reviewer");
        QCOMPARE(stored(full, fullReviewer).executionPolicy, QStringLiteral("ask"));
        const QJsonObject switched =
            command(full, "team.provider.set",
                    {{"team_id", trusted.value("id").toString()}, {"provider", "codex"}});
        QVERIFY2(switched.value("ok").toBool(), qPrintable(text(switched)));
        QVERIFY(turn(full, fullReviewer, "Ready?"));
        QCOMPARE(stored(full, fullReviewer).adapter, QStringLiteral("codex"));
        QCOMPARE(stored(full, fullReviewer).executionPolicy, QStringLiteral("full"));
    }

    // T-53: a member that already runs the given agent and model is left alone when the whole
    // team is moved, so the team's default can change without restarting its context.
    void aMemberAlreadyOnTheGivenModelIsUnchanged() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QJsonObject created = create(fixture).value("team").toObject();
        const QString teamId = created.value("id").toString();
        const QString developer = memberWith(created, "Developer 1");
        const QString reviewer = memberWith(created, "Reviewer");
        QVERIFY(command(fixture, "team.provider.set",
                        {{"team_id", teamId},
                         {"provider", "codex"},
                         {"model", "gpt-5"},
                         {"members", QJsonArray{developer}}})
                    .value("ok")
                    .toBool());
        QVERIFY(turn(fixture, developer, "Take the model"));
        QCOMPARE(stored(fixture, developer).model, QStringLiteral("gpt-5"));

        // The reviewer moves to Codex with the whole team, which takes Full access.
        const QJsonObject switched = command(fixture, "team.provider.set",
                                             {{"team_id", teamId},
                                              {"provider", "codex"},
                                              {"model", "gpt-5"},
                                              {"execution_policy", "full"},
                                              {"risk_acknowledged", true}});
        QVERIFY2(switched.value("ok").toBool(), qPrintable(text(switched)));
        QCOMPARE(resultFor(switched, developer).value("status").toString(),
                 QStringLiteral("unchanged"));
        QVERIFY(!memberOf(switched.value("team").toObject(), developer).contains("pending_switch"));
        QCOMPARE(resultFor(switched, reviewer).value("status").toString(),
                 QStringLiteral("pending"));
    }

    // T-3: Full access comes with the switch only when the user acknowledged it, as for
    // team.create, and never when the switch is refused. Every member but a Claude reviewer
    // takes it at its next turn, also one whose agent does not change.
    void fullAccessComesWithTheSwitchWhenAcknowledged() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QJsonObject created = create(fixture).value("team").toObject();
        const QString teamId = created.value("id").toString();
        const QString leader = memberWith(created, "Lead Checkout");
        const QString developer = memberWith(created, "Developer 1");
        const QString reviewer = memberWith(created, "Reviewer");
        QCOMPARE(command(fixture, "team.provider.set",
                         {{"team_id", teamId}, {"provider", "codex"}, {"execution_policy", "full"}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("execution_policy_denied"));
        QCOMPARE(command(fixture, "team.provider.set",
                         {{"team_id", teamId},
                          {"provider", "codex"},
                          {"execution_policy", "ask"},
                          {"risk_acknowledged", true}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("invalid_payload"));
        QCOMPARE(command(fixture, "team.provider.set",
                         {{"team_id", teamId},
                          {"provider", "copilot"},
                          {"execution_policy", "full"},
                          {"risk_acknowledged", true}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("provider_unavailable"));
        QCOMPARE(team(fixture, created).value("execution_policy").toString(),
                 QStringLiteral("ask"));
        QVERIFY(!updateKinds(fixture, created).contains("execution_policy_changed"));

        const QJsonObject switched = command(fixture, "team.provider.set",
                                             {{"team_id", teamId},
                                              {"provider", "codex"},
                                              {"execution_policy", "full"},
                                              {"risk_acknowledged", true}});
        QVERIFY2(switched.value("ok").toBool(), qPrintable(text(switched)));
        QCOMPARE(resultFor(switched, reviewer).value("status").toString(),
                 QStringLiteral("pending"));
        QCOMPARE(resultFor(switched, developer).value("status").toString(),
                 QStringLiteral("unchanged"));
        const QJsonObject now = team(fixture, created);
        QCOMPARE(now.value("execution_policy").toString(), QStringLiteral("full"));
        QCOMPARE(memberOf(now, leader).value("pending_policy").toString(), QStringLiteral("full"));
        QCOMPARE(memberOf(now, developer).value("pending_policy").toString(),
                 QStringLiteral("full"));
        QVERIFY(!memberOf(now, reviewer).contains("pending_policy"));
        const QStringList kinds = updateKinds(fixture, created);
        QVERIFY(kinds.contains("execution_policy_changed"));
        QVERIFY(kinds.contains("provider_set"));
        // Nothing changes before a turn: the policy waits with the member.
        QCOMPARE(stored(fixture, developer).executionPolicy, QStringLiteral("ask"));

        // A desktop composer sends the conversation's current permission with every prompt; the
        // team's Full access still reaches the member with that turn.
        const QJsonObject asked{{"options", QJsonObject{{"permission", "workspace-write"}}}};
        for (const QString& member : {leader, developer, reviewer})
            QVERIFY(turn(fixture, member, "Ready?", asked));
        QCOMPARE(stored(fixture, developer).executionPolicy, QStringLiteral("full"));
        QCOMPARE(stored(fixture, developer).adapter, QStringLiteral("codex"));
        QCOMPARE(stored(fixture, leader).executionPolicy, QStringLiteral("full"));
        QCOMPARE(stored(fixture, leader).adapter, QStringLiteral("codex"));
        QCOMPARE(stored(fixture, reviewer).executionPolicy, QStringLiteral("full"));
        QCOMPARE(stored(fixture, reviewer).adapter, QStringLiteral("codex"));
        // A member that has not taken a turn yet still waits for it.
        const QJsonObject after = team(fixture, created);
        for (const QString& member : {leader, developer})
            QVERIFY(!memberOf(after, member).contains("pending_policy"));
        QCOMPARE(
            memberOf(after, memberWith(created, "Developer 2")).value("pending_policy").toString(),
            QStringLiteral("full"));
    }

    // A provider that cannot take a turn refuses the change before anything is recorded.
    void aProviderThatIsNotReadyIsRefused() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QJsonObject created = create(fixture).value("team").toObject();
        const QJsonObject missing =
            command(fixture, "team.provider.set",
                    {{"team_id", created.value("id").toString()}, {"provider", "copilot"}});
        QCOMPARE(missing.value("error_code").toString(), QStringLiteral("provider_unavailable"));
        QVERIFY(!missing.value("error_message").toString().isEmpty());
        QCOMPARE(command(fixture, "team.provider.set",
                         {{"team_id", created.value("id").toString()}, {"provider", "gemini"}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("invalid_payload"));
        QCOMPARE(command(fixture, "team.provider.set",
                         {{"team_id", created.value("id").toString()},
                          {"provider", "claude"},
                          {"members", QJsonArray{"not-a-member"}}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("not_member"));
        const QJsonObject unchanged = team(fixture, created);
        QVERIFY(unchanged.value("provider").toString().isEmpty());
        for (const QJsonValue& value : unchanged.value("members").toArray())
            QVERIFY(!value.toObject().contains("pending_switch"));
        QVERIFY(!updateKinds(fixture, created).contains("provider_set"));
        // A turn that names such an agent is refused the same way (T-59).
        const QString developer = memberWith(created, "Developer 1");
        const QJsonObject turned = fixture.host->handleCommand(
            request("session.start_turn",
                    {{"prompt", "Switch"}, {"options", QJsonObject{{"provider", "copilot"}}}},
                    developer, 1),
            "desktop-test");
        QCOMPARE(turned.value("error_code").toString(), QStringLiteral("provider_unavailable"));
        QCOMPARE(stored(fixture, developer).adapter, QStringLiteral("codex"));
    }

    // A member that moved to a task worktree moves to Cursor too: its handoff starts a fresh
    // Cursor session in the worktree it is in now.
    void aMemberInAnotherWorktreeMovesToCursor() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QJsonObject created = create(fixture).value("team").toObject();
        const QString moved = memberWith(created, "Developer 1");
        StoredSession session = stored(fixture, moved);
        session.contextRevision = 2;
        QVERIFY(fixture.journal->upsertSession(session));
        fixture.restart();
        const QJsonObject answer = command(fixture, "team.provider.set",
                                           {{"team_id", created.value("id").toString()},
                                            {"provider", "cursor"},
                                            {"members", QJsonArray{moved}}});
        QVERIFY2(answer.value("ok").toBool(), qPrintable(text(answer)));
        QCOMPARE(resultFor(answer, moved).value("status").toString(), QStringLiteral("pending"));
        QVERIFY(memberOf(answer.value("team").toObject(), moved).contains("pending_switch"));
        QVERIFY(turn(fixture, moved, "Carry on", {{"expected_context_revision", 2}}));
        QCOMPARE(stored(fixture, moved).adapter, QStringLiteral("cursor"));
        QVERIFY(!memberOf(team(fixture, created), moved).contains("pending_switch"));
        QVERIFY(!updateKinds(fixture, created).contains("provider_switch_dropped"));
    }

    // faifocode#295: Cursor reviews as Codex does, only with Full access.
    void aCursorReviewerNeedsFullAccess() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QJsonObject created = create(fixture).value("team").toObject();
        const QJsonObject refused =
            command(fixture, "team.provider.set",
                    {{"team_id", created.value("id").toString()}, {"provider", "cursor"}});
        QCOMPARE(refused.value("error_code").toString(), QStringLiteral("reviewer_unsupported"));
        QVERIFY(refused.value("error_message")
                    .toString()
                    .startsWith("Cursor can review only with Full access."));

        const QJsonObject granted = command(fixture, "team.provider.set",
                                            {{"team_id", created.value("id").toString()},
                                             {"provider", "cursor"},
                                             {"execution_policy", "full"},
                                             {"risk_acknowledged", true}});
        QVERIFY2(granted.value("ok").toBool(), qPrintable(text(granted)));
        const QString reviewer = memberWith(created, "Reviewer");
        QCOMPARE(resultFor(granted, reviewer).value("status").toString(),
                 QStringLiteral("pending"));
        QVERIFY(turn(fixture, reviewer, "Ready?"));
        QCOMPARE(stored(fixture, reviewer).adapter, QStringLiteral("cursor"));
        QCOMPARE(stored(fixture, reviewer).executionPolicy, QStringLiteral("full"));
    }
};

QTEST_GUILESS_MAIN(TeamProviderSwitchTest)
#include "TeamProviderSwitchTest.moc"
