// ADR 2026-12-30: how long what can wait is held for a team's leader, from Settings → Teams or
// the team's own values. The coordinator runs on a real journal with a fake runtime; messages
// between members go through the real broker with scripted fake providers.
#include "AgentTestFixture.h"
#include "TeamFakeHost.h"
#include "storage/LocalJournal.h"
#include "teams/LeaderUpdates.h"

#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace faifocode::daemon;
using namespace team_test;
using Class = leader_updates::Class;

namespace {

class Coordinator final : public TeamCoordinator {
  public:
    using TeamCoordinator::mutableTeam;
    using TeamCoordinator::TeamCoordinator;
};

QString ago(const int seconds) {
    return QDateTime::currentDateTimeUtc().addSecs(-seconds).toString(Qt::ISODateWithMs);
}

QJsonObject holds(const int routine, const int reply, const bool info = true) {
    return {{"hold_seconds", routine}, {"reply_hold_seconds", reply}, {"info_rides", info}};
}

} // namespace

class TeamLeaderUpdatesTest final : public QObject {
    Q_OBJECT

  private:
    QTemporaryDir directory_;
    FakeHost host_;
    std::unique_ptr<LocalJournal> journal_;
    std::unique_ptr<Coordinator> teams_;
    qint64 team_{0};
    QString task_;

    const Team& team() { return *teams_->team(team_); }

    // An update that waits for the leader, written `seconds` ago.
    void append(const QString& kind, const QString& text, const int seconds = 0,
                const QJsonObject& data = {}) {
        QVERIFY(journal_
                    ->appendTeamUpdate({.teamId = team_,
                                        .at = ago(seconds),
                                        .actor = "daemon",
                                        .kind = kind,
                                        .taskId = task_,
                                        .text = text,
                                        .data = data,
                                        .actionable = true})
                    .has_value());
    }
    // The end of the leader's turn, when a digest that is due goes out.
    QStringList digests() {
        teams_->memberTurnEnded("lead");
        QTest::qWait(30);
        QStringList bodies;
        for (const TeamMessage& message : host_.of("digest"))
            if (message.toSession == "lead")
                bodies.append(message.body);
        return bodies;
    }
    void settings(const QJsonObject& value) {
        const auto error = teams_->updateTeamSettings({{"leader_updates", value}});
        QVERIFY2(!error, qPrintable(error ? error->message : QString{}));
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
        teams_ = std::make_unique<Coordinator>(journal_.get(), &host_);
        teams_->load();
        team_ = teams_->create(standardTeam(), "user").teamId;
        QVERIFY(team_ > 0);
        QVERIFY(teams_
                    ->createTask(team_, {.title = "Cart", .lane = "Web", .criteria = {"Works"}},
                                 "lead", &task_)
                    .ok());
        QVERIFY(teams_->assignTask(team_, task_, "dev1", "lead").ok());
        QVERIFY(teams_->moveTask(team_, task_, state::inProgress, "dev1").ok());
        // What the set-up wrote is not what a test is about.
        QVERIFY(journal_->markTeamUpdatesDigested(
            team_, journal_->teamUpdates(team_, false, -1).last().id));
        host_.messages.clear();
    }

    void eachUpdateHasItsClass_data() {
        QTest::addColumn<QString>("kind");
        QTest::addColumn<QString>("actor");
        QTest::addColumn<QJsonObject>("data");
        QTest::addColumn<int>("expected");
        const auto row = [](const char* name, const char* kind, const Class expected,
                            const QJsonObject& data = {}, const char* actor = "daemon") {
            QTest::newRow(name) << kind << actor << data << int(expected);
        };
        row("idle developer", "idle_developer", Class::Routine);
        row("ready to merge", "merge_ready", Class::Routine);
        row("in review", "state", Class::Routine, {{"to", state::inReview}});
        row("ready", "state", Class::Info, {{"to", state::ready}});
        row("linked pull request", "pull_request_linked", Class::Info);
        row("merge seen", "merge_observed", Class::Info);
        row("blocked", "state", Class::Now, {{"to", state::blocked}});
        row("findings", "verdict", Class::Now, {{"verdict", "findings"}});
        row("goal reached", "goal_reached", Class::Now);
        row("stalled", "stalled", Class::Now);
        row("a kind nobody listed", "something_new", Class::Now);
        row("the user's move", "state", Class::Now, {{"to", state::done}}, "user");
        row("the user's merge", "merge_ready", Class::Now, {}, "user");
    }
    void eachUpdateHasItsClass() {
        QFETCH(QString, kind);
        QFETCH(QString, actor);
        QFETCH(QJsonObject, data);
        QFETCH(int, expected);
        const TeamUpdateRecord update{
            .teamId = team_, .actor = actor, .kind = kind, .taskId = task_, .data = data};
        QCOMPARE(int(leader_updates::classOf(team(), update)), expected);
    }

    // It only informs while its task cannot be merged, or when the merge has its own update.
    void aCleanReviewWaitsForItsMergeCheck() {
        const TeamUpdateRecord clean{.teamId = team_,
                                     .actor = "rev",
                                     .kind = "verdict",
                                     .taskId = task_,
                                     .data = {{"verdict", "no_findings"}}};
        Task* task = teams_->mutableTeam(team_)->task(task_);
        task->state = state::ready;
        QCOMPARE(leader_updates::classOf(team(), clean), Class::Info);
        task->mergeOffered = true;
        teams_->mutableTeam(team_)->mergePolicy = "user";
        QCOMPARE(leader_updates::classOf(team(), clean), Class::Routine);
        teams_->mutableTeam(team_)->mergePolicy = role::leader;
        QCOMPARE(leader_updates::classOf(team(), clean), Class::Info);
        task->state = state::inReview;
        QCOMPARE(leader_updates::classOf(team(), clean), Class::Routine);
    }

    void routineUpdatesWaitForTheHold() {
        append("review_requested", "T-1 waits for a review.");
        QVERIFY(digests().isEmpty());
        // A second one does not start the time again.
        append("review_requested", "T-1 waits for another look.", 121);
        const QStringList sent = digests();
        QCOMPARE(sent.size(), 1);
        QVERIFY2(sent.first().contains("waits for a review"), qPrintable(sent.first()));
        // Nothing is left to send.
        QCOMPARE(digests().size(), 1);
    }

    void whatOnlyInformsRidesAlong() {
        append("pull_request_linked", "Pull request 7 is linked.", 9 * 60);
        QVERIFY(digests().isEmpty());
        append("review_requested", "T-1 waits for a review.", 121);
        const QStringList sent = digests();
        QCOMPARE(sent.size(), 1);
        QVERIFY2(sent.first().contains("Pull request 7"), qPrintable(sent.first()));
        // Alone, it goes out after ten minutes.
        append("pull_request_linked", "Pull request 8 is linked.", 10 * 60 + 1);
        QCOMPARE(digests().size(), 2);
        // Without the option it is a routine update.
        settings(holds(120, 30, false));
        append("pull_request_linked", "Pull request 9 is linked.", 121);
        QCOMPARE(digests().size(), 3);
    }

    void aBlockedTaskTakesTheRestAlong() {
        append("review_requested", "T-1 waits for a review.");
        append("pull_request_linked", "Pull request 7 is linked.");
        QVERIFY(digests().isEmpty());
        // No turn of the leader's ends here: the update sends it by itself.
        QVERIFY(teams_->moveTask(team_, task_, state::blocked, "dev1", "Which endpoint?").ok());
        QTRY_COMPARE_WITH_TIMEOUT(host_.of("digest").size(), 1, 1000);
        const QString body = host_.of("digest").first().body;
        for (const QString& part : {"Which endpoint?", "waits for a review", "Pull request 7"})
            QVERIFY2(body.contains(part), qPrintable(part + "\n" + body));
    }

    void offSendsAtTheEndOfTheTurnAsBefore() {
        settings(holds(0, 0, false));
        append("review_requested", "T-1 waits for a review.");
        QCOMPARE(digests().size(), 1);
    }

    // Settings are those of teams that already run; a team's own values come first.
    void settingsApplyToTeamsThatAlreadyRun() {
        append("review_requested", "T-1 waits for a review.", 61);
        QVERIFY(digests().isEmpty());
        settings(holds(60, 30));
        // Sent without waiting for anything else to happen in the team.
        QTRY_COMPARE_WITH_TIMEOUT(host_.of("digest").size(), 1, 1000);

        QVERIFY(teams_->update(team_, {{"leader_updates", holds(900, 0)}}, "user").ok());
        append("review_requested", "T-1 waits for a review.", 61);
        QCOMPARE(digests().size(), 1);
        settings(holds(0, 0));
        QCOMPARE(digests().size(), 1);
        QVERIFY(teams_->update(team_, {{"leader_updates", QJsonValue::Null}}, "user").ok());
        QTRY_COMPARE_WITH_TIMEOUT(host_.of("digest").size(), 2, 1000);
    }

    void valuesAreCheckedAndKept() {
        const QJsonObject standard = teams_->teamSettings().value("leader_updates").toObject();
        QCOMPARE(standard, holds(120, 30));
        QCOMPARE(teams_->teamSettings().value("leader_updates_default").toObject(), standard);
        QVERIFY(toJson(team()).value("leader_updates").isNull());
        for (const QJsonValue& bad :
             {QJsonValue(holds(30, 30)), QJsonValue(holds(90, 30)), QJsonValue(holds(960, 30)),
              QJsonValue(holds(-60, 30)), QJsonValue(holds(120, 45)),
              QJsonValue(QJsonObject{{"hold_seconds", 60}}), QJsonValue(120),
              QJsonValue(QJsonObject{
                  {"hold_seconds", "60"}, {"reply_hold_seconds", 30}, {"info_rides", true}})}) {
            const auto refused = teams_->updateTeamSettings({{"leader_updates", bad}});
            QVERIFY(refused && refused->code == "invalid_payload");
            QVERIFY(!teams_->update(team_, {{"leader_updates", bad}}, "user").ok());
        }
        // Settings always have values; only a team can go without its own.
        QVERIFY(teams_->updateTeamSettings({{"leader_updates", QJsonValue::Null}}));
        QCOMPARE(teams_->teamSettings().value("leader_updates").toObject(), standard);

        settings(holds(300, 0, false));
        QVERIFY(teams_->update(team_, {{"leader_updates", holds(60, 120)}}, "user").ok());
        teams_ = std::make_unique<Coordinator>(journal_.get(), &host_);
        teams_->load();
        QCOMPARE(teams_->teamSettings().value("leader_updates").toObject(), holds(300, 0, false));
        QCOMPARE(toJson(team()).value("leader_updates").toObject(), holds(60, 120));
        // The turn budget is another setting of the same record.
        QVERIFY(!teams_->updateTeamSettings({{"turn_budget", 70}}));
        QCOMPARE(teams_->teamSettings().value("leader_updates").toObject(), holds(300, 0, false));
    }

    void onlyMessagesWithoutHurryWait() {
        AgentMessageRecord message;
        message.fromSession = "dev1";
        message.toSession = "lead";
        message.kind = "notice";
        const LeaderHolds standard;
        const auto delay = [&] { return leader_updates::delayMs(team(), message, standard); };
        QCOMPARE(delay(), 120'000);
        message.kind = "reply";
        QCOMPARE(delay(), 30'000);
        message.expectReply = true;
        QCOMPARE(delay(), 0);
        message.expectReply = false;
        message.urgent = true;
        QCOMPARE(delay(), 0);
        message.urgent = false;
        message.kind = "request";
        QCOMPARE(delay(), 0);
        message.kind = "notice";
        message.toSession = "dev2";
        QCOMPARE(delay(), 0);
        message.toSession = "lead";
        message.fromSession = "somebody-else";
        QCOMPARE(delay(), 0);
    }

    // An idle leader whose turn waits says with how much and until when; one at work, or a team
    // that is paused, does not.
    void theTeamSaysWhatItsIdleLeaderWaitsWith() {
        host_.setIdle("lead", true);
        const auto shown = [this] {
            return teams_->directoryJson(team()).value("leader_waiting").toObject();
        };
        const auto refresh = [this] {
            teams_->noteLeaderWaiting(team_);
            QTest::qWait(20);
        };
        refresh();
        QVERIFY(shown().isEmpty());

        append("review_requested", "T-1 waits for a review.", 30);
        QSignalSpy changed(teams_.get(), &TeamCoordinator::teamChanged);
        refresh();
        QCOMPARE(shown().value("count").toInt(), 1);
        const auto due = QDateTime::fromString(shown().value("due_at").toString(), Qt::ISODate);
        const qint64 left = QDateTime::currentDateTimeUtc().secsTo(due);
        QVERIFY2(left >= 85 && left <= 91, qPrintable(QString::number(left)));
        QCOMPARE(changed.size(), 1);
        // The same again is no news.
        refresh();
        QCOMPARE(changed.size(), 1);

        append("review_requested", "T-1 waits for another look.");
        refresh();
        QCOMPARE(shown().value("count").toInt(), 2);
        QCOMPARE(changed.size(), 2);

        host_.setIdle("lead", false);
        refresh();
        QVERIFY(shown().isEmpty());
        QCOMPARE(changed.size(), 3);
        host_.setIdle("lead", true);
        refresh();
        QCOMPARE(shown().value("count").toInt(), 2);

        QVERIFY(teams_->update(team_, {{"paused", true}}, "user").ok());
        QTest::qWait(20);
        QVERIFY(shown().isEmpty());
        QVERIFY(teams_->update(team_, {{"paused", false}}, "user").ok());
        settings(holds(0, 0, false));
        refresh();
        QVERIFY(shown().isEmpty());
    }

    // Through the broker: a notice waits, the sender is told so, and a request takes it along.
    void aNoticeToTheLeaderGoesWithTheNextRequest() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open(false, true));
        const auto command = [&](const QString& type, const QJsonObject& payload) {
            return fixture.host->handleCommand(agent_test::request(type, payload), "desktop-test");
        };
        const QJsonObject created = command(
            "team.create",
            {{"repository", fixture.directory.path()},
             {"name", "Holds"},
             {"goal", "Ship it"},
             {"integration_branch", "integration"},
             {"plan", QJsonObject{{"leader", QJsonObject{{"provider", "claude"}}},
                                  {"developers", QJsonObject{{"count", 1}, {"provider", "claude"}}},
                                  {"reviewer", QJsonObject{{"provider", "claude"}}}}}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        const QJsonObject team = created.value("team").toObject();
        const QString id = team.value("id").toString();
        QString leader, developer;
        for (const QJsonValue& member : team.value("members").toArray()) {
            const QString role = member["role"].toString();
            if (role == "leader")
                leader = member["session_id"].toString();
            else if (role == "developer")
                developer = member["session_id"].toString();
        }
        const auto idle = [&](const QString& session) {
            for (const StoredSession& stored : fixture.journal->sessions())
                if (stored.id == session)
                    return stored.state == "ready";
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(leader, "turn.completed") >= 1, 8000);
        QTRY_VERIFY_WITH_TIMEOUT(idle(leader), 8000);
        const auto send = [&](const QString& text, const bool expectReply) {
            return fixture.agents(
                developer, "agents.send",
                {{"to", fixture.number(leader)}, {"text", text}, {"expect_reply", expectReply}});
        };
        const auto stateOf = [&](const QJsonObject& receipt) {
            return fixture.journal->agentMessage(receipt.value("message_id").toString())->state;
        };
        const int turns = fixture.count(leader, "turn.started");
        const QJsonObject notice = send("The branch is pushed.", false);
        QCOMPARE(notice.value("delivery").toString(), "queued");
        QVERIFY(notice.value("note").toString().contains("Do not send it again"));
        QTest::qWait(300);
        QCOMPARE(stateOf(notice), "queued");
        QCOMPARE(fixture.count(leader, "turn.started"), turns);
        const auto waiting = [&] {
            return command("team.get", {{"team_id", id}})
                .value("team")
                .toObject()
                .value("leader_waiting")
                .toObject()
                .value("count")
                .toInt();
        };
        QTRY_COMPARE_WITH_TIMEOUT(waiting(), 1, 2000);

        const QJsonObject request = send("Which endpoint?", true);
        QCOMPARE(request.value("delivery").toString(), "starting");
        QTRY_VERIFY_WITH_TIMEOUT(stateOf(request) != "queued", 8000);
        QVERIFY(stateOf(notice) != "queued");
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(leader, "turn.started"), turns + 1, 8000);
        QTRY_COMPARE_WITH_TIMEOUT(waiting(), 0, 8000);

        // Turning the holds off delivers what waits.
        QTRY_VERIFY_WITH_TIMEOUT(idle(leader), 8000);
        const QJsonObject second = send("The docs are updated.", false);
        QCOMPARE(second.value("delivery").toString(), "queued");
        QVERIFY(command("team.settings.update", {{"leader_updates", holds(0, 0)}})
                    .value("ok")
                    .toBool());
        QTRY_VERIFY_WITH_TIMEOUT(stateOf(second) != "queued", 8000);
        QVERIFY(command("team.get", {{"team_id", id}})
                    .value("team")
                    .toObject()
                    .contains("leader_updates"));
    }
};

QTEST_GUILESS_MAIN(TeamLeaderUpdatesTest)
#include "TeamLeaderUpdatesTest.moc"
