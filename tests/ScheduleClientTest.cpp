#include "schedules/ScheduleClient.h"
#include "schedule/ScheduleRule.h"
#include "schedules/ScheduleRules.h"

#include <QJsonArray>
#include <QTimeZone>
#include <QtTest>

using namespace faifocode;

namespace {

QJsonObject conversationSchedule() {
    return {{QStringLiteral("id"), QStringLiteral("morning")},
            {QStringLiteral("name"), QStringLiteral("Morning")},
            {QStringLiteral("enabled"), true},
            {QStringLiteral("prompt"), QStringLiteral("Say hello")},
            {QStringLiteral("target"),
             QJsonObject{{QStringLiteral("kind"), QStringLiteral("conversation")},
                         {QStringLiteral("session_id"), QStringLiteral("sess-1")}}},
            {QStringLiteral("rule"),
             QStringLiteral(
                 "{\"kind\":\"daily\",\"time\":\"08:00\",\"time_zone\":\"Asia/Ho_Chi_Minh\"}")},
            {QStringLiteral("busy_policy"), QStringLiteral("queue")},
            {QStringLiteral("missed_policy"), QStringLiteral("run_once")},
            {QStringLiteral("created_by"), QStringLiteral("user")},
            {QStringLiteral("created_at"), QStringLiteral("2026-11-13T01:00:00Z")},
            {QStringLiteral("updated_at"), QStringLiteral("2026-11-13T01:00:00Z")},
            {QStringLiteral("next_run_at"), QStringLiteral("2026-11-14T01:00:00Z")},
            {QStringLiteral("last_run_at"), QString{}}};
}

QJsonObject teamStartSchedule() {
    QJsonObject schedule = conversationSchedule();
    schedule.insert(QStringLiteral("id"), QStringLiteral("kickoff"));
    schedule.insert(QStringLiteral("name"), QStringLiteral("Kickoff"));
    schedule.insert(QStringLiteral("prompt"), QString{});
    schedule.insert(QStringLiteral("target"),
                    QJsonObject{{QStringLiteral("kind"), QStringLiteral("team_start")},
                                {QStringLiteral("team_id"), QStringLiteral("team-1")}});
    schedule.insert(
        QStringLiteral("rule"),
        QStringLiteral(
            "{\"at\":\"2026-11-14T22:00\",\"kind\":\"once\",\"time_zone\":\"Asia/Ho_Chi_Minh\"}"));
    return schedule;
}

ScheduleEdit dailyEdit() {
    ScheduleEdit edit;
    edit.name = QStringLiteral("Morning");
    edit.prompt = QStringLiteral("Say hello");
    edit.rule.kind = QStringLiteral("daily");
    edit.rule.time = QStringLiteral("08:00");
    edit.rule.timezone = QStringLiteral("Asia/Ho_Chi_Minh");
    edit.busyPolicy = QStringLiteral("queue");
    edit.missedPolicy = QStringLiteral("run_once");
    return edit;
}

QJsonObject run(const QString& id) {
    return {{QStringLiteral("id"), id},
            {QStringLiteral("schedule_id"), QStringLiteral("morning")},
            {QStringLiteral("scheduled_for"), QStringLiteral("2026-11-14T01:00:00Z")},
            {QStringLiteral("started_at"), QString{}},
            {QStringLiteral("finished_at"), QString{}},
            {QStringLiteral("status"), QStringLiteral("succeeded")},
            {QStringLiteral("session_id"), QStringLiteral("sess-1")},
            {QStringLiteral("turn_id"), QString{}},
            {QStringLiteral("error_code"), QString{}},
            {QStringLiteral("error_message"), QString{}}};
}

} // namespace

class ScheduleClientTest final : public QObject {
    Q_OBJECT

  private slots:
    void summarizesDailyInTheRuleZone();
    void rejectsEmptyPromptBadIntervalAndTeamStartConstraints();
    void teamStartUpdateKeepsTheTargetAndClearsThePrompt();
    void leavesAnUnknownRuleUntouched();
    void readsTheOldZoneKeyAndWritesTheDaemons();
    void namesTheZoneOfAMachineInAnotherOne();
    void aLostMachineKeepsItsListReadOnly();
    void anOlderAnswerKeepsWhatAnEventBrought_data();
    void anOlderAnswerKeepsWhatAnEventBrought();
    void aRuleNamesTheOffsetOfItsOwnDate();
    void theNextRunIsTheDaemons_data();
    void theNextRunIsTheDaemons();
    void eventsUpdateTheCacheWithoutAnotherList();
    void pagesRunsAndIgnoresADuplicateEvent();
    void notImplementedLeavesTheScheduleInPlace();
};

void ScheduleClientTest::summarizesDailyInTheRuleZone() {
    QCOMPARE(scheduleRuleSummary(conversationSchedule().value(QStringLiteral("rule")).toString()),
             QStringLiteral("Daily 08:00 (GMT+7)"));
    QCOMPARE(scheduleTargetLabel(conversationSchedule().value(QStringLiteral("target")).toObject()),
             QStringLiteral("#sess-1"));
    QCOMPARE(scheduleTargetLabel({{"kind", "new"}, {"provider", "grok"}}),
             QStringLiteral("New conversation each run · Grok Build"));
}

void ScheduleClientTest::rejectsEmptyPromptBadIntervalAndTeamStartConstraints() {
    ScheduleEdit edit = dailyEdit();
    edit.prompt = QStringLiteral("  ");
    const EditIssue empty = validateScheduleEdit(conversationSchedule(), edit);
    QCOMPARE(empty.code, QStringLiteral("empty_prompt"));
    QCOMPARE(empty.field, QStringLiteral("prompt"));

    edit = dailyEdit();
    edit.rule.kind = QStringLiteral("interval");
    edit.rule.everyHours = 25;
    edit.rule.anchor = QStringLiteral("2026-11-13T15:00");
    QCOMPARE(validateScheduleEdit(conversationSchedule(), edit).code,
             QStringLiteral("invalid_rule"));

    edit = dailyEdit();
    edit.rule.kind = QStringLiteral("weekly");
    edit.rule.time = QStringLiteral("17:00");
    edit.rule.days.clear();
    QCOMPARE(validateScheduleEdit(conversationSchedule(), edit).message,
             QStringLiteral("Choose at least one weekday."));

    edit = dailyEdit();
    edit.prompt = QStringLiteral("nope");
    const EditIssue prompt = validateScheduleEdit(teamStartSchedule(), edit);
    QCOMPARE(prompt.code, QStringLiteral("prompt_not_allowed"));

    edit.prompt.clear();
    edit.rule.kind = QStringLiteral("daily");
    QCOMPARE(validateScheduleEdit(teamStartSchedule(), edit).code, QStringLiteral("invalid_rule"));

    edit.rule.kind = QStringLiteral("once");
    edit.rule.at = QStringLiteral("2026-11-14T22:00");
    edit.missedPolicy = QStringLiteral("skip");
    const EditIssue missed = validateScheduleEdit(teamStartSchedule(), edit);
    QCOMPARE(missed.code, QStringLiteral("team_start_constraint"));
    QCOMPARE(missed.field, QStringLiteral("missed_policy"));
}

void ScheduleClientTest::teamStartUpdateKeepsTheTargetAndClearsThePrompt() {
    ScheduleEdit edit = dailyEdit();
    edit.name = QStringLiteral("Kickoff");
    edit.prompt = QStringLiteral("   ");
    edit.rule.kind = QStringLiteral("once");
    edit.rule.at = QStringLiteral("2026-11-14T22:00");
    const QJsonObject payload = scheduleUpdatePayload(teamStartSchedule(), edit);
    QCOMPARE(payload.value(QStringLiteral("prompt")).toString(), QString{});
    QCOMPARE(
        payload.value(QStringLiteral("target")).toObject().value(QStringLiteral("kind")).toString(),
        QStringLiteral("team_start"));
    QVERIFY(!scheduleUpdatePayload(conversationSchedule(), dailyEdit())
                 .contains(QStringLiteral("target")));
}

void ScheduleClientTest::leavesAnUnknownRuleUntouched() {
    const QString raw =
        QStringLiteral("{\"kind\":\"daily\",\"time\":\"08:00\",\"time_zone\":\"UTC\",\"extra\":1}");
    QVERIFY(!scheduleRuleFromText(raw));
    QCOMPARE(scheduleRuleSummary(raw), QStringLiteral("Custom rule"));
    ScheduleEdit edit = dailyEdit();
    edit.preservedRule = raw;
    QCOMPARE(scheduleUpdatePayload(conversationSchedule(), edit)
                 .value(QStringLiteral("rule"))
                 .toString(),
             raw);
    QVERIFY(validateScheduleEdit(conversationSchedule(), edit).ok());
}

void ScheduleClientTest::readsTheOldZoneKeyAndWritesTheDaemons() {
    const auto old = scheduleRuleFromText(
        QStringLiteral("{\"kind\":\"daily\",\"time\":\"08:00\",\"timezone\":\"Asia/Tokyo\"}"));
    QVERIFY(old.has_value());
    QCOMPARE(old->timezone, QStringLiteral("Asia/Tokyo"));
    // The daemon refuses a rule without `time_zone`.
    const QString written = scheduleRuleText(*old);
    QCOMPARE(written, QStringLiteral(
                          "{\"kind\":\"daily\",\"time\":\"08:00\",\"time_zone\":\"Asia/Tokyo\"}"));
    QCOMPARE(scheduleRuleSummary(written), QStringLiteral("Daily 08:00 (GMT+9)"));
    // Saving an edit of such a schedule keeps its zone under the daemon's key.
    ScheduleEdit edit = dailyEdit();
    edit.rule = *old;
    QCOMPARE(scheduleUpdatePayload(conversationSchedule(), edit)
                 .value(QStringLiteral("rule"))
                 .toString(),
             written);
}

void ScheduleClientTest::namesTheZoneOfAMachineInAnotherOne() {
    const QString here = QString::fromUtf8(QTimeZone::systemTimeZoneId());
    ScheduleClient client;
    QVERIFY(!client.namesTimeZones());
    client.setMachine(QStringLiteral("build"), here);
    QVERIFY(!client.namesTimeZones());
    client.setMachine(QStringLiteral("build"), here == QStringLiteral("Asia/Tokyo")
                                                   ? QStringLiteral("Europe/Paris")
                                                   : QStringLiteral("Asia/Tokyo"));
    QVERIFY(client.namesTimeZones());
    // An older daemon does not say its zone, so each time says its own.
    client.setMachine(QStringLiteral("build"), {});
    QVERIFY(client.namesTimeZones());

    const QString iso = QStringLiteral("2026-11-14T23:30:00Z");
    QCOMPARE(scheduleWhenLabel(iso, QStringLiteral("Asia/Tokyo")), QStringLiteral("15/11 08:30"));
    QCOMPARE(scheduleWhenLabel(iso, QStringLiteral("Asia/Tokyo"), true),
             QStringLiteral("15/11 08:30 (GMT+9)"));
    // The offset is the one in force at that time, not today's.
    QCOMPARE(scheduleWhenLabel(QStringLiteral("2026-07-14T06:00:00Z"),
                               QStringLiteral("Europe/Paris"), true),
             QStringLiteral("14/07 08:00 (GMT+2)"));
}

void ScheduleClientTest::aRuleNamesTheOffsetOfItsOwnDate() {
    const auto summary = [](const QString& rule, const QString& now) {
        return scheduleRuleSummary(rule, QDateTime::fromString(now, Qt::ISODate));
    };
    const QString december = QStringLiteral("2026-12-22T08:00:00Z");
    const QString july = QStringLiteral("2026-07-14T08:00:00Z");
    // Paris is GMT+1 in winter and GMT+2 in summer, whatever today is.
    const auto once =
        QStringLiteral(R"({"kind":"once","at":"%1T08:00","time_zone":"Europe/Paris"})");
    QCOMPARE(summary(once.arg(QStringLiteral("2027-07-14")), december),
             QStringLiteral("Once · 2027-07-14 08:00 (GMT+2)"));
    QCOMPARE(summary(once.arg(QStringLiteral("2026-12-24")), july),
             QStringLiteral("Once · 2026-12-24 08:00 (GMT+1)"));
    // Summer time starts on Sunday 28 March 2027: the next run is already in it.
    const QString saturday = QStringLiteral("2027-03-27T12:00:00Z");
    const auto daily =
        QStringLiteral(R"({"kind":"daily","time":"08:00","time_zone":"Europe/Paris"})");
    QCOMPARE(summary(daily, december), QStringLiteral("Daily 08:00 (GMT+1)"));
    QCOMPARE(summary(daily, saturday), QStringLiteral("Daily 08:00 (GMT+2)"));
    const auto weekly = QStringLiteral(
        R"({"kind":"weekly","days":["sat"],"time":"%1","time_zone":"Europe/Paris"})");
    QCOMPARE(summary(weekly.arg(QStringLiteral("14:00")), saturday),
             QStringLiteral("Sat 14:00 (GMT+1)"));
    QCOMPARE(summary(weekly.arg(QStringLiteral("08:00")), saturday),
             QStringLiteral("Sat 08:00 (GMT+2)"));
    // An interval starts at its anchor, however far ahead, then steps by elapsed hours.
    const auto interval = QStringLiteral(
        R"({"kind":"interval","every_hours":4,"anchor":"%1T08:00","time_zone":"Europe/Paris"})");
    QCOMPARE(summary(interval.arg(QStringLiteral("2027-07-14")), december),
             QStringLiteral("Every 4 hours (GMT+2)"));
    QCOMPARE(summary(interval.arg(QStringLiteral("2026-12-24")), july),
             QStringLiteral("Every 4 hours (GMT+1)"));
}

void ScheduleClientTest::theNextRunIsTheDaemons_data() {
    QTest::addColumn<QString>("rule");
    QTest::addColumn<QString>("now");
    QTest::addColumn<QString>("next");
    const auto row = [](const char* name, const QString& rule, const QString& now,
                        const QString& next) {
        QTest::newRow(name) << QStringLiteral(R"({%1,"time_zone":"Europe/Paris"})").arg(rule) << now
                            << next;
    };
    // Paris: summer time from 28 March 2027 01:00 UTC to 31 October 2027 01:00 UTC.
    const auto interval = QStringLiteral(R"("kind":"interval","every_hours":%1,"anchor":"%2")");
    const auto july = interval.arg(QStringLiteral("4"), QStringLiteral("2027-07-14T08:00"));
    row("interval before a summer anchor", july, QStringLiteral("2026-12-22T08:00:00Z"),
        QStringLiteral("2027-07-14T08:00:00+02:00"));
    row("interval at its anchor", july, QStringLiteral("2027-07-14T06:00:00Z"),
        QStringLiteral("2027-07-14T12:00:00+02:00"));
    row("interval between runs", july, QStringLiteral("2027-07-14T10:30:00Z"),
        QStringLiteral("2027-07-14T16:00:00+02:00"));
    row("interval across the change",
        interval.arg(QStringLiteral("24"), QStringLiteral("2027-03-27T08:00")),
        QStringLiteral("2027-03-27T12:00:00Z"), QStringLiteral("2027-03-28T09:00:00+02:00"));
    row("interval from a skipped time",
        interval.arg(QStringLiteral("6"), QStringLiteral("2027-03-28T02:30")),
        QStringLiteral("2027-03-01T00:00:00Z"), QStringLiteral("2027-03-28T03:00:00+02:00"));
    row("interval from a repeated time",
        interval.arg(QStringLiteral("6"), QStringLiteral("2027-10-31T02:30")),
        QStringLiteral("2027-10-01T00:00:00Z"), QStringLiteral("2027-10-31T02:30:00+02:00"));
    row("once at a skipped time", QStringLiteral(R"("kind":"once","at":"2027-03-28T02:30")"),
        QStringLiteral("2026-12-22T08:00:00Z"), QStringLiteral("2027-03-28T03:00:00+02:00"));
    row("daily at a skipped time", QStringLiteral(R"("kind":"daily","time":"02:30")"),
        QStringLiteral("2027-03-27T12:00:00Z"), QStringLiteral("2027-03-28T03:00:00+02:00"));
    row("weekdays over a weekend", QStringLiteral(R"("kind":"weekdays","time":"08:00")"),
        QStringLiteral("2027-03-26T12:00:00Z"), QStringLiteral("2027-03-29T08:00:00+02:00"));
    row("weekly later the same day",
        QStringLiteral(R"("kind":"weekly","days":["sat"],"time":"14:00")"),
        QStringLiteral("2027-03-27T12:00:00Z"), QStringLiteral("2027-03-27T14:00:00+01:00"));
}

void ScheduleClientTest::theNextRunIsTheDaemons() {
    QFETCH(QString, rule);
    QFETCH(QString, now);
    QFETCH(QString, next);
    const QDateTime instant = QDateTime::fromString(now, Qt::ISODate);
    const auto parsed = scheduleRuleFromText(rule);
    QVERIFY(parsed.has_value());
    const QDateTime moment = scheduleRuleMoment(*parsed, instant);
    QCOMPARE(moment.toOffsetFromUtc(moment.offsetFromUtc()).toString(Qt::ISODate), next);
    const auto stored = daemon::schedule::parseRule(rule.toUtf8());
    QVERIFY2(stored.ok(), qPrintable(stored.message));
    const auto daemonNext = daemon::schedule::nextRunAfter(*stored.rule, instant);
    QVERIFY(daemonNext.has_value());
    QCOMPARE(moment.toUTC(), *daemonNext);
}

void ScheduleClientTest::aLostMachineKeepsItsListReadOnly() {
    ScheduleClient client;
    int requests = 0;
    client.setTransport([&](const QString&, const QJsonObject&, ScheduleClient::Reply reply) {
        ++requests;
        reply({{QStringLiteral("ok"), true},
               {QStringLiteral("schedules"), QJsonArray{conversationSchedule()}}},
              {});
    });
    client.setAvailable(true);
    QCOMPARE(client.schedules().size(), 1);

    client.setUnavailable(QStringLiteral("build is not connected."), true);
    QCOMPARE(client.schedules().size(), 1);
    const int before = requests;
    QString refused;
    client.request(QStringLiteral("schedule.delete"), {},
                   [&](const QJsonObject&, const QString& error) { refused = error; });
    QCOMPARE(refused, QStringLiteral("build is not connected."));
    QCOMPARE(requests, before);

    client.setAvailable(true);
    QVERIFY(requests > before);
    client.setUnavailable(QStringLiteral("Update FaifoEngine on this machine."), false);
    QVERIFY(client.schedules().isEmpty());
}

void ScheduleClientTest::anOlderAnswerKeepsWhatAnEventBrought_data() {
    QTest::addColumn<QString>("eventAt");
    QTest::newRow("later") << QStringLiteral("2026-11-13T01:00:00.005Z");
    // Both writes can fall within one millisecond.
    QTest::newRow("same time") << QStringLiteral("2026-11-13T01:00:00.000Z");
}

void ScheduleClientTest::anOlderAnswerKeepsWhatAnEventBrought() {
    QFETCH(QString, eventAt);
    // An older daemon sends the event with the next run, then answers without it.
    QJsonObject answer = conversationSchedule();
    answer.insert(QStringLiteral("next_run_at"), QString{});
    QJsonObject event = conversationSchedule();
    event.insert(QStringLiteral("updated_at"), eventAt);
    ScheduleClient client;
    client.setTransport([&](const QString& type, const QJsonObject&, ScheduleClient::Reply reply) {
        if (type == QLatin1String("schedule.create")) {
            client.applyEvent(QStringLiteral("schedule.changed"),
                              {{QStringLiteral("change"), QStringLiteral("updated")},
                               {QStringLiteral("schedule"), event}});
            reply({{QStringLiteral("ok"), true}, {QStringLiteral("schedule"), answer}}, {});
            return;
        }
        reply({{QStringLiteral("ok"), true}, {QStringLiteral("schedules"), QJsonArray{}}}, {});
    });
    client.setAvailable(true);
    client.request(QStringLiteral("schedule.create"), {});
    QCOMPARE(client.schedule(QStringLiteral("morning"))->nextRunAt,
             QStringLiteral("2026-11-14T01:00:00Z"));

    // A later answer still counts.
    answer.insert(QStringLiteral("updated_at"), QStringLiteral("2026-11-13T01:00:01.000Z"));
    answer.insert(QStringLiteral("name"), QStringLiteral("Renamed"));
    client.request(QStringLiteral("schedule.create"), {});
    QCOMPARE(client.schedule(QStringLiteral("morning"))->name, QStringLiteral("Renamed"));
}

void ScheduleClientTest::eventsUpdateTheCacheWithoutAnotherList() {
    ScheduleClient client;
    int lists = 0;
    client.setTransport([&](const QString& type, const QJsonObject&, ScheduleClient::Reply reply) {
        if (type == QLatin1String("schedule.list"))
            ++lists;
        reply({{QStringLiteral("ok"), true}, {QStringLiteral("schedules"), QJsonArray{}}}, {});
    });
    client.setAvailable(true);
    QCOMPARE(lists, 1);

    QJsonObject created = conversationSchedule();
    client.applyEvent(QStringLiteral("schedule.changed"),
                      {{QStringLiteral("change"), QStringLiteral("created")},
                       {QStringLiteral("schedule"), created}});
    QCOMPARE(client.schedules().size(), 1);
    QCOMPARE(lists, 1);

    created.insert(QStringLiteral("name"), QStringLiteral("Renamed"));
    client.applyEvent(QStringLiteral("schedule.changed"),
                      {{QStringLiteral("change"), QStringLiteral("updated")},
                       {QStringLiteral("schedule"), created}});
    QCOMPARE(client.schedule(QStringLiteral("morning"))->name, QStringLiteral("Renamed"));
    QCOMPARE(lists, 1);

    client.applyEvent(QStringLiteral("schedule.run"),
                      {{QStringLiteral("run"), run(QStringLiteral("r1"))}});
    QCOMPARE(client.latestRun(QStringLiteral("morning")).id, QStringLiteral("r1"));
    QCOMPARE(client.runs(QStringLiteral("morning")).size(), 0);

    client.applyEvent(QStringLiteral("schedule.changed"),
                      {{QStringLiteral("change"), QStringLiteral("deleted")},
                       {QStringLiteral("schedule"), conversationSchedule()}});
    QCOMPARE(client.schedules().size(), 0);
    QCOMPARE(lists, 1);
}

void ScheduleClientTest::pagesRunsAndIgnoresADuplicateEvent() {
    ScheduleClient client;
    QList<QJsonObject> requests;
    client.setTransport(
        [&](const QString& type, const QJsonObject& payload, ScheduleClient::Reply reply) {
            requests.append(payload);
            requests.last().insert(QStringLiteral("type"), type);
            if (type == QLatin1String("schedule.list")) {
                reply({{QStringLiteral("ok"), true},
                       {QStringLiteral("schedules"), QJsonArray{conversationSchedule()}}},
                      {});
                return;
            }
            const bool more = payload.contains(QStringLiteral("before_id"));
            const QJsonArray page =
                more ? QJsonArray{run(QStringLiteral("r1"))}
                     : QJsonArray{run(QStringLiteral("r3")), run(QStringLiteral("r2"))};
            reply({{QStringLiteral("ok"), true},
                   {QStringLiteral("runs"), page},
                   {QStringLiteral("has_more"), !more}},
                  {});
        });
    client.setAvailable(true);
    client.loadRuns(QStringLiteral("morning"), false);
    QCOMPARE(client.runs(QStringLiteral("morning")).size(), 2);
    QVERIFY(client.runsHaveMore(QStringLiteral("morning")));
    client.loadRuns(QStringLiteral("morning"), true);
    QCOMPARE(requests.last().value(QStringLiteral("before_id")).toString(), QStringLiteral("r2"));
    QCOMPARE(requests.last().value(QStringLiteral("limit")).toInt(), ScheduleClient::runsPageSize);
    QCOMPARE(client.runs(QStringLiteral("morning")).size(), 3);
    QVERIFY(!client.runsHaveMore(QStringLiteral("morning")));

    client.applyEvent(QStringLiteral("schedule.run"),
                      {{QStringLiteral("run"), run(QStringLiteral("r3"))}});
    QCOMPARE(client.runs(QStringLiteral("morning")).size(), 3);
    client.applyEvent(QStringLiteral("schedule.run"),
                      {{QStringLiteral("run"), run(QStringLiteral("r4"))}});
    QCOMPARE(client.runs(QStringLiteral("morning")).first().id, QStringLiteral("r4"));
}

void ScheduleClientTest::notImplementedLeavesTheScheduleInPlace() {
    ScheduleClient client;
    client.setTransport([&](const QString& type, const QJsonObject&, ScheduleClient::Reply reply) {
        if (type == QLatin1String("schedule.runNow")) {
            reply({{QStringLiteral("ok"), false},
                   {QStringLiteral("error_code"), QStringLiteral("not_implemented")},
                   {QStringLiteral("error_message"),
                    QStringLiteral("Run now is not available yet.")}},
                  QStringLiteral("Run now is not available yet."));
            return;
        }
        reply({{QStringLiteral("ok"), true},
               {QStringLiteral("schedules"), QJsonArray{conversationSchedule()}}},
              {});
    });
    client.setAvailable(true);
    QCOMPARE(client.schedules().size(), 1);
    QString error;
    QString code;
    client.request(QStringLiteral("schedule.runNow"),
                   {{QStringLiteral("id"), QStringLiteral("morning")}},
                   [&](const QJsonObject& result, const QString& failure) {
                       error = failure;
                       code = result.value(QStringLiteral("error_code")).toString();
                   });
    QCOMPARE(code, QStringLiteral("not_implemented"));
    QCOMPARE(scheduleFailureText({{QStringLiteral("error_code"), code}}, error),
             QStringLiteral("Run now is not available yet."));
    QCOMPARE(client.schedules().size(), 1);
    QCOMPARE(client.schedule(QStringLiteral("morning"))->name, QStringLiteral("Morning"));
}

QTEST_MAIN(ScheduleClientTest)
#include "ScheduleClientTest.moc"
