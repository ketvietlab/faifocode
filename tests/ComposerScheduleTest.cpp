#include "schedules/ComposerSchedule.h"
#include "schedules/ScheduleClient.h"
#include "schedules/ScheduleRules.h"

#include "FaifoAppearance.h"
#include "FaifoStyle.h"
#include "agent/AgentWorkspaceView.h"
#include "ui/InterfaceZoom.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QQuickItem>
#include <QQuickView>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QtTest>

using namespace faifocode;

namespace {

QJsonObject morning() {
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

QString localClock(const QString& iso) {
    QDateTime when = QDateTime::fromString(iso, Qt::ISODateWithMs);
    if (!when.isValid())
        when = QDateTime::fromString(iso, Qt::ISODate);
    return when.toLocalTime().toString(QStringLiteral("dd/MM HH:mm"));
}

bool saveScene(QQuickWindow* window, const QString& folder, const QString& name) {
    if (window == nullptr)
        return false;
    QApplication::processEvents();
    const QImage image = window->grabWindow();
    if (image.isNull() || image.width() < 200)
        return false;
    int ink = 0;
    for (int y = 0; y < image.height(); y += 4) {
        for (int x = 0; x < image.width(); x += 4) {
            if (image.pixelColor(x, y).alpha() > 0)
                ++ink;
        }
    }
    return ink > 50 && image.save(QDir(folder).filePath(name + QStringLiteral(".png")));
}

} // namespace

class ComposerScheduleTest final : public QObject {
    Q_OBJECT

  private slots:
    void sendNowIsTheDefaultAndDoesNotCreate();
    void sendCreatesTheScheduleAndKeepsTheDraftOnError();
    void aPassedTimeIsRefusedAndKeepsTheDraft();
    void aScheduleTheMachineTurnsOffKeepsTheDraft_data();
    void aScheduleTheMachineTurnsOffKeepsTheDraft();
    void aOneTimeSendNamesTheOffsetOfItsDate();
    void anIntervalStartsAtItsAnchor();
    void existingConversationShowsTheClockOnlyWithASchedule();
    void markerNamesTheScheduleAndToastReportsAFailure();
    void composerRowFits_data();
    void composerRowFits();
    void existingScheduleMenuFits_data();
    void existingScheduleMenuFits();
    void captureLightAndDark();
};

void ComposerScheduleTest::sendNowIsTheDefaultAndDoesNotCreate() {
    ComposerSchedule composer;
    composer.setContext(true, {}, QStringLiteral("/work"), QStringLiteral("codex"),
                        QStringLiteral("gpt"), QStringLiteral("medium"));
    QCOMPARE(composer.mode(), 0);
    QVERIFY(!composer.scheduleSet());
    QVERIFY(composer.clockVisible());
    QVERIFY(!composer.clockActive());
    QCOMPARE(composer.tooltip(), QStringLiteral("Schedule first message"));
    composer.setDraftPrompt(QStringLiteral("Hello"));
    QVERIFY(!composer.send());
    QCOMPARE(composer.draftPrompt(), QStringLiteral("Hello"));
}

void ComposerScheduleTest::sendCreatesTheScheduleAndKeepsTheDraftOnError() {
    ScheduleClient client;
    QString type;
    QJsonObject payload;
    QString replyError;
    QJsonObject replyResult;
    client.setTransport(
        [&](const QString& request, const QJsonObject& body, ScheduleClient::Reply reply) {
            type = request;
            payload = body;
            reply(replyResult, replyError);
        });
    client.setAvailable(true);
    ComposerSchedule composer;
    composer.setClient(&client);
    composer.setContext(true, {}, QStringLiteral("/work"), QStringLiteral("codex"),
                        QStringLiteral("gpt"), QStringLiteral("medium"));
    composer.setMode(2);
    composer.setRepeatKind(QStringLiteral("daily"));
    composer.setTime(QStringLiteral("08:00"));
    composer.setZone(QStringLiteral("Asia/Ho_Chi_Minh"));
    QVERIFY(composer.apply());
    QVERIFY(composer.clockActive());
    QCOMPARE(composer.summary(), QStringLiteral("Daily 08:00"));
    QVERIFY(composer.liveSummary().contains(QStringLiteral("Daily 08:00 (GMT+7)")));
    QVERIFY(composer.liveSummary().contains(QStringLiteral("next:")));

    const QString draft = QStringLiteral("A scheduled first message");
    composer.setDraftPrompt(draft);
    replyError = QStringLiteral("provider_not_ready");
    QVERIFY(composer.send());
    QCOMPARE(type, QStringLiteral("schedule.create"));
    QCOMPARE(payload.value(QStringLiteral("prompt")).toString(), draft);
    QCOMPARE(payload.value(QStringLiteral("target")).toObject().value(QStringLiteral("kind")),
             QStringLiteral("new"));
    const QJsonObject rule =
        QJsonDocument::fromJson(payload.value(QStringLiteral("rule")).toString().toUtf8()).object();
    QCOMPARE(rule.value(QStringLiteral("kind")).toString(), QStringLiteral("daily"));
    QCOMPARE(rule.value(QStringLiteral("time_zone")).toString(),
             QStringLiteral("Asia/Ho_Chi_Minh"));
    // The Schedules window reads the same rule back, so its time and zone stay editable.
    const QString ruleText = payload.value(QStringLiteral("rule")).toString();
    const auto editable = scheduleRuleFromText(ruleText);
    QVERIFY(editable.has_value());
    QCOMPARE(editable->time, QStringLiteral("08:00"));
    QCOMPARE(editable->timezone, QStringLiteral("Asia/Ho_Chi_Minh"));
    QCOMPARE(scheduleRuleSummary(ruleText), QStringLiteral("Daily 08:00 (GMT+7)"));
    QVERIFY(composer.draftKept());
    QCOMPARE(composer.draftPrompt(), draft);
    QVERIFY(composer.scheduleSet());

    replyError.clear();
    replyResult = {
        {QStringLiteral("schedule"), QJsonObject{{QStringLiteral("id"), QStringLiteral("made")}}}};
    QSignalSpy created(&composer, &ComposerSchedule::created);
    QVERIFY(composer.send());
    QCOMPARE(created.count(), 1);
    QCOMPARE(created.at(0).at(0).toString(), QStringLiteral("made"));
    QVERIFY(!composer.draftKept());
    QVERIFY(!composer.scheduleSet());
    QCOMPARE(composer.mode(), 0);
}

void ComposerScheduleTest::aPassedTimeIsRefusedAndKeepsTheDraft() {
    ScheduleClient client;
    QStringList types;
    client.setTransport([&](const QString& type, const QJsonObject&, ScheduleClient::Reply reply) {
        types.append(type);
        reply({}, {});
    });
    client.setAvailable(true);
    types.clear();
    ComposerSchedule composer;
    composer.setClient(&client);
    composer.setContext(true, {}, QStringLiteral("/work"), QStringLiteral("codex"),
                        QStringLiteral("gpt"), QStringLiteral("medium"));
    // An hour ago there, whatever the time is on this computer.
    const QDateTime past =
        QDateTime::currentDateTimeUtc().addSecs(-3600).toTimeZone(QTimeZone("Asia/Tokyo"));
    composer.setMode(1);
    composer.setZone(QStringLiteral("Asia/Tokyo"));
    composer.setDate(past.toString(QStringLiteral("yyyy-MM-dd")));
    composer.setTime(past.toString(QStringLiteral("HH:mm")));
    composer.setDraftPrompt(QStringLiteral("Too late"));
    QVERIFY(!composer.apply());
    QVERIFY(!composer.scheduleSet());
    QVERIFY2(composer.lastError().contains(QStringLiteral("has already passed in Asia/Tokyo")),
             qPrintable(composer.lastError()));
    QCOMPARE(composer.draftPrompt(), QStringLiteral("Too late"));
    QVERIFY(types.isEmpty());
}

void ComposerScheduleTest::aScheduleTheMachineTurnsOffKeepsTheDraft_data() {
    QTest::addColumn<bool>("olderDaemon");
    QTest::newRow("the answer says so") << false;
    // It sends the event first, then answers with the schedule as it was asked for.
    QTest::newRow("only the event says so") << true;
}

void ComposerScheduleTest::aScheduleTheMachineTurnsOffKeepsTheDraft() {
    QFETCH(bool, olderDaemon);
    ScheduleClient client;
    QStringList deleted;
    bool runs = false;
    client.setTransport([&](const QString& type, const QJsonObject& body,
                            ScheduleClient::Reply reply) {
        if (type == QLatin1String("schedule.delete")) {
            deleted.append(body.value(QStringLiteral("id")).toString());
            reply({{QStringLiteral("id"), body.value(QStringLiteral("id"))}}, {});
            return;
        }
        if (type != QLatin1String("schedule.create")) {
            reply({{QStringLiteral("schedules"), QJsonArray{}}}, {});
            return;
        }
        QJsonObject asked = morning();
        for (const QString& key : {QStringLiteral("prompt"), QStringLiteral("target"),
                                   QStringLiteral("rule"), QStringLiteral("name")})
            asked.insert(key, body.value(key));
        asked.insert(QStringLiteral("next_run_at"), QString{});
        QJsonObject settled = asked;
        settled.insert(QStringLiteral("enabled"), runs);
        if (runs)
            settled.insert(QStringLiteral("next_run_at"), QStringLiteral("2027-07-14T06:00:00Z"));
        client.applyEvent(QStringLiteral("schedule.changed"),
                          {{QStringLiteral("change"), QStringLiteral("updated")},
                           {QStringLiteral("schedule"), settled}});
        reply({{QStringLiteral("schedule"), olderDaemon ? asked : settled}}, {});
    });
    client.setAvailable(true);
    ComposerSchedule composer;
    composer.setClient(&client);
    composer.setContext(true, {}, QStringLiteral("/work"), QStringLiteral("codex"),
                        QStringLiteral("gpt"), QStringLiteral("medium"));
    // Ahead by this computer's clock, over by the machine's.
    const QDateTime soon =
        QDateTime::currentDateTimeUtc().addSecs(3600).toTimeZone(QTimeZone("Asia/Tokyo"));
    composer.setMode(1);
    composer.setZone(QStringLiteral("Asia/Tokyo"));
    composer.setDate(soon.toString(QStringLiteral("yyyy-MM-dd")));
    composer.setTime(soon.toString(QStringLiteral("HH:mm")));
    QVERIFY2(composer.apply(), qPrintable(composer.lastError()));
    const QString draft = QStringLiteral("Do not lose this");
    composer.setDraftPrompt(draft);
    QSignalSpy created(&composer, &ComposerSchedule::created);
    QSignalSpy failed(&composer, &ComposerSchedule::sendFailed);
    QVERIFY(composer.send());
    QCOMPARE(created.count(), 0);
    QCOMPARE(failed.count(), 1);
    QVERIFY(composer.lastError().contains(QStringLiteral("has already passed in Asia/Tokyo")));
    QVERIFY(composer.draftKept());
    QVERIFY(composer.scheduleSet());
    QCOMPARE(composer.draftPrompt(), draft);
    // The dead schedule does not stay behind to pile up with each try.
    QCOMPARE(deleted, QStringList{QStringLiteral("morning")});
    QVERIFY(client.schedules().isEmpty());

    runs = true;
    QVERIFY(composer.send());
    QCOMPARE(created.count(), 1);
    QVERIFY(!composer.draftKept());
    QCOMPARE(deleted.size(), 1);
}

void ComposerScheduleTest::aOneTimeSendNamesTheOffsetOfItsDate() {
    ScheduleClient client;
    client.setTransport([](const QString&, const QJsonObject&, ScheduleClient::Reply reply) {
        reply({{QStringLiteral("schedules"), QJsonArray{}}}, {});
    });
    client.setMachine(QStringLiteral("build"), {});
    client.setAvailable(true);
    ComposerSchedule composer;
    composer.setClient(&client);
    composer.setContext(true, {}, QStringLiteral("/work"), QStringLiteral("codex"),
                        QStringLiteral("gpt"), QStringLiteral("medium"));
    composer.setMode(1);
    composer.setZone(QStringLiteral("Europe/Paris"));
    composer.setTime(QStringLiteral("08:00"));
    // One of the two is on the other side of a summer time change from today.
    const int year = QDate::currentDate().year() + 1;
    const QString summer = QStringLiteral("%1-07-14").arg(year);
    const QString winter = QStringLiteral("%1-01-14").arg(year);
    composer.setDate(summer);
    QVERIFY(composer.atTimeHint().endsWith(QStringLiteral("at 08:00 (GMT+2)")));
    QVERIFY(composer.apply());
    QCOMPARE(composer.summary(), QStringLiteral("Once · %1 08:00 (GMT+2)").arg(summer));
    composer.setDate(winter);
    QVERIFY(composer.apply());
    QCOMPARE(composer.summary(), QStringLiteral("Once · %1 08:00 (GMT+1)").arg(winter));
    QCOMPARE(composer.liveSummary(),
             QStringLiteral("Once · %1 08:00 (GMT+1) · next: 14/01 08:00").arg(winter));
}

void ComposerScheduleTest::anIntervalStartsAtItsAnchor() {
    ComposerSchedule composer;
    composer.setContext(true, {}, QStringLiteral("/work"), QStringLiteral("codex"),
                        QStringLiteral("gpt"), QStringLiteral("medium"));
    composer.setMode(2);
    composer.setRepeatKind(QStringLiteral("interval"));
    composer.setEveryHours(4);
    composer.setZone(QStringLiteral("Europe/Paris"));
    composer.setTime(QStringLiteral("08:00"));
    const int year = QDate::currentDate().year() + 2;
    composer.setDate(QStringLiteral("%1-07-14").arg(year));
    QCOMPARE(composer.liveSummary(), QStringLiteral("Every 4 hours (GMT+2) · next: 14/07 08:00"));
    composer.setDate(QStringLiteral("%1-01-14").arg(year));
    QCOMPARE(composer.liveSummary(), QStringLiteral("Every 4 hours (GMT+1) · next: 14/01 08:00"));
}

void ComposerScheduleTest::existingConversationShowsTheClockOnlyWithASchedule() {
    ScheduleClient client;
    client.setTransport([](const QString&, const QJsonObject&, ScheduleClient::Reply reply) {
        reply({{QStringLiteral("schedules"), QJsonArray{morning()}}}, {});
    });
    client.setAvailable(true);
    ComposerSchedule composer;
    composer.setClient(&client);
    composer.setContext(false, QStringLiteral("sess-1"), QStringLiteral("/work"), {}, {}, {});
    QVERIFY(composer.clockVisible());
    QVERIFY(composer.clockActive());
    QCOMPARE(
        composer.tooltip(),
        QStringLiteral("Next run: %1").arg(localClock(QStringLiteral("2026-11-14T01:00:00Z"))));
    QSignalSpy edits(&composer, &ComposerSchedule::editRequested);
    QSignalSpy opens(&composer, &ComposerSchedule::openRequested);
    composer.edit();
    QCOMPARE(edits.count(), 1);
    QCOMPARE(edits.at(0).at(0).toString(), QStringLiteral("morning"));
    QCOMPARE(opens.count(), 0);
    composer.openSchedules();
    QCOMPARE(opens.count(), 1);
    composer.setContext(false, QStringLiteral("someone-else"), QStringLiteral("/work"), {}, {}, {});
    QVERIFY(!composer.clockVisible());
    composer.setContext(true, {}, QStringLiteral("/work"), {}, {}, {});
    QVERIFY(composer.clockVisible());
    QCOMPARE(composer.tooltip(), QStringLiteral("Schedule first message"));
}

void ComposerScheduleTest::markerNamesTheScheduleAndToastReportsAFailure() {
    ScheduleClient client;
    client.setTransport([](const QString&, const QJsonObject&, ScheduleClient::Reply reply) {
        reply({{QStringLiteral("schedules"), QJsonArray{morning()}}}, {});
    });
    client.setAvailable(true);
    ComposerSchedule composer;
    composer.setClient(&client);
    const QString payload = QStringLiteral(
        "{\"schedule_id\":\"morning\",\"scheduled_for\":\"2026-11-14T01:00:00.000Z\"}");
    QCOMPARE(composer.markerText(payload),
             QStringLiteral("Scheduled run: Morning · %1")
                 .arg(localClock(QStringLiteral("2026-11-14T01:00:00.000Z"))));
    client.applyEvent(
        QStringLiteral("schedule.run"),
        {{QStringLiteral("run"),
          QJsonObject{{QStringLiteral("id"), QStringLiteral("run-earlier")},
                      {QStringLiteral("schedule_id"), QStringLiteral("morning")},
                      {QStringLiteral("scheduled_for"), QStringLiteral("2026-11-13T01:00:00.000Z")},
                      {QStringLiteral("started_at"), QStringLiteral("2026-11-13T01:00:00.000Z")},
                      {QStringLiteral("finished_at"), QStringLiteral("2026-11-13T01:01:00.000Z")},
                      {QStringLiteral("status"), QStringLiteral("succeeded")},
                      {QStringLiteral("session_id"), QStringLiteral("sess-1")},
                      {QStringLiteral("turn_id"), QStringLiteral("turn-1")},
                      {QStringLiteral("error_code"), QString{}},
                      {QStringLiteral("error_message"), QString{}}}}});
    QCOMPARE(composer.markerText(
                 QStringLiteral("{\"schedule_id\":\"morning\",\"run_id\":\"run-earlier\"}")),
             QStringLiteral("Scheduled run: Morning · %1")
                 .arg(localClock(QStringLiteral("2026-11-13T01:00:00.000Z"))));
    QCOMPARE(composer.markerScheduleId(payload), QStringLiteral("morning"));
    QCOMPARE(composer.markerText(QStringLiteral("{\"schedule_id\":\"gone\"}")),
             QStringLiteral("Scheduled run: Schedule"));
    QCOMPARE(composer.markerText(QStringLiteral("{}")), QString{});

    QCOMPARE(composer.toastText(QStringLiteral("succeeded"), {}), QString{});
    QCOMPARE(composer.toastText(QStringLiteral("failed"), QStringLiteral("Provider is not ready")),
             QStringLiteral("Schedule “Schedule” failed — Provider is not ready"));
    QCOMPARE(composer.actionLabel(), QStringLiteral("Open schedule"));

    QSignalSpy toasts(&composer, &ComposerSchedule::toastRequested);
    const QString now = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    composer.observeRun({{QStringLiteral("id"), QStringLiteral("run-ok")},
                         {QStringLiteral("schedule_id"), QStringLiteral("morning")},
                         {QStringLiteral("status"), QStringLiteral("succeeded")},
                         {QStringLiteral("finished_at"), now}});
    QCOMPARE(toasts.count(), 0);
    composer.observeRun({{QStringLiteral("id"), QStringLiteral("run-bad")},
                         {QStringLiteral("schedule_id"), QStringLiteral("morning")},
                         {QStringLiteral("status"), QStringLiteral("failed")},
                         {QStringLiteral("error_message"), QStringLiteral("Provider is not ready")},
                         {QStringLiteral("finished_at"), now}});
    QCOMPARE(toasts.count(), 1);
    QCOMPARE(toasts.at(0).at(0).toString(),
             QStringLiteral("Schedule “Morning” failed — Provider is not ready"));
    QCOMPARE(toasts.at(0).at(1).toString(), QStringLiteral("morning"));
    composer.observeRun({{QStringLiteral("id"), QStringLiteral("run-bad")},
                         {QStringLiteral("schedule_id"), QStringLiteral("morning")},
                         {QStringLiteral("status"), QStringLiteral("failed")},
                         {QStringLiteral("error_message"), QStringLiteral("Provider is not ready")},
                         {QStringLiteral("finished_at"), now}});
    QCOMPARE(toasts.count(), 1);
}

// Offscreen grabs of the production composer. Absent directory: the slot does nothing.
void ComposerScheduleTest::composerRowFits_data() {
    QTest::addColumn<qreal>("zoom");
    for (const int percent : InterfaceZoomMetrics::steps())
        QTest::newRow(qPrintable(QString::number(percent))) << percent / 100.0;
}

// Attachments, clock, permission, branch, then the model and the context ring: nothing overlaps
// in the narrowest column beside the Editor (240 points), in the compact window or wider.
void ComposerScheduleTest::composerRowFits() {
    QFETCH(qreal, zoom);
    faifo::Style::install(*qApp);
    auto& appearance = faifo::Appearance::instance();
    const qreal previous = appearance.zoom();
    appearance.setZoom(zoom);
    const auto restore = qScopeGuard([&] { appearance.setZoom(previous); });

    ScheduleClient client;
    client.setTransport([](const QString&, const QJsonObject&, ScheduleClient::Reply reply) {
        reply({{QStringLiteral("schedules"), QJsonArray{morning()}}}, {});
    });
    client.setAvailable(true);
    ComposerSchedule composer;
    composer.setClient(&client);
    AgentWorkspaceView view;
    view.setProductSidebarVisible(false);
    view.setScheduleBridge(&composer);
    view.setExecutionBranch(QStringLiteral("feat/customer-care-routine-workflow-everywhere"));
    // The shell's least width beside the Editor; the compact window is 320 at every zoom.
    view.setMinimumWidth(qMin(qRound(240 * zoom), 320));
    view.resize(1200, 780);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    auto* root = view.quickView()->rootObject();
    root->setProperty("modelLabel", QStringLiteral("A model with a very long marketing name"));
    root->setProperty("selectedEffort", QStringLiteral("medium"));
    root->setProperty("permission", QStringLiteral("danger-full-access"));

    const auto find = [root](const char* name) {
        return root->findChild<QQuickItem*>(QString::fromLatin1(name));
    };
    auto* footer = find("composerFooter");
    auto* clock = find("composerScheduleClock");
    auto* branch = find("composerBranch");
    auto* label = find("composerBranchLabel");
    QVERIFY(footer && clock && branch && label);
    QTRY_VERIFY(clock->isVisible());
    const auto x = [footer](QQuickItem* item) { return item->mapToItem(footer, QPointF()).x(); };
    const auto problem = [&] {
        const char* order[] = {"attachButton", "composerScheduleClock", "permissionButton",
                               "composerBranch", "modelButton"};
        qreal end = 0;
        for (const char* name : order) {
            auto* item = find(name);
            if (item == nullptr || !item->isVisible() || item->width() <= 0)
                return QStringLiteral("%1 missing").arg(QLatin1String(name));
            if (x(item) < end - 0.5)
                return QStringLiteral("%1 overlaps by %2")
                    .arg(QLatin1String(name))
                    .arg(end - x(item));
            end = x(item) + item->width();
        }
        // The context ring is the last child of the row.
        for (QQuickItem* item : footer->childItems())
            if (item->isVisible() && x(item) + item->width() > footer->width() + 0.5)
                return QStringLiteral("row is %1 too wide")
                    .arg(x(item) + item->width() - footer->width());
        return QString{};
    };
    for (const int width : {qRound(240 * zoom), 320, qRound(480 * zoom), 720, 1200}) {
        view.resize(width, 780);
        QTRY_COMPARE(view.quickView()->width(), width);
        QTest::qWait(60);
        QTRY_VERIFY2(problem().isEmpty(),
                     qPrintable(QStringLiteral("%1: %2").arg(width).arg(problem())));
        QVERIFY(branch->isVisible());

        // Keyboard at the least width and the mouse elsewhere open the popover, inside the window.
        if (width == qRound(240 * zoom)) {
            view.activateWindow();
            view.quickView()->requestActivate();
            clock->forceActiveFocus(Qt::TabFocusReason);
            QTRY_VERIFY(clock->hasActiveFocus());
            QTest::keyClick(view.quickView(), Qt::Key_Space);
        } else {
            QTest::mouseClick(
                view.quickView(), Qt::LeftButton, {},
                clock->mapToScene(QPointF(clock->width() / 2, clock->height() / 2)).toPoint());
        }
        auto* popover = root->findChild<QObject*>(QStringLiteral("scheduleFirstMessagePopover"));
        QTRY_VERIFY(popover->property("visible").toBool());
        QVERIFY(popover->property("x").toReal() >= 0);
        QVERIFY(popover->property("x").toReal() + popover->property("width").toReal() <= width);
        QMetaObject::invokeMethod(popover, "close");
        QTRY_VERIFY(!popover->property("visible").toBool());
    }
    QVERIFY(label->isVisible());
    QVERIFY(branch->width() <= 200 * zoom + 1);
}

void ComposerScheduleTest::existingScheduleMenuFits_data() { composerRowFits_data(); }

// The menu of an existing schedule opens from the clock by keyboard and by mouse, with all four
// edges inside the window at the least sizes.
void ComposerScheduleTest::existingScheduleMenuFits() {
    QFETCH(qreal, zoom);
    faifo::Style::install(*qApp);
    auto& appearance = faifo::Appearance::instance();
    const qreal previous = appearance.zoom();
    appearance.setZoom(zoom);
    const auto restore = qScopeGuard([&] { appearance.setZoom(previous); });

    for (const int width : {qRound(240 * zoom), 320}) {
        for (const bool keyboard : {true, false}) {
            ScheduleClient client;
            client.setTransport(
                [](const QString&, const QJsonObject&, ScheduleClient::Reply reply) {
                    reply({{QStringLiteral("schedules"), QJsonArray{morning()}}}, {});
                });
            client.setAvailable(true);
            ComposerSchedule composer;
            composer.setClient(&client);
            AgentWorkspaceView view;
            view.setProductSidebarVisible(false);
            view.setScheduleBridge(&composer);
            view.setMinimumWidth(width);
            view.resize(width, 420);
            view.show();
            QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
            auto* root = view.quickView()->rootObject();
            view.setConversations(
                {QVariantMap{{QStringLiteral("id"), QStringLiteral("sess-1")},
                             {QStringLiteral("sessionId"), QStringLiteral("sess-1")},
                             {QStringLiteral("active"), true},
                             {QStringLiteral("title"), QStringLiteral("Morning")}}});
            view.resetMessages(
                {QVariantMap{{QStringLiteral("kind"), QStringLiteral("user")},
                             {QStringLiteral("eventType"), QStringLiteral("user.message")},
                             {QStringLiteral("body"), QStringLiteral("Say hello")},
                             {QStringLiteral("messageKey"), QStringLiteral("plain")}}});
            auto* clock = root->findChild<QQuickItem*>(QStringLiteral("composerScheduleClock"));
            QVERIFY(clock);
            QTRY_VERIFY(!composer.newConversation() && clock->isVisible());
            QTRY_COMPARE(view.quickView()->width(), width);
            QTest::qWait(60);

            if (keyboard) {
                view.activateWindow();
                view.quickView()->requestActivate();
                clock->forceActiveFocus(Qt::TabFocusReason);
                QTRY_VERIFY(clock->hasActiveFocus());
                QTest::keyClick(view.quickView(), Qt::Key_Space);
            } else {
                QTest::mouseClick(
                    view.quickView(), Qt::LeftButton, {},
                    clock->mapToScene(QPointF(clock->width() / 2, clock->height() / 2)).toPoint());
            }
            auto* menu = root->findChild<QObject*>(QStringLiteral("existingScheduleMenu"));
            QVERIFY(menu);
            QTRY_VERIFY(menu->property("opened").toBool());
            const qreal left = menu->property("x").toReal();
            const qreal top = menu->property("y").toReal();
            const qreal menuWidth = menu->property("width").toReal();
            const qreal menuHeight = menu->property("height").toReal();
            QVERIFY(menuWidth > 0 && menuHeight > 0);
            QVERIFY2(left >= 0 && top >= 0 && left + menuWidth <= view.quickView()->width() &&
                         top + menuHeight <= view.quickView()->height(),
                     qPrintable(QStringLiteral("%1x%2 at %3,%4 in %5x%6")
                                    .arg(menuWidth)
                                    .arg(menuHeight)
                                    .arg(left)
                                    .arg(top)
                                    .arg(view.quickView()->width())
                                    .arg(view.quickView()->height())));
        }
    }
}

void ComposerScheduleTest::captureLightAndDark() {
    const QString folder = qEnvironmentVariable("FAIFOCODE_COMPOSER_SCHEDULE_CAPTURE");
    if (folder.isEmpty())
        return;
    QDir().mkpath(folder);
    faifo::Style::install(*qApp);
    faifo::Appearance::instance().setZoom(1.0);

    const auto waitFor = [](const auto& ready) {
        for (int attempt = 0; attempt < 40; ++attempt) {
            if (ready())
                return true;
            QTest::qWait(50);
        }
        return false;
    };
    const auto shoot = [&](faifo::Appearance::Mode mode, const QString& suffix) -> QString {
        faifo::Appearance::instance().setMode(mode);
        ScheduleClient client;
        client.setTransport([](const QString&, const QJsonObject&, ScheduleClient::Reply reply) {
            reply({{QStringLiteral("schedules"), QJsonArray{morning()}}}, {});
        });
        client.setAvailable(true);
        ComposerSchedule composer;
        composer.setClient(&client);

        AgentWorkspaceView view;
        view.resize(1100, 780);
        view.setScheduleBridge(&composer);
        view.show();
        if (!QTest::qWaitForWindowExposed(view.quickView()))
            return QStringLiteral("workspace window was not exposed");
        auto* window = view.quickView();
        if (window == nullptr || !waitFor([&] { return window->rootObject() != nullptr; }))
            return QStringLiteral("workspace did not load");
        auto* root = window->rootObject();
        auto* clock = root->findChild<QQuickItem*>(QStringLiteral("composerScheduleClock"));
        if (clock == nullptr || !waitFor([&] { return clock->isVisible(); }))
            return QStringLiteral("composer clock is not visible");
        QTest::qWait(80);
        if (!saveScene(window, folder, QStringLiteral("01-composer-clock-") + suffix))
            return QStringLiteral("composer clock grab failed");

        auto* popover = root->findChild<QObject*>(QStringLiteral("scheduleFirstMessagePopover"));
        if (popover == nullptr || !QMetaObject::invokeMethod(popover, "open") ||
            !waitFor([&] { return popover->property("visible").toBool(); }))
            return QStringLiteral("schedule popover did not open");
        if (composer.mode() != 0)
            return QStringLiteral("Send now is not the default");
        QTest::qWait(80);
        if (!saveScene(window, folder, QStringLiteral("02-popover-send-now-") + suffix))
            return QStringLiteral("send-now grab failed");

        composer.setMode(1);
        composer.applyPreset(QStringLiteral("tomorrow"));
        QTest::qWait(80);
        if (!saveScene(window, folder, QStringLiteral("08-popover-at-time-") + suffix))
            return QStringLiteral("at-a-time grab failed");

        composer.setMode(2);
        composer.setRepeatKind(QStringLiteral("daily"));
        composer.setTime(QStringLiteral("08:00"));
        QTest::qWait(80);
        if (!saveScene(window, folder, QStringLiteral("03-popover-repeat-") + suffix))
            return QStringLiteral("repeat grab failed");
        QMetaObject::invokeMethod(popover, "close");

        view.setConversations({QVariantMap{{QStringLiteral("id"), QStringLiteral("sess-1")},
                                           {QStringLiteral("sessionId"), QStringLiteral("sess-1")},
                                           {QStringLiteral("active"), true},
                                           {QStringLiteral("title"), QStringLiteral("Morning")}}});
        view.resetMessages(
            {QVariantMap{{QStringLiteral("kind"), QStringLiteral("user")},
                         {QStringLiteral("eventType"), QStringLiteral("user.message")},
                         {QStringLiteral("body"), QStringLiteral("Say hello")},
                         {QStringLiteral("messageKey"), QStringLiteral("plain")}}});
        if (!waitFor([&] { return !composer.newConversation() && clock->isVisible(); }))
            return QStringLiteral("existing conversation clock is not visible");
        QTest::qWait(80);
        if (!saveScene(window, folder, QStringLiteral("04-existing-clock-") + suffix))
            return QStringLiteral("existing conversation clock grab failed");
        view.resetMessages(
            {QVariantMap{{QStringLiteral("kind"), QStringLiteral("user")},
                         {QStringLiteral("eventType"), QStringLiteral("user.message")},
                         {QStringLiteral("body"), QStringLiteral("Say hello")},
                         {QStringLiteral("messageKey"), QStringLiteral("scheduled")},
                         {QStringLiteral("sanitizedPayload"),
                          QVariantMap{{QStringLiteral("schedule_id"), QStringLiteral("morning")},
                                      {QStringLiteral("run_id"), QStringLiteral("run-shown")},
                                      {QStringLiteral("scheduled_for"),
                                       QStringLiteral("2026-11-14T01:00:00.000Z")},
                                      {QStringLiteral("text"), QStringLiteral("Say hello")}}}}});
        auto* transcript = root->findChild<QObject*>(QStringLiteral("agentTranscript"));
        if (transcript != nullptr) {
            if (auto* windowModel = transcript->property("windowModel").value<QObject*>()) {
                // A range recorded before the row existed stays empty until it is set again.
                QMetaObject::invokeMethod(windowModel, "setRange", Q_ARG(int, -1), Q_ARG(int, -1));
                QMetaObject::invokeMethod(windowModel, "setRange", Q_ARG(int, 0), Q_ARG(int, 0));
            }
            QMetaObject::invokeMethod(transcript, "forceLayout");
        }
        const auto findVisual = [](auto&& self, QQuickItem* item,
                                   const QString& name) -> QQuickItem* {
            if (item == nullptr)
                return nullptr;
            if (item->objectName() == name)
                return item;
            for (auto* child : item->childItems()) {
                if (auto* found = self(self, child, name))
                    return found;
            }
            return nullptr;
        };
        QQuickItem* marker = nullptr;
        if (!waitFor([&] {
                marker = findVisual(findVisual, root, QStringLiteral("scheduledRunMarker"));
                return marker != nullptr && marker->isVisible();
            })) {
            if (marker == nullptr)
                return QStringLiteral("scheduled-run marker item was not created");
            return QStringLiteral("scheduled-run marker is hidden: %1")
                .arg(marker->property("text").toString());
        }
        QTest::qWait(80);
        if (!saveScene(window, folder, QStringLiteral("06-scheduled-marker-") + suffix))
            return QStringLiteral("scheduled-run marker grab failed");

        auto* menu = root->findChild<QObject*>(QStringLiteral("existingScheduleMenu"));
        if (menu == nullptr || !QMetaObject::invokeMethod(menu, "open") ||
            !waitFor([&] { return menu->property("visible").toBool(); }))
            return QStringLiteral("existing schedule menu did not open");
        QTest::qWait(80);
        if (!saveScene(window, folder, QStringLiteral("05-existing-menu-") + suffix))
            return QStringLiteral("existing menu grab failed");
        QMetaObject::invokeMethod(menu, "close");

        const QString now = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
        composer.observeRun(
            {{QStringLiteral("id"), QStringLiteral("run-") + suffix},
             {QStringLiteral("schedule_id"), QStringLiteral("morning")},
             {QStringLiteral("status"), QStringLiteral("failed")},
             {QStringLiteral("error_message"), QStringLiteral("Provider is not ready")},
             {QStringLiteral("finished_at"), now}});
        auto* toast = root->findChild<QObject*>(QStringLiteral("scheduleFailureToast"));
        if (toast == nullptr || !waitFor([&] { return toast->property("visible").toBool(); }))
            return QStringLiteral("failure toast did not open");
        QTest::qWait(80);
        if (!saveScene(window, folder, QStringLiteral("07-failure-toast-") + suffix))
            return QStringLiteral("toast grab failed");
        return {};
    };

    const QString light = shoot(faifo::Appearance::Mode::Light, QStringLiteral("light"));
    QVERIFY2(light.isEmpty(), qPrintable(light));
    const QString dark = shoot(faifo::Appearance::Mode::Dark, QStringLiteral("dark"));
    QVERIFY2(dark.isEmpty(), qPrintable(dark));
}

QTEST_MAIN(ComposerScheduleTest)
#include "ComposerScheduleTest.moc"
