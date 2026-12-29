// ADR 2026-12-28 §5: team refresh and past rounds as a paired device sends and reads them, at
// the session host, held to tests/daemon/fixtures/team-refresh-v1.json. No real provider is
// started.
#include "AgentTestFixture.h"
#include "JsonShape.h"
#include "cloud/RemoteAudit.h"
#include "teams/TeamRemoteView.h"

#include <QDateTime>
#include <QFile>
#include <QStandardPaths>
#include <QTest>

using namespace agent_test;
namespace remote = faifocode::daemon::teams::remote;

namespace {

QString ahead(const int seconds) {
    return QDateTime::currentDateTimeUtc().addSecs(seconds).toString(Qt::ISODateWithMs);
}

QJsonObject member(const char* provider) { return {{"provider", provider}}; }

QJsonObject teamToCreate(const Fixture& fixture) {
    const QJsonObject developers{{"count", 1}, {"provider", "claude"}};
    const QJsonObject plan{
        {"leader", member("claude")}, {"developers", developers}, {"reviewer", member("claude")}};
    return {{"repository", fixture.directory.path()},
            {"name", "Refresh"},
            {"goal", "Ship it"},
            {"integration_branch", "integration"},
            {"plan", plan}};
}

} // namespace

class TeamRefreshRemoteTest final : public QObject {
    Q_OBJECT

  private:
    remote::Ids ids{[](const QString&) { return QStringLiteral("repository-1"); },
                    [](const QString&) { return QStringLiteral("worktree-1"); }};
    QJsonObject fixtures;
    int sent_ = 0;

    QJsonObject expected(const QString& name) {
        return fixtures.value(name).toObject().value("result").toObject();
    }

    QJsonObject phone(Fixture& fixture, const QString& type, const QJsonObject& payload,
                      const QString& commandId = {}) {
        QJsonObject message = request(type, payload);
        message.insert("message_id", commandId.isEmpty()
                                         ? QStringLiteral("paired-command-%1").arg(++sent_)
                                         : commandId);
        QJsonObject answer;
        bool answered = false;
        fixture.host->remoteTeamCommand(message, ids, [&](const QJsonObject& result) {
            answer = result;
            answered = true;
        });
        [&] { QTRY_VERIFY_WITH_TIMEOUT(answered, 10000); }();
        // A paired device never receives a local path.
        const QByteArray bytes = QJsonDocument(answer).toJson(QJsonDocument::Compact);
        [&] { QVERIFY2(!bytes.contains(fixture.directory.path().toUtf8()), bytes.constData()); }();
        return answer;
    }

    static QJsonObject local(Fixture& fixture, const QString& type, const QJsonObject& payload) {
        return fixture.host->handleCommand(request(type, payload), "desktop-test");
    }

    static void refreshShape(QJsonObject actual, const QJsonObject& fixture, const QString& path) {
        // The Refresh fixture predates the additive paired Planning summary.
        auto team = actual.value("team").toObject();
        QCOMPARE(team.take("planning"), QJsonValue(QJsonValue::Null));
        actual.insert("team", team);
        sameShape(actual, fixture, path);
    }

  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QFile file(QStringLiteral(FAIFOCODE_TEST_FIXTURES "/team-refresh-v1.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        fixtures = QJsonDocument::fromJson(file.readAll()).object();
        QVERIFY(!fixtures.isEmpty());
    }

    void refreshAndPastRoundsHaveTheSharedShapes() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QJsonObject created = local(fixture, "team.create", teamToCreate(fixture));
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        const QString id = created["team"]["id"].toString();
        const QString leader = created["team"]["members"][0]["session_id"].toString();
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(leader, "turn.completed") >= 1, 8000);

        // One done task and one answered decision to archive.
        QVERIFY(fixture
                    .agents(leader, "agents.team_task_create",
                            {{"title", "Archived work"},
                             {"lane", "web"},
                             {"description", "What the archived task asked for."},
                             {"criteria", QJsonArray{"The rows match"}}})
                    .value("ok")
                    .toBool());
        const QJsonObject moved = local(fixture, "team.task.move",
                                        {{"team_id", id},
                                         {"task_id", "T-1"},
                                         {"state", "done"},
                                         {"user_override", true},
                                         {"note", "Done by hand."}});
        QVERIFY2(moved.value("ok").toBool(), qPrintable(agent_test::text(moved)));
        QVERIFY(fixture
                    .agents(leader, "agents.team_decision_raise",
                            {{"question", "Which form?"},
                             {"context", "The phone reads the rows."},
                             {"choices", QJsonArray{"Summary", "Full"}},
                             {"recommended", "Summary"},
                             {"task_id", "T-1"}})
                    .value("ok")
                    .toBool());
        const QJsonObject answered =
            local(fixture, "team.decision.answer",
                  {{"team_id", id}, {"decision_id", "D-1"}, {"choice", "Summary"}});
        QVERIFY2(answered.value("ok").toBool(), qPrintable(agent_test::text(answered)));

        QJsonObject got;
        const auto idle = [&] {
            got = local(fixture, "team.get", {{"team_id", id}});
            return got.value("refresh").toObject().value("available").toBool();
        };
        QTRY_VERIFY2_WITH_TIMEOUT(
            idle(), qPrintable(agent_test::text(got.value("refresh").toObject())), 10000);

        const QJsonObject before = phone(fixture, "team.get", {{"team_id", id}});
        sameShape(before["refresh"], expected("teamGetIdle").value("refresh"), "refresh");
        const qint64 revision = before["team"]["revision"].toInteger();
        const QJsonObject unchanged =
            phone(fixture, "team.get", {{"team_id", id}, {"known_revision", revision}});
        sameShape(unchanged, expected("teamGetUnchanged"), "teamGetUnchanged");

        const QJsonObject asked{
            {"team_id", id}, {"expected_revision", revision}, {"expires_at", ahead(480)}};
        const auto with = [&](const QString& key, const QJsonValue& value) {
            QJsonObject payload = asked;
            payload.insert(key, value);
            return payload;
        };
        // What never runs.
        for (const QJsonValue& expires :
             {QJsonValue(QJsonValue::Undefined), QJsonValue(ahead(13 * 60)),
              QJsonValue("2026-12-28T10:00:00"), QJsonValue("2026-12-28T10:00:00+07:00")}) {
            QJsonObject payload = asked;
            payload.remove("expires_at");
            if (!expires.isUndefined())
                payload.insert("expires_at", expires);
            QCOMPARE(phone(fixture, "team.refresh", payload)["error_code"].toString(),
                     "invalid_payload");
        }
        const QJsonObject expired =
            phone(fixture, "team.refresh", with("expires_at", ahead(-3 * 60)));
        QCOMPARE(expired["error_code"], expected("requestExpired")["error_code"]);
        QCOMPARE(expired["error_message"], expected("requestExpired")["error_message"]);
        sameShape(expired, expected("requestExpired"), "requestExpired");
        const QJsonObject unconfirmed =
            phone(fixture, "team.refresh", with("delete_history", true));
        QCOMPARE(unconfirmed["error_code"], expected("confirmationRequired")["error_code"]);
        QCOMPARE(unconfirmed["error_message"], expected("confirmationRequired")["error_message"]);
        sameShape(unconfirmed, expected("confirmationRequired"), "confirmationRequired");
        const QJsonObject stale =
            phone(fixture, "team.refresh", with("expected_revision", revision + 1));
        QCOMPARE(stale["error_code"], expected("staleTeam")["error_code"]);
        QCOMPARE(stale["error_message"], expected("staleTeam")["error_message"]);
        refreshShape(stale, expected("staleTeam"), "staleTeam");
        QCOMPARE(phone(fixture, "team.rounds.list", {{"team_id", id}})["rounds"].toArray().size(),
                 0);

        // Within the tolerated clock difference, and delivered twice.
        QJsonObject payload = with("delete_history", true);
        payload.insert("confirmation", "DELETE");
        payload.insert("expires_at", ahead(-60));
        const QJsonObject refreshed = phone(fixture, "team.refresh", payload, "refresh-1");
        QVERIFY2(refreshed["ok"].toBool(), qPrintable(agent_test::text(refreshed)));
        refreshShape(refreshed, expected("refresh"), "refresh");
        // A paired device's refresh asks the leader to hand over too.
        QCOMPARE(fixture.journal->teamDocuments()
                     .first()
                     .value("leader_handover")
                     .toObject()
                     .value("source")
                     .toString(),
                 QStringLiteral("team_refresh"));
        const QJsonObject draining = phone(fixture, "team.get", {{"team_id", id}});
        sameShape(draining.value("refresh").toObject().value("history_deletion"),
                  expected("teamGetHistoryDraining")
                      .value("refresh")
                      .toObject()
                      .value("history_deletion"),
                  "history_deletion");
        fixture.restart();
        payload.insert("expires_at", ahead(-3600));
        QCOMPARE(phone(fixture, "team.refresh", payload, "refresh-1"), refreshed);

        const QJsonObject rounds = phone(fixture, "team.rounds.list", {{"team_id", id}});
        sameShape(rounds, expected("roundsList"), "roundsList");
        QCOMPARE(rounds["rounds"].toArray().size(), 1);
        for (const auto& [section, name] :
             {std::pair{"tasks", "roundGetTasks"}, std::pair{"decisions", "roundGetDecisions"},
              std::pair{"updates", "roundGetUpdates"}}) {
            const QJsonObject page = phone(fixture, "team.round.get",
                                           {{"team_id", id}, {"round", 1}, {"section", section}});
            QVERIFY2(page["ok"].toBool(), qPrintable(agent_test::text(page)));
            QVERIFY(!page[section].toArray().isEmpty());
            // next_before is there only when there is more.
            QJsonObject shape = expected(name);
            if (!page["has_more"].toBool())
                shape.remove("next_before");
            sameShape(page, shape, name);
        }
        const QJsonObject first =
            phone(fixture, "team.round.get",
                  {{"team_id", id}, {"round", 1}, {"section", "updates"}, {"limit", 1}});
        sameShape(first, expected("roundGetUpdates"), "firstPage");

        const QJsonObject archived =
            phone(fixture, "team.task.get", {{"team_id", id}, {"task_id", "T-1"}, {"round", 1}});
        sameShape(archived, expected("archivedTaskGet"), "archivedTaskGet");
        QCOMPARE(archived["task"]["archived_round"].toInt(), 1);
        for (const QJsonValue& round : {QJsonValue(0), QJsonValue("1"), QJsonValue(1.5)})
            QCOMPARE(phone(fixture, "team.task.get",
                           {{"team_id", id}, {"task_id", "T-1"}, {"round", round}})["error_code"]
                         .toString(),
                     "invalid_payload");
        const QJsonObject missing =
            phone(fixture, "team.round.get", {{"team_id", id}, {"round", 9}});
        QCOMPARE(missing["error_code"], expected("roundNotFound")["error_code"]);
        QCOMPARE(missing["error_message"], expected("roundNotFound")["error_message"]);
        const QJsonObject changed =
            phone(fixture, "team.task.update",
                  {{"team_id", id},
                   {"task_id", "T-1"},
                   {"title", "Again"},
                   {"expected_revision", refreshed["team"]["revision"].toInteger()}});
        QCOMPARE(changed["error_code"], expected("taskArchived")["error_code"]);
        sameShape(changed, expected("taskArchived"), "taskArchived");
    }

    void aBusyTeamSaysWhy() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const QJsonObject created = local(fixture, "team.create", teamToCreate(fixture));
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        const QString id = created["team"]["id"].toString();
        const QString leader = created["team"]["members"][0]["session_id"].toString();
        // The leader's first turn is still running right after the team was made.
        const QJsonObject got = phone(fixture, "team.get", {{"team_id", id}});
        QVERIFY2(!got["refresh"]["available"].toBool(), qPrintable(agent_test::text(got)));
        const QJsonObject busy = phone(fixture, "team.refresh",
                                       {{"team_id", id},
                                        {"expected_revision", got["team"]["revision"].toInteger()},
                                        {"expires_at", ahead(480)}});
        QCOMPARE(busy["error_code"], expected("teamBusy")["error_code"]);
        QCOMPARE(busy["error_message"], expected("teamBusy")["error_message"]);
        QJsonObject shape = expected("teamBusy");
        QJsonObject answer = busy;
        // Which blockers there are differs; each has the shape of its kind.
        QJsonArray known = shape.take("blockers").toArray();
        for (const QJsonValue& example :
             expected("teamGetBusy").value("refresh").toObject().value("blockers").toArray())
            known.append(example);
        for (const QJsonValue& value : answer.take("blockers").toArray()) {
            const QString kind = value["kind"].toString();
            bool found = false;
            for (const QJsonValue& example : known)
                if (example["kind"].toString() == kind) {
                    sameShape(value, example, "blockers." + kind);
                    found = true;
                }
            QVERIFY2(found, qPrintable(kind));
        }
        refreshShape(answer, shape, "teamBusy");
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(leader, "turn.completed") >= 1, 8000);
    }

    // Refreshing is recorded in the remote access log; reading past rounds is not.
    void onlyTheRefreshIsRecorded() {
        using faifocode::daemon::remoteCommandMayChange;
        QVERIFY(remoteCommandMayChange("team.refresh"));
        QVERIFY(!remoteCommandMayChange("team.rounds.list"));
        QVERIFY(!remoteCommandMayChange("team.round.get"));
    }
};

QTEST_GUILESS_MAIN(TeamRefreshRemoteTest)
#include "TeamRefreshRemoteTest.moc"
