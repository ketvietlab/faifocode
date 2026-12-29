// SPDX-License-Identifier: MPL-2.0
// The planning card of teams.planning_view/1, the board's round filter and Planning history,
// drawn from the engine's shared fixture (tests/daemon/fixtures/team-planning-view-v1.json).
// Run with QT_QPA_PLATFORM=offscreen; FAIFOCODE_PLANNING_GRABS saves each screen as a picture.
#include "FaifoAppearance.h"
#include "FaifoBadge.h"
#include "FaifoButton.h"
#include "FaifoChoice.h"
#include "FaifoDialog.h"
#include "FaifoSelect.h"
#include "FaifoStyle.h"
#include "FaifoToggle.h"
#include "daemon/TestSettings.h"
#include "teams/NewTeamForm.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPage.h"

#include <QBoxLayout>
#include <QDesktopServices>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTableWidget>
#include <QtTest>

#include <functional>

using namespace faifocode;

namespace {

QJsonObject engineCase(const QString& name) {
    static const QJsonArray cases = [] {
        QFile file(QStringLiteral(FAIFOCODE_SOURCE_DIR
                                  "/tests/daemon/fixtures/team-planning-view-v1.json"));
        if (!file.open(QIODevice::ReadOnly))
            return QJsonArray{};
        return QJsonDocument::fromJson(file.readAll()).object().value("cases").toArray();
    }();
    for (const auto& value : cases)
        if (value.toObject().value("name").toString() == name)
            return value.toObject();
    return {};
}

QJsonObject answerOf(const QString& name) { return engineCase(name).value("response").toObject(); }

QJsonObject viewOf(const QString& name) { return answerOf(name).value("planning").toObject(); }

QJsonObject task(const QString& id, const QString& state, int round) {
    QJsonObject json{{"id", id},
                     {"title", "Task " + id},
                     {"state", state},
                     {"owner", "dev1"},
                     {"lane", "Web"},
                     {"criteria", QJsonArray{}},
                     {"depends_on", QJsonArray{}}};
    if (round > 0)
        json.insert("planning_round", round);
    return json;
}

// A team as the engine lists it, with the planning summary of `view`.
QJsonObject teamFor(const QJsonObject& view, int revision = 5) {
    const auto stage = view.value("stage").toString();
    const bool planning = stage == "writing" || stage == "needs_changes" ||
                          stage == "waiting_owner" || stage == "needs_check";
    QJsonObject team{
        {"id", "3"},
        {"name", "Shop"},
        {"goal", "Refunds"},
        {"repository", "/work/shop"},
        {"integration_branch", "team/shop"},
        {"merge_policy", "leader"},
        {"planning_document_mode", true},
        {"planning", planning},
        {"planning_view", QJsonValue::Null},
        {"members",
         QJsonArray{QJsonObject{{"session_id", "lead"}, {"role", "leader"}, {"name", "Lead"}},
                    QJsonObject{{"session_id", "dev1"}, {"role", "developer"}, {"name", "Dev"}}}},
        {"tasks",
         QJsonArray{task("T-1", "ready", view.value("round").toInt()),
                    task("T-2", "done", view.value("round").toInt()), task("T-9", "ready", 0)}},
        {"decisions", QJsonArray{}},
        {"revision", revision}};
    if (!view.isEmpty())
        team.insert("planning_view",
                    QJsonObject{{"round", view.value("round")}, {"stage", view.value("stage")}});
    return team;
}

struct FakeDaemon {
    QList<QPair<QString, QJsonObject>> sent;
    QHash<QString, QJsonObject> answers;
    QSet<QString> held;
    TeamDirectory::Transport transport() {
        return [this](const QString& type, const QJsonObject& payload, TeamDirectory::Reply reply) {
            sent.append({type, payload});
            if (held.contains(type))
                return;
            const QJsonObject answer = answers.value(type, {{"ok", true}});
            reply(answer, answer.value("ok").toBool() ? QString{}
                                                      : answer.value("error_message").toString());
        };
    }
    int count(const QString& type) const {
        return static_cast<int>(std::count_if(
            sent.cbegin(), sent.cend(), [&](const auto& entry) { return entry.first == type; }));
    }
    QJsonObject last(const QString& type) const {
        for (auto it = sent.crbegin(); it != sent.crend(); ++it)
            if (it->first == type)
                return it->second;
        return {};
    }
};

// Everything the card says: labels, buttons and the painted widgets' accessible names.
QString said(const QWidget* root) {
    QStringList lines;
    for (const auto* widget : root->findChildren<QWidget*>()) {
        if (const auto* label = qobject_cast<const QLabel*>(widget))
            lines << label->text();
        if (const auto* button = qobject_cast<const QAbstractButton*>(widget))
            lines << button->text();
        lines << widget->accessibleName();
    }
    return lines.join('\n');
}

QStringList rows(const TeamPage& page) {
    QStringList ids;
    for (int row = 0; row < page.tasksTable()->rowCount(); ++row)
        ids << page.tasksTable()->item(row, 0)->text();
    return ids;
}

// A theme change rebuilds the card, so the widget is looked up again after each one.
void grab(const std::function<QWidget*()>& find, const QString& name) {
    const QString folder = qEnvironmentVariable("FAIFOCODE_PLANNING_GRABS");
    if (folder.isEmpty())
        return;
    auto& appearance = faifo::Appearance::instance();
    for (const bool dark : {false, true}) {
        appearance.setMode(dark ? faifo::Appearance::Mode::Dark : faifo::Appearance::Mode::Light);
        QTest::qWait(150);
        QWidget* widget = find();
        QVERIFY(widget);
        QVERIFY(widget->grab().save(folder + '/' + name + (dark ? "-dark.png" : "-light.png")));
    }
    appearance.setMode(faifo::Appearance::Mode::Light);
}

} // namespace

class TeamPagePlanningViewTest final : public QObject {
    Q_OBJECT

  private:
    FakeDaemon daemon_;
    std::unique_ptr<TeamDirectory> teams_;
    QList<QUrl> openedUrls_;

    std::unique_ptr<TeamPage> show(const QJsonObject& team, const QJsonObject& overview,
                                   bool supported = true, const QJsonObject& sdd = {}) {
        daemon_ = {};
        daemon_.answers.insert("team.list", {{"ok", true}, {"teams", QJsonArray{team}}});
        daemon_.answers.insert("team.get", {{"ok", true}, {"team", team}});
        daemon_.answers.insert("team.planning.overview", overview);
        daemon_.answers.insert("team.planning.sdd.get", sdd);
        teams_ = std::make_unique<TeamDirectory>();
        teams_->setTransport(daemon_.transport());
        teams_->setAvailable(true);
        teams_->setPlanPullRequestSupported(true);
        teams_->setPlanningSddSupported(true);
        teams_->setPlanningSddV2Supported(true);
        teams_->setPlanningViewSupported(supported);
        auto page = std::make_unique<TeamPage>(teams_.get(), "3", "/work/shop");
        page->resize(1024, 1100);
        page->show();
        return page;
    }

    static QWidget* card(TeamPage& page) { return page.findChild<QWidget*>("teamPlanningCard"); }

    // A rebuilt section's old widgets go with the next turn of the event loop.
    static void settle() {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QTest::qWait(20);
    }

  private slots:
    void captureUrl(const QUrl& url) { openedUrls_.append(url); }

    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        isolateTestSettings("TeamPagePlanningViewTest");
        faifo::Style::install(*qApp);
        QVERIFY(!engineCase("owner-turn").isEmpty());
    }

    void eachStageIsDrawnFromTheEngine_data() {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("expected");
        QTest::newRow("writing") << "writing-v2" << "Writing";
        QTest::newRow("invalid documents") << "invalid-v2" << "Needs changes";
        QTest::newRow("your turn") << "owner-turn" << "Waiting for you";
        QTest::newRow("standard, your turn") << "standard-owner-turn" << "Waiting for you";
        QTest::newRow("moved after the check") << "open-pr-moved-head" << "Needs another check";
        QTest::newRow("handoff") << "approved-before-handoff" << "In progress";
        QTest::newRow("working") << "tasks-include-ready" << "In progress";
        QTest::newRow("missing evidence") << "delivery-gap-after-refresh" << "1 gap";
        QTest::newRow("delivered") << "verified-delivery" << "Round 2 delivered";
        QTest::newRow("ended") << "ended" << "Round 3 ended without approval";
        QTest::newRow("archived") << "archived-v1" << "Round 1 archived";
        QTest::newRow("old standard round")
            << "older-standard-unknown-counts-and-pr" << "Round 1 ended without approval";
    }

    void eachStageIsDrawnFromTheEngine() {
        QFETCH(QString, name);
        QFETCH(QString, expected);
        const auto view = viewOf(name);
        QVERIFY(!view.isEmpty());
        auto page = show(teamFor(view), answerOf(name));
        QTRY_VERIFY(card(*page) && !card(*page)->findChild<QWidget*>("teamPlanningLoading") &&
                    said(card(*page)).contains(expected));
        settle();
        auto* panel = card(*page);
        QCOMPARE(daemon_.count("team.planning.overview"), 1);
        // No task list in the card, and no code of the protocol on the screen.
        QVERIFY(!panel->findChild<QTableWidget*>());
        const auto text = said(panel);
        for (const auto* code :
             {"waiting_owner", "needs_check", "needs_changes", "in_progress", "check_pr_head",
              "review_plan", "wrong_head", "write_plan", "not_used", "not_checked", "spec_driven"})
            QVERIFY2(!text.contains(QLatin1String(code)), code);
        // The accent and the primary button only when the next step is the user's.
        const bool mine = view.value("next").toObject().value("who") == "owner";
        int primary = 0;
        for (auto* button : panel->findChildren<faifo::Button*>())
            primary += button->variant() == faifo::ButtonVariant::Primary;
        QCOMPARE(primary, mine ? 1 : 0);
        const auto* next = panel->findChild<QWidget*>("teamPlanningNext");
        const auto stage = view.value("stage").toString();
        const bool closed = stage == "delivered" || stage == "ended" || stage == "archived";
        const bool toClose = view.value("next").toObject().value("code") == "close_gaps";
        QCOMPARE(next == nullptr, closed || toClose);
        if (next)
            QCOMPARE(next->property("kind").toString() == "owner", mine);
        grab([&]() -> QWidget* { return card(*page); }, name);
    }

    void thePlanReviewOfTheRoundIsOneLine() {
        const auto view = viewOf("owner-turn");
        const auto round = view.value("round").toInteger();
        auto team = teamFor(view);
        const auto record = [round](const QString& state, const QString& verdict, int findings) {
            QJsonObject json{
                {"number", round}, {"head_commit", QString(40, 'a')}, {"state", state}};
            if (!verdict.isEmpty())
                json.insert("verdict", verdict);
            if (findings >= 0)
                json.insert("findings", findings);
            return json;
        };
        const auto lineOf = [](TeamPage& page) {
            const auto* line = card(page)->findChild<QLabel*>("teamPlanningReview");
            return line ? line->text() : QString{};
        };
        const QList<std::pair<QJsonObject, QString>> cases{
            {record("queued", {}, -1), "waiting for the reviewer"},
            {record("reviewing", {}, -1), "is reading it"},
            {record("reviewed", "no_findings", 0), "no findings"},
            {record("reviewed", "findings", 2), "2 finding"}};
        int index = 0;
        for (const auto& [review, expected] : cases) {
            team.insert("plan_reviews", QJsonArray{review});
            auto page = show(team, answerOf("owner-turn"));
            QTRY_VERIFY(card(*page) && lineOf(*page).contains(expected));
            QVERIFY(lineOf(*page).contains(QString(12, 'a')));
            settle();
            grab([&]() -> QWidget* { return card(*page); },
                 QStringLiteral("plan-review-%1").arg(index++));
        }
        // A review of a head the plan has moved on from is not the plan's review.
        auto old = record("reviewed", "findings", 2);
        old.insert("superseded", true);
        team.insert("plan_reviews", QJsonArray{old});
        auto page = show(team, answerOf("owner-turn"));
        QTRY_VERIFY(card(*page) && !card(*page)->findChild<QWidget*>("teamPlanningLoading"));
        settle();
        QVERIFY(lineOf(*page).isEmpty());
    }

    void aRowWithoutAPathShowsItsStateAndNoFile() {
        const auto view = viewOf("writing-v2");
        auto page = show(teamFor(view), answerOf("writing-v2"));
        QTRY_VERIFY(card(*page) &&
                    card(*page)->findChild<QWidget*>("teamPlanningDocument_specify"));
        settle();
        int without = 0;
        for (const auto& value : view.value("documents").toArray()) {
            const auto document = value.toObject();
            const auto id = document.value("id").toString();
            if (document.contains("path") || id == "analyze")
                continue;
            auto* row = card(*page)->findChild<QWidget*>("teamPlanningDocument_" + id);
            if (!row)
                continue;
            ++without;
            QVERIFY(row->findChild<QWidget*>("teamPlanningDocumentState"));
            QVERIFY2(!said(row).contains(".md"), qPrintable(said(row)));
            QVERIFY(!row->findChild<QAbstractButton*>());
        }
        QVERIFY(without > 0);
    }

    void aTeamThatNeverPlannedOffersNewPlanningWithoutARead() {
        auto page = show(teamFor({}), answerOf("never-planned"));
        settle();
        QVERIFY(card(*page));
        QVERIFY(card(*page)->findChild<QAbstractButton*>("teamPlanningStart"));
        QCOMPARE(daemon_.count("team.planning.overview"), 0);
        grab([&]() -> QWidget* { return card(*page); }, "never-planned");
    }

    void anOlderEngineKeepsItsOwnSection() {
        auto page = show(teamFor(viewOf("owner-turn")), answerOf("owner-turn"), false);
        settle();
        QVERIFY(!card(*page));
        QCOMPARE(daemon_.count("team.planning.overview"), 0);
        QVERIFY(page->findChild<QWidget*>("teamPlanningBanner"));
    }

    void loadingThenAFailedReadCanBeTriedAgain() {
        const auto view = viewOf("owner-turn");
        daemon_ = {};
        auto page = show(teamFor(view), {{"ok", false}, {"error_message", "boom"}});
        QTRY_VERIFY(page->findChild<QWidget*>("teamPlanningUnavailable"));
        QVERIFY(!said(card(*page)).contains("boom"));
        grab([&]() -> QWidget* { return card(*page); }, "unavailable");
        daemon_.held.insert("team.planning.overview");
        page->findChild<QAbstractButton*>("teamPlanningRetry")->click();
        QTRY_VERIFY(page->findChild<QWidget*>("teamPlanningLoading"));
        settle();
        QCOMPARE(daemon_.count("team.planning.overview"), 2);
        grab([&]() -> QWidget* { return card(*page); }, "loading");
        // A lost connection keeps the team listed, and the card says it cannot read.
        teams_->setDisconnected();
        QTRY_VERIFY(page->findChild<QWidget*>("teamPlanningUnavailable"));
    }

    void aFailedReadOfANewRevisionStopsOfferingTheOldOne() {
        const auto view = viewOf("owner-turn");
        auto page = show(teamFor(view), answerOf("owner-turn"));
        QTRY_VERIFY(page->findChild<QAbstractButton*>("teamPlanningOpenPR"));
        const auto team = teamFor(view, 6);
        daemon_.answers.insert("team.get", {{"ok", true}, {"team", team}});
        daemon_.answers.insert("team.planning.overview", {{"ok", false}});
        teams_->applyEvent("team.changed", {{"team", team}});
        QTRY_VERIFY(page->findChild<QWidget*>("teamPlanningUnavailable"));
        settle();
        QVERIFY(!page->findChild<QAbstractButton*>("teamPlanningOpenPR"));
        QVERIFY(page->findChild<QAbstractButton*>("teamPlanningRetry"));
        // Trying again waits for the answer without bringing the old view back.
        daemon_.held.insert("team.planning.overview");
        page->findChild<QAbstractButton*>("teamPlanningRetry")->click();
        QTRY_VERIFY(page->findChild<QWidget*>("teamPlanningLoading"));
        settle();
        QVERIFY(!page->findChild<QAbstractButton*>("teamPlanningOpenPR"));
    }

    void openingFollowsTheViewAndOnlyHttps() {
        QDesktopServices::setUrlHandler("https", this, "captureUrl");
        const auto restore = qScopeGuard([] { QDesktopServices::unsetUrlHandler("https"); });
        openedUrls_.clear();
        auto page = show(teamFor(viewOf("owner-turn")), answerOf("owner-turn"));
        QTRY_VERIFY(page->findChild<QAbstractButton*>("teamPlanningOpenPR"));
        page->findChild<QAbstractButton*>("teamPlanningOpenPR")->click();
        QCOMPARE(
            openedUrls_,
            QList<QUrl>{QUrl(
                viewOf("owner-turn").value("pull_request").toObject().value("url").toString())});
        QSignalSpy conversation(page.get(), &TeamPage::conversationRequested);
        page = show(teamFor(viewOf("writing-v2")), answerOf("writing-v2"));
        QSignalSpy asked(page.get(), &TeamPage::conversationRequested);
        QTRY_VERIFY(page->findChild<QAbstractButton*>("teamPlanningOpenConversation"));
        page->findChild<QAbstractButton*>("teamPlanningOpenConversation")->click();
        QCOMPARE(asked.size(), 1);
        QCOMPARE(asked.first().first().toString(), "lead");

        auto answer = answerOf("owner-turn");
        auto view = answer.value("planning").toObject();
        view.insert("pull_request", QJsonObject{{"url", "http://example.test/1"}, {"number", 1}});
        answer.insert("planning", view);
        page = show(teamFor(view), answer);
        QTRY_VERIFY(page->findChild<QWidget*>("teamPlanningNext"));
        settle();
        QVERIFY(!page->findChild<QAbstractButton*>("teamPlanningOpenPR"));
    }

    void aRoundWithNothingToDoHasNoNextStep_data() {
        QTest::addColumn<QString>("code");
        QTest::addColumn<bool>("gaps");
        QTest::addColumn<bool>("shown");
        QTest::newRow("none") << "none" << false << false;
        QTest::newRow("none with a gap") << "none" << true << false;
        QTest::newRow("gaps to close") << "close_gaps" << true << false;
        QTest::newRow("a code this app does not know") << "later_step" << false << true;
    }

    void aRoundWithNothingToDoHasNoNextStep() {
        QFETCH(QString, code);
        QFETCH(bool, gaps);
        QFETCH(bool, shown);
        auto answer = answerOf("standard-owner-turn");
        auto view = answer.value("planning").toObject();
        view.insert("stage", code == "close_gaps" ? "gaps" : "in_progress");
        view.insert("next", QJsonObject{{"code", code}, {"who", "none"}});
        view.insert("steps", QJsonArray{QJsonObject{{"id", "approval"}, {"state", "done"}},
                                        QJsonObject{{"id", "tasks"}, {"state", "done"}},
                                        QJsonObject{{"id", "delivery"}, {"state", "now"}}});
        if (gaps)
            view.insert("gaps", QJsonArray{QJsonObject{{"id", "FR-002"},
                                                       {"task_id", "T-2"},
                                                       {"reason", "No test covers it"}}});
        answer.insert("planning", view);
        auto page = show(teamFor(view), answer);
        QTRY_VERIFY(card(*page) && !card(*page)->findChild<QWidget*>("teamPlanningLoading") &&
                    card(*page)->findChild<QWidget*>("teamPlanningSteps"));
        settle();
        // Saved before the checks, so a run without the fix still leaves its pictures.
        grab([&]() -> QWidget* { return card(*page); },
             QStringLiteral("standard-in-progress-") + code + (gaps ? "-gap" : ""));
        settle();
        auto* panel = card(*page);
        QVERIFY(said(panel).contains(code == "close_gaps" ? "1 gap" : "In progress"));
        QCOMPARE(panel->findChild<QWidget*>("teamPlanningNext") != nullptr, shown);
        QCOMPARE(panel->findChild<QAbstractButton*>("teamPlanningOpenConversation") != nullptr,
                 shown);
        if (!shown) {
            // The documents follow the steps with no room kept for the missing box.
            auto* steps = panel->findChild<QWidget*>("teamPlanningSteps");
            auto* body = steps->parentWidget()->layout();
            const int after = body->indexOf(steps) + 1;
            QVERIFY(after == body->count() || body->itemAt(after)->widget());
        }
    }

    void anArchivedTaskOpensReadOnly() {
        auto page = show(teamFor(viewOf("delivery-gap-after-refresh")),
                         answerOf("delivery-gap-after-refresh"));
        daemon_.answers.insert("team.task.get", {{"ok", true},
                                                 {"task", QJsonObject{{"id", "T-23"},
                                                                      {"title", "Refund totals"},
                                                                      {"state", "done"},
                                                                      {"archived_round", 3}}}});
        QTRY_VERIFY(page->findChild<QWidget*>("teamPlanningSteps"));
        auto* dialog = page->openTask("T-23");
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->findChild<QWidget*>("teamTaskArchived"));
        settle();
        QVERIFY(!dialog->findChild<QWidget*>("teamTaskGone"));
        QVERIFY(!dialog->findChild<QAbstractButton*>("teamTaskEditOpen")->isVisible());
        QVERIFY(!dialog->findChild<QAbstractButton*>("teamTaskStateOpen")->isVisible());
    }

    void theBoardShowsOneRoundWithTheStateFilter() {
        auto page = show(teamFor(viewOf("tasks-include-ready")), answerOf("tasks-include-ready"));
        QTRY_VERIFY(page->findChild<QAbstractButton*>("teamPlanningShowBoard"));
        QCOMPARE(rows(*page), (QStringList{"T-1", "T-2", "T-9"}));
        page->findChild<QAbstractButton*>("teamPlanningShowBoard")->click();
        QTRY_COMPARE(rows(*page), (QStringList{"T-1", "T-2"}));
        page->setTaskFilter("ready");
        QCOMPARE(rows(*page), QStringList{"T-1"});
        grab([&]() -> QWidget* { return page.get(); }, "board-filtered");
        page->findChild<QAbstractButton*>("teamTaskPlanFilterClear")->click();
        QTRY_COMPARE(rows(*page), (QStringList{"T-1", "T-9"}));
    }

    void historyOpensOnTheNewestRoundAndReadsOlderOnes() {
        auto page = show(teamFor(viewOf("owner-turn")), answerOf("owner-turn"));
        daemon_.answers.insert("team.planning.history", answerOf("history-first-page"));
        daemon_.answers.insert("team.planning.round.get", answerOf("owner-turn"));
        QTRY_VERIFY(page->findChild<QAbstractButton*>("teamPlanningHistoryOpen"));
        page->findChild<QAbstractButton*>("teamPlanningHistoryOpen")->click();
        auto* dialog = page->findChild<faifo::Dialog*>("teamPlanningHistoryDialog");
        QVERIFY(dialog);
        QVERIFY(dialog->findChild<QAbstractButton*>("teamPlanningHistoryRound_3")->isChecked());
        QCOMPARE(daemon_.last("team.planning.round.get").value("round").toInt(), 3);
        QVERIFY(!daemon_.last("team.planning.round.get").contains("revision"));
        QVERIFY(dialog->findChild<QWidget*>("teamPlanningDocuments"));
        grab([&]() -> QWidget* { return dialog; }, "history");

        daemon_.answers.insert("team.planning.history", answerOf("history-last-page"));
        daemon_.answers.insert("team.planning.round.get", answerOf("archived-v1"));
        dialog->findChild<QAbstractButton*>("teamPlanningHistoryMore")->click();
        QCOMPARE(daemon_.last("team.planning.history").value("before").toInt(), 2);
        auto* old = dialog->findChild<QAbstractButton*>("teamPlanningHistoryRound_1");
        QVERIFY(old);
        // The feature's line belongs to the row: a press there chooses the round too.
        settle();
        QTest::mouseClick(old, Qt::LeftButton, {}, QPoint(20, old->height() - 4));
        settle();
        QCOMPARE(daemon_.last("team.planning.round.get").value("round").toInt(), 1);
        QVERIFY(dialog->findChild<QWidget*>("teamPlanningDocuments"));
        dialog->reject();
    }

    void anEmptyHistorySaysSo() {
        auto page = show(teamFor(viewOf("owner-turn")), answerOf("owner-turn"));
        daemon_.answers.insert("team.planning.history", answerOf("history-empty"));
        QTRY_VERIFY(page->findChild<QAbstractButton*>("teamPlanningHistoryOpen"));
        page->findChild<QAbstractButton*>("teamPlanningHistoryOpen")->click();
        QCOMPARE(page->findChild<QLabel*>("teamPlanningHistoryStatus")->text(),
                 "No planning round is recorded yet.");
        QCOMPARE(daemon_.count("team.planning.round.get"), 0);
    }

    void historyRecoverySeparatesPreviewAndConfirmation_data() {
        QTest::addColumn<int>("width");
        QTest::addColumn<double>("zoom");
        QTest::addColumn<bool>("recoverable");
        QTest::newRow("narrow") << 420 << 1.0 << true;
        QTest::newRow("wide-zoomed") << 1024 << 1.25 << true;
        QTest::newRow("cancelled") << 1024 << 1.0 << false;
    }

    void historyRecoverySeparatesPreviewAndConfirmation() {
        QFETCH(int, width);
        QFETCH(double, zoom);
        QFETCH(bool, recoverable);
        auto team = teamFor(viewOf("owner-turn"));
        team.insert("planning_recovery_available", true);
        auto page = show(team, answerOf("owner-turn"));
        const auto restoreZoom = qScopeGuard([] { faifo::Appearance::instance().setZoom(1.0); });
        faifo::Appearance::instance().setZoom(zoom);
        page->resize(width, 900);
        const QString url = "https://github.com/example/shop/pull/42";
        daemon_.answers.insert(
            "team.planning.history",
            {{"ok", true},
             {"rounds", QJsonArray{QJsonObject{
                            {"round", 8}, {"stage", "ended"}, {"feature", "008-checkout"}}}}});
        daemon_.answers.insert(
            "team.planning.round.get",
            {{"ok", true},
             {"planning", QJsonObject{{"stage", "ended"}, {"recovery_candidate", recoverable}}}});
        const QJsonObject group{
            {"deliverable", "checkout"},
            {"title", "Checkout"},
            {"candidates", QJsonArray{QJsonObject{{"task", "T-2"}, {"available", true}},
                                      QJsonObject{{"task", "T-3"}, {"available", false}}}}};
        const QJsonObject preview{
            {"preview_id", "fixture"},    {"pull_request", url},
            {"feature", "008-checkout"},  {"branch", "legacy/checkout"},
            {"base", "integration"},      {"expected_branch", "spec/008-checkout"},
            {"head", QString(40, 'a')},   {"merge_commit", QString(40, 'b')},
            {"groups", QJsonArray{group}}};
        daemon_.answers.insert("team.planning.sdd.recover.preview",
                               {{"ok", false}, {"error_message", "The checked head changed."}});
        daemon_.answers.insert(
            "team.planning.sdd.recover",
            {{"ok", false},
             {"error_message", "Resolve the listed task mappings before recovery."},
             {"deliverables", QJsonArray{"checkout"}}});
        QTRY_VERIFY(page->findChild<QAbstractButton*>("teamPlanningHistoryOpen"));
        page->findChild<QAbstractButton*>("teamPlanningHistoryOpen")->click();
        QTRY_COMPARE(daemon_.count("team.planning.round.get"), 1);
        if (!recoverable) {
            QVERIFY(!page->findChild<QAbstractButton*>("teamPlanningRecover"));
            return;
        }
        QTRY_VERIFY(page->findChild<QAbstractButton*>("teamPlanningRecover"));
        auto* recover = page->findChild<QAbstractButton*>("teamPlanningRecover");
        recover->setFocus();
        QTest::keyClick(recover, Qt::Key_Space);
        auto* dialog = page->findChild<faifo::Dialog*>("teamPlanningRecoveryDialog");
        QVERIFY(dialog);
        auto* confirm = dialog->findChild<QAbstractButton*>("teamPlanningRecoveryConfirm");
        QVERIFY(confirm && !confirm->isEnabled());
        auto* field = dialog->findChild<QLineEdit*>("teamPlanningRecoveryUrl");
        QVERIFY(field);
        field->setText(url);
        auto* verify = dialog->findChild<QAbstractButton*>("teamPlanningRecoveryPreview");
        QVERIFY(verify && verify->isEnabled());
        verify->click();
        auto* status = dialog->findChild<QLabel*>("teamPlanningRecoveryStatus");
        QVERIFY(status);
        QCOMPARE(status->text(), QString("The checked head changed."));
        QVERIFY(!confirm->isEnabled());
        daemon_.answers.insert("team.planning.sdd.recover.preview",
                               {{"ok", true}, {"preview", preview}});
        verify->click();
        QCOMPARE(daemon_.last("team.planning.sdd.recover.preview").value("round").toInt(), 8);
        QCOMPARE(daemon_.count("team.planning.sdd.recover"), 0);
        QVERIFY(!confirm->isEnabled());
        auto* choice = dialog->findChild<faifo::Select*>();
        QVERIFY(choice);
        QVERIFY(dialog->findChild<QLabel*>());
        const auto labels = dialog->findChildren<QLabel*>();
        QVERIFY(std::any_of(labels.cbegin(), labels.cend(), [](const QLabel* label) {
            return label->text().contains("Task T-3 is unavailable");
        }));
        grab([&]() -> QWidget* { return dialog; },
             QStringLiteral("recovery-%1").arg(QString::fromLatin1(QTest::currentDataTag())));
        choice->setCurrentIndex(1);
        QVERIFY(confirm->isEnabled());
        confirm->click();
        const auto applied = daemon_.last("team.planning.sdd.recover");
        QCOMPARE(applied.value("preview_id"), QJsonValue("fixture"));
        QCOMPARE(applied.value("choices").toObject().value("checkout"), QJsonValue("T-2"));
        QVERIFY(status->text().contains("Deliverables to reconcile: checkout"));
        daemon_.answers.insert("team.planning.sdd.recover", {{"ok", true}});
        confirm->click();
        QVERIFY(!confirm->isEnabled());
    }

    // The new-planning dialog, pictured for the comparison with the mock.
    void newPlanningShowsTheTwoCards() {
        auto page = show(teamFor({}), answerOf("never-planned"));
        QTRY_VERIFY(page->findChild<QAbstractButton*>("teamPlanningStart"));
        page->findChild<QAbstractButton*>("teamPlanningStart")->click();
        auto* dialog = page->findChild<faifo::Dialog*>("teamPlanningWorkflowDialog");
        QVERIFY(dialog);
        QCOMPARE(dialog->findChildren<faifo::Choice*>().size(), 2);
        grab([&]() -> QWidget* { return dialog; }, "new-planning");
        auto* specDriven = dialog->findChild<faifo::Choice*>("teamPlanningWorkflowSpecDriven");
        QTest::mouseClick(specDriven, Qt::LeftButton, {}, specDriven->rect().center());
        settle();
        QVERIFY(specDriven->isChecked());
        grab([&]() -> QWidget* { return dialog; }, "new-planning-spec-driven");
    }

    // The card in a narrow window and at 125%.
    void theTeamFormOffersTheSameTwoCards() {
        auto page = show(teamFor({}), answerOf("never-planned"));
        const QVariantList models{QVariantMap{{"provider", "claude"},
                                              {"model", "claude-opus-5"},
                                              {"displayName", "Claude Opus 5"},
                                              {"isDefault", true}}};
        NewTeamForm form(teams_.get(), "/work/shop", models);
        form.findChild<faifo::Checkbox*>("teamPlanningFirst")->setChecked(true);
        form.resize(960, form.sizeHint().height());
        form.show();
        settle();
        QVERIFY(form.findChild<QWidget*>("teamPlanningWorkflow")->isVisible());
        grab([&]() -> QWidget* { return &form; }, "team-form");
    }

    void theCardFitsANarrowAndAZoomedWindow() {
        auto page = show(teamFor(viewOf("delivery-gap-after-refresh")),
                         answerOf("delivery-gap-after-refresh"));
        QTRY_VERIFY(page->findChild<QWidget*>("teamPlanningSteps"));
        for (const auto& [width, zoom] : {std::pair{420, 1.0}, std::pair{1024, 1.25}}) {
            faifo::Appearance::instance().setZoom(zoom);
            page->resize(width, 1100);
            QTest::qWait(100);
            settle();
            auto* panel = card(*page);
            QVERIFY(panel);
            QVERIFY(panel->width() <= width);
            // Stacked or in a row, the stepper has the height of what it draws.
            auto* steps = panel->findChild<QWidget*>("teamPlanningSteps");
            QVERIFY(steps);
            QCOMPARE(steps->height(), steps->heightForWidth(steps->width()));
            for (auto* button : panel->findChildren<QAbstractButton*>())
                if (button->isVisible())
                    QVERIFY2(button->mapTo(panel, button->rect().bottomRight()).x() <=
                                 panel->width(),
                             qPrintable(button->text()));
            grab([&]() -> QWidget* { return card(*page); }, zoom > 1 ? "zoom-125" : "narrow");
        }
        faifo::Appearance::instance().setZoom(1.0);
    }

    void approvedHandoffShowsLaneBlockersAndRetriesTheExactRound() {
        const auto view = viewOf("owner-turn");
        auto team = teamFor(view);
        const auto merge = QString(40, u'b');
        const auto number = view.value("round");
        const QJsonObject request{{"state", "retry"},
                                  {"number", number},
                                  {"expected_revision", 3},
                                  {"merge_commit", merge},
                                  {"error_message", "Lane Web has no developer."}};
        const QJsonObject record{
            {"planning_sdd_version", 2},
            {"revision", 3},
            {"number", number},
            {"state", "approved"},
            {"merge_commit", merge},
            {"pull_request", "https://example.invalid/team/plan/pull/1"},
            {"handoff_request", request},
            {"dispatch_queue",
             QJsonArray{
                 QJsonObject{{"task_id", "T-2"}, {"lane", "Api"}, {"reason", "dependencies"}}}}};
        team.insert("plan_sdd", record);
        team.insert("plan_pull_request", QJsonObject{{"number", number}});
        team.insert("planning", false);
        auto page = show(team, answerOf("owner-turn"), true, {{"ok", true}, {"sdd", record}});
        auto find = [&] { return page->findChild<QWidget*>("teamSddProgress"); };
        QTRY_VERIFY(page->findChild<QAbstractButton*>("teamSddHandoffAction"));
        QVERIFY(said(find()).contains("Waiting for dependencies"));
        QVERIFY(said(find()).contains("Lane Web has no developer."));
        for (const auto& [width, zoom] : {std::pair{420, 1.0}, std::pair{1024, 1.25}}) {
            faifo::Appearance::instance().setZoom(zoom);
            page->resize(width, 1100);
            settle();
            QTRY_VERIFY(find());
            QVERIFY(find()->width() <= width);
            grab(find, zoom > 1 ? "handoff-retry-zoom-125" : "handoff-retry-narrow");
        }
        faifo::Appearance::instance().setZoom(1.0);
        QTRY_VERIFY(page->findChild<QAbstractButton*>("teamSddHandoffAction"));
        auto* retry = page->findChild<QAbstractButton*>("teamSddHandoffAction");
        daemon_.answers.insert("team.planning.sdd.handoff",
                               {{"ok", false}, {"error_message", "Connection lost."}});
        retry->setFocus();
        QTest::keyClick(retry, Qt::Key_Space);
        QCOMPARE(daemon_.last("team.planning.sdd.handoff").value("number"), number);
        QCOMPARE(daemon_.last("team.planning.sdd.handoff").value("merge_commit"),
                 QJsonValue(merge));
        QCOMPARE(daemon_.last("team.planning.sdd.handoff").value("expected_revision"),
                 QJsonValue(3));
        QVERIFY(retry->isEnabled());
        QVERIFY(said(find()).contains("Connection lost."));

        page.reset();
        auto wrong = record;
        auto wrongRequest = request;
        wrongRequest.insert("expected_revision", 2);
        wrong.insert("handoff_request", wrongRequest);
        page = show(team, answerOf("owner-turn"), true, {{"ok", true}, {"sdd", wrong}});
        QTRY_VERIFY(page->findChild<QWidget*>("teamSddDispatch"));
        QVERIFY(!page->findChild<QAbstractButton*>("teamSddHandoffAction"));
    }

    void amendmentPreviewShowsPriorTasksAndDependencyChanges() {
        const auto view = viewOf("owner-turn");
        auto team = teamFor(view);
        const QJsonObject record{
            {"planning_sdd_version", 2},
            {"revision", 3},
            {"number", view.value("round")},
            {"state", "checked"},
            {"head", QString(40, u'a')},
            {"amendment",
             QJsonObject{
                 {"round", 1},
                 {"revision", 2},
                 {"preview",
                  QJsonObject{
                      {"requirements",
                       QJsonArray{QJsonObject{{"id", "FR-001"}, {"change", "changed"}}}},
                      {"groups",
                       QJsonArray{QJsonObject{{"id", "Search"},
                                              {"change", "changed"},
                                              {"previous_task", "T-2"},
                                              {"adopt_task", "T-42"},
                                              {"before_dependencies", QJsonArray{"Data"}},
                                              {"after_dependencies", QJsonArray{"Index"}}},
                                  QJsonObject{{"id", "Legacy"}, {"change", "removed"}}}}}}}}};
        auto projection = record;
        projection.remove("amendment");
        projection.insert("amendment_preview", true);
        team.insert("plan_sdd", projection);
        team.insert("plan_pull_request", QJsonObject{{"number", view.value("round")}});
        auto page = show(team, answerOf("owner-turn"), true, {{"ok", true}, {"sdd", record}});
        const auto find = [&] { return page->findChild<QWidget*>("teamSddProgress"); };
        QTRY_VERIFY(find());
        QTRY_VERIFY(said(find()).contains("Amends approved round 1, revision 2"));
        const auto text = said(find());
        QVERIFY(text.contains("Changed FR-001"));
        QVERIFY(text.contains("Previous task T-2"));
        QVERIFY(text.contains("Link existing task T-42"));
        QVERIFY(text.contains("Dependencies: Data → Index"));
        QVERIFY(text.contains("Removed Legacy"));
        for (const auto& [width, zoom] : {std::pair{420, 1.0}, std::pair{1024, 1.25}}) {
            faifo::Appearance::instance().setZoom(zoom);
            page->resize(width, 1100);
            settle();
            QTRY_VERIFY(find());
            QVERIFY(find()->width() <= width);
            grab(find, zoom > 1 ? "amendment-preview-zoom-125" : "amendment-preview-narrow");
        }
        faifo::Appearance::instance().setZoom(1.0);
    }

    void dependencyAdviceUsesTheCheckedRevisionAndFitsAtZoom() {
        const auto answer = answerOf("owner-turn");
        const auto view = viewOf("owner-turn");
        auto team = teamFor(view);
        const QJsonObject check{{"planning_sdd_version", 2},
                                {"revision", 3},
                                {"state", "checked"},
                                {"head", QString(40, u'a')}};
        team.insert("plan_sdd", check);
        const QJsonObject blocker{
            {"group", "Foundation"},
            {"direct", 6},
            {"indirect", 1},
            {"dependents", QJsonArray{"Search", "Reports", "API", "Copy", "Sync", "UI"}}};
        const QJsonObject advice{
            {"state", "available"},
            {"chain_length", 3},
            {"chain", QJsonArray{"Foundation", "API", "Delivery"}},
            {"ready", QJsonArray{"Foundation", "Feedback"}},
            {"ready_count", 2},
            {"ready_lane_count", 1},
            {"shared_lanes",
             QJsonArray{QJsonObject{{"lane", "Developer 1"},
                                    {"count", 2},
                                    {"groups", QJsonArray{"Foundation", "Feedback"}}}}},
            {"shared_lane_count", 1},
            {"blockers", QJsonArray{blocker}},
            {"blocker_count", 1},
            {"review_suggested", true}};
        auto ownerRecord = check;
        ownerRecord.insert("number", view.value("round"));
        ownerRecord.insert("validation", QJsonObject{{"dependency_advice", advice}});
        auto page = show(team, answer, true, {{"ok", true}, {"sdd", ownerRecord}});
        auto find = [&] { return page->findChild<QWidget*>("teamPlanningDependencyAdvice"); };
        QTRY_VERIFY(find());
        QCOMPARE(daemon_.last("team.planning.sdd.get").value("expected_revision"), QJsonValue(3));
        QVERIFY(said(find()).contains("Foundation blocks 6 directly and 1 indirectly"));
        auto* toggle = find()->findChild<QAbstractButton*>("teamPlanningDependencyDetails");
        QVERIFY(toggle);
        toggle->setFocus();
        QTest::keyClick(toggle, Qt::Key_Space);
        QVERIFY(toggle->isChecked());
        QVERIFY(toggle->text().contains("Hide"));
        for (const auto& [width, zoom] : {std::pair{420, 1.0}, std::pair{1024, 1.25}}) {
            faifo::Appearance::instance().setZoom(zoom);
            page->resize(width, 1100);
            settle();
            QTRY_VERIFY(find());
            QVERIFY(find()->width() <= width);
            grab(find, zoom > 1 ? "dependency-advice-zoom-125" : "dependency-advice-narrow");
        }
        faifo::Appearance::instance().setZoom(1.0);

        page.reset();
        ownerRecord.insert("revision", 2);
        page = show(team, answer, true, {{"ok", true}, {"sdd", ownerRecord}});
        QTRY_VERIFY(daemon_.count("team.planning.sdd.get") > 0);
        QVERIFY(!find());

        page.reset();
        auto invalid = check;
        invalid.insert("state", "invalid");
        team = teamFor(viewOf("invalid-v2"));
        team.insert("plan_sdd", invalid);
        ownerRecord = invalid;
        ownerRecord.insert("number", viewOf("invalid-v2").value("round"));
        ownerRecord.insert("validation",
                           QJsonObject{{"dependency_advice", QJsonObject{{"state", "invalid"}}}});
        page = show(team, answerOf("invalid-v2"), true, {{"ok", true}, {"sdd", ownerRecord}});
        QTRY_VERIFY(find());
        QVERIFY(said(find()).contains("Fix the prerequisites"));
        QVERIFY(!find()->findChild<QWidget*>("teamPlanningDependencyChain"));
    }
};

QTEST_MAIN(TeamPagePlanningViewTest)

#include "TeamPagePlanningViewTest.moc"
