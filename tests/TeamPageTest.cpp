// #466: the team page against a fake daemon — each section from a fixture team, the empty and
// paused states, answering, the task dialog, the handover request and a live update.
// Run with QT_QPA_PLATFORM=offscreen.
#include "teams/TeamPage.h"
#include "FaifoAppearance.h"
#include "FaifoBadge.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoChoice.h"
#include "FaifoDialog.h"
#include "FaifoEmptyState.h"
#include "FaifoExpandableText.h"
#include "FaifoMarkdownView.h"
#include "FaifoSelect.h"
#include "FaifoStyle.h"
#include "FaifoTextArea.h"
#include "FaifoTextField.h"
#include "FaifoToggle.h"
#include "TeamLanguage.h"
#include "daemon/TestSettings.h"
#include "teams/TeamDialogs.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamGoal.h"
#include "teams/TeamPageParts.h"
#include "teams/TeamPlanningWorkflow.h"
#include "teams/TeamTaskDialog.h"
#include "teams/TeamTaskSteps.h"
#include "teams/TeamTurnBudget.h"
#include "ui/InterfaceZoom.h"
#include "ui/Theme.h"

#include <QAbstractButton>
#include <QApplication>
#include <QDesktopServices>
#include <QDir>
#include <QHeaderView>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QLabel>
#include <QScopeGuard>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTextEdit>
#include <QUrl>
#include <QtTest>
#include <functional>

using namespace faifocode;

namespace {

QJsonObject member(const QString& session, const QString& role, const QString& name,
                   const QString& lane = {}) {
    QJsonObject json{{"session_id", session}, {"role", role}, {"name", name}, {"number", "1"}};
    if (role == "developer")
        json.insert("lane", lane), json.insert("paths", QJsonArray{"src/" + lane.toLower()});
    return json;
}

QJsonObject task(const QString& id, const QString& state, const QString& owner,
                 const QJsonArray& outside = {}) {
    return {{"id", id},
            {"title", "Task " + id},
            {"state", state},
            {"owner", owner},
            {"lane", "Web"},
            {"criteria", QJsonArray{QJsonObject{{"text", "Works"}, {"met", true}},
                                    QJsonObject{{"text", "Tested"}, {"met", false}}}},
            {"criteria_met", 1},
            {"outside_lane", outside},
            {"depends_on", QJsonArray{}},
            {"history", QJsonArray{QJsonObject{{"at", "2026-11-10T10:00:00.000Z"},
                                               {"actor", "lead"},
                                               {"kind", "created"},
                                               {"text", "Created"}},
                                   QJsonObject{{"at", "2026-11-10T10:05:00.000Z"},
                                               {"actor", "lead"},
                                               {"kind", "criteria"},
                                               {"text", "Criteria changed"}},
                                   QJsonObject{{"at", "2026-11-10T10:06:00.000Z"},
                                               {"actor", "user"},
                                               {"kind", "lane"},
                                               {"text", "Lane changed to Web"}}}}};
}

QJsonObject fixture(int revision = 1, int developers = 2, bool paused = false,
                    bool decision = true) {
    QJsonArray members{member("lead", "leader", "Lead")};
    for (int index = 1; index <= developers; ++index)
        members.append(member(QStringLiteral("dev%1").arg(index), "developer",
                              QStringLiteral("Dev %1").arg(index),
                              index == 1 ? "Web" : QStringLiteral("Api%1").arg(index)));
    members.append(member("rev", "reviewer", "Review"));
    QJsonArray decisions;
    if (decision)
        decisions.append(QJsonObject{{"id", "D-1"},
                                     {"kind", "question"},
                                     {"question", "FEATURE-001: Use Stripe?"},
                                     {"context", "Payments need a provider."},
                                     {"choices", QJsonArray{"PayPal", "Stripe"}},
                                     {"recommended", "Stripe"},
                                     {"task_id", "T-2"},
                                     {"raised_by", "lead"},
                                     {"raised_at", "2026-11-10T10:00:00.000Z"},
                                     {"state", "open"}});
    return {{"id", "7"},
            {"name", "Shop"},
            {"goal", "Checkout in one page"},
            {"repository", "/work/shop"},
            {"integration_branch", "team/shop"},
            {"merge_policy", "leader"},
            {"paused", paused},
            {"paused_reason", paused ? "budget" : ""},
            {"turn_budget", 60},
            {"automatic_turns", 23},
            {"members", members},
            {"tasks", QJsonArray{task("T-1", "in_progress", "dev1", QJsonArray{"docs/x.md"}),
                                 task("T-2", "blocked", "dev2"), task("T-3", "ready", "dev1"),
                                 task("T-4", "done", "dev2")}},
            {"decisions", decisions},
            {"open_decisions", decision ? 1 : 0},
            {"revision", revision}};
}

struct FakeDaemon {
    QList<QPair<QString, QJsonObject>> sent;
    QHash<QString, QJsonObject> answers;
    // While set, answers wait in `late` until the test delivers them.
    bool hold{false};
    QList<std::function<void()>> late;
    TeamDirectory::Transport transport() {
        return [this](const QString& type, const QJsonObject& payload, TeamDirectory::Reply reply) {
            sent.append({type, payload});
            const QJsonObject answer = answers.value(type, {{"ok", true}});
            const auto deliver = [answer, reply] {
                reply(answer, answer.value("ok").toBool()
                                  ? QString{}
                                  : answer.value("error_message").toString());
            };
            if (hold)
                late.append(deliver);
            else
                deliver();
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

QStringList labels(QWidget* root, const char* name) {
    QStringList result;
    for (auto* label : root->findChildren<QLabel*>(QLatin1String(name)))
        result.append(label->text());
    return result;
}

} // namespace

class TeamPageTest final : public QObject {
    Q_OBJECT

  private:
    FakeDaemon daemon_;
    std::unique_ptr<TeamDirectory> teams_;
    QList<QUrl> openedUrls_;

    void start(const QJsonObject& team) {
        QSettings().remove(QStringLiteral("teams/decisionAnswers/7"));
        daemon_ = {};
        daemon_.answers.insert("team.list", {{"ok", true}, {"teams", QJsonArray{team}}});
        daemon_.answers.insert(
            "team.get", {{"ok", true},
                         {"team", team},
                         {"updates", QJsonArray{QJsonObject{{"id", 1},
                                                            {"at", "2026-11-10T10:00:00.000Z"},
                                                            {"text", "T-1 created"}},
                                                QJsonObject{{"id", 2},
                                                            {"at", "2026-11-10T10:01:00.000Z"},
                                                            {"text", "T-1 assigned"}}}}});
        teams_ = std::make_unique<TeamDirectory>();
        teams_->setTransport(daemon_.transport());
        teams_->setAvailable(true);
    }

  private slots:
    void captureUrl(const QUrl& url) { openedUrls_.append(url); }

    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        isolateTestSettings("TeamPageTest");
        faifo::Style::install(*qApp);
    }

    // ADR 2026-12-29: a team held for its handover says so, with the way back to it.
    void aTeamHeldForItsHandoverOffersToOpenIt() {
        auto data = fixture();
        data.insert("leader_handover", QJsonObject{{"source", "refresh_draft"},
                                                   {"state", "drafted"},
                                                   {"draft_id", "d1"},
                                                   {"revision", 1}});
        start(data);
        TeamPage page(teams_.get(), "7", "/work/shop");
        page.resize(1024, 640);
        page.show();
        QTRY_VERIFY(page.findChild<faifo::Banner*>("teamHandoverHeldBanner"));
        QVERIFY(page.findChild<QAbstractButton*>("teamHandoverHeldOpen"));
        const QString folder = qEnvironmentVariable("FAIFOCODE_TEAM_REFRESH_CAPTURE");
        if (!folder.isEmpty()) {
            ThemeManager theme(*qApp);
            for (const bool dark : {false, true}) {
                theme.setMode(dark ? ThemeManager::Mode::Dark : ThemeManager::Mode::Light);
                faifo::Appearance::instance().setMode(dark ? faifo::Appearance::Mode::Dark
                                                           : faifo::Appearance::Mode::Light);
                QTest::qWait(400);
                QVERIFY(page.grab().save(QDir(folder).filePath(dark ? "held-banner-dark.png"
                                                                    : "held-banner-light.png")));
            }
        }
    }

    void everySectionShowsFromTheTeam() {
        start(fixture());
        TeamPage page(teams_.get(), "7", "/work/shop");
        page.resize(1024, 640);
        page.show();
        QTRY_COMPARE(page.updates().size(), 2);
        QCOMPARE(page.findChild<QLabel*>("teamPageName")->text(), QStringLiteral("Shop"));
        QCOMPARE(page.findChild<faifo::ExpandableText*>("teamPageGoal")->text(),
                 QStringLiteral("Checkout in one page"));
        QCOMPARE(page.findChild<QLabel*>("teamPageRepository")->text(), QStringLiteral("shop"));
        QCOMPARE(page.findChild<QLabel*>("teamPageBranch")->text(), QStringLiteral("team/shop"));
        QCOMPARE(page.findChild<QLabel*>("teamPageMerges")->text(),
                 QStringLiteral("The leader merges tasks"));
        QCOMPARE(page.findChild<QLabel*>("teamPageProgress")->text(),
                 QStringLiteral("1 of 4 tasks done"));
        // ADR 0114, open point 2: the turns used of the team's own budget.
        QCOMPARE(page.findChild<QLabel*>("teamPageTurns")->text(),
                 QStringLiteral("23 of 60 automatic turns used"));
        // Waiting for you: the recommended choice first and marked.
        auto* card = page.findChild<QFrame*>("teamDecision_D-1");
        QVERIFY(card);
        QCOMPARE(card->findChild<QLabel*>("teamDecisionQuestion")->text(), "Use Stripe?");
        const auto choices = card->findChildren<faifo::Choice*>("teamDecisionChoice");
        QCOMPARE(choices.size(), 2);
        QCOMPARE(choices.first()->property("choice").toString(), QStringLiteral("Stripe"));
        QVERIFY(choices.first()->text().contains("Recommended"));
        QCOMPARE(card->findChild<faifo::Badge*>("teamDecisionBlockedTask")->accessibleName(),
                 "Blocks T-2");
        // Tasks and Ready to merge. T-10: the lane flag and lane paths an older daemon still
        // sends are not shown.
        auto* table = page.tasksTable();
        QCOMPARE(table->rowCount(), 4);
        QCOMPARE(table->item(0, 2)->text(), QStringLiteral("1/2"));
        QVERIFY(!table->item(0, 5)->text().contains("Outside its lane"));
        QVERIFY(!page.findChild<QWidget*>("teamMemberPaths"));
        QCOMPARE(table->item(2, 5)->text(), QStringLiteral("Ready to merge"));
        page.setTaskFilter("blocked");
        QCOMPARE(page.tasksTable()->rowCount(), 1);
        QCOMPARE(page.tasksTable()->item(0, 0)->text(), QStringLiteral("T-2"));
        // Members: one row each, what each does; the developer's menu removes it.
        QVERIFY(page.findChild<QWidget*>("teamMember_lead"));
        QVERIFY(page.findChild<QWidget*>("teamMember_dev1")
                    ->findChild<QLabel*>("teamMemberStatus")
                    ->text()
                    .contains("On T-1"));
        QVERIFY(page.findChild<QWidget*>("teamMember_dev1")
                    ->findChild<faifo::Button*>("teamMemberRemove")
                    ->isEnabled());
        QVERIFY(!page.findChild<QWidget*>("teamMember_rev")
                     ->findChild<faifo::Button*>("teamMemberRemove"));
        QSignalSpy opened(&page, &TeamPage::conversationRequested);
        page.findChild<QWidget*>("teamMember_dev2")
            ->findChild<faifo::Button*>("teamMemberOpen")
            ->click();
        QCOMPARE(opened.first().first().toString(), QStringLiteral("dev2"));
        // Updates, newest first.
        const QStringList updates = labels(&page, "teamUpdate");
        QCOMPARE(updates.size(), 2);
        QVERIFY(updates.first().endsWith("T-1 assigned"));
        QVERIFY(!page.findChild<faifo::Banner*>("teamPausedBanner"));
        QVERIFY(!page.findChild<faifo::Banner*>("teamQueueBanner"));
    }

    // What a live team writes: choices that are sentences, long lanes and paths, an update
    // that is a paragraph and one that is a single unbreakable word. Nothing may leave the page.
    void captureDecisionCardAtEachZoom() {
        const QString directory = qEnvironmentVariable("FAIFOCODE_TEAM_DECISION_GRABS");
        if (directory.isEmpty())
            QSKIP("Set FAIFOCODE_TEAM_DECISION_GRABS to capture native Qt evidence.");

        auto& appearance = faifo::Appearance::instance();
        const auto oldMode = appearance.mode();
        const auto oldZoom = appearance.zoom();
        const auto restore = qScopeGuard([&] {
            appearance.setMode(oldMode);
            appearance.setZoom(oldZoom);
        });
        QJsonObject team = fixture();
        QJsonObject decision = team.value("decisions").toArray().first().toObject();
        const QString recommended =
            "Theo nhóm sản phẩm: mỗi nhóm một lệnh, gom mọi món hết tồn trong 15 phút";
        decision.insert("question",
                        "FEATURE-001: Khi bán hàng chế biến mà hết tồn, hệ thống tự mở lệnh "
                        "sản xuất theo cách nào?");
        decision.insert("context", "Nhà bếp cần nhận đủ món mà không phải xử lý nhiều lệnh nhỏ.");
        decision.insert("choices",
                        QJsonArray{recommended, "Theo từng sản phẩm: mỗi món mở một lệnh riêng",
                                   "Không tự mở"});
        decision.insert("recommended", recommended);
        team.insert("decisions", QJsonArray{decision});
        start(team);
        TeamPage page(teams_.get(), "7", "/work/shop");
        page.resize(800, 1000);
        page.show();
        QTRY_COMPARE(page.updates().size(), 2);
        auto* choice = page.findChild<QAbstractButton*>("teamDecisionChoice");
        QVERIFY(choice);
        choice->click();
        for (const auto mode : {faifo::Appearance::Mode::Light, faifo::Appearance::Mode::Dark}) {
            appearance.setMode(mode);
            const QString name = mode == faifo::Appearance::Mode::Light ? "light" : "dark";
            for (const int zoom : InterfaceZoomMetrics::steps()) {
                appearance.setZoom(InterfaceZoomMetrics::factor(zoom));
                QApplication::processEvents();
                auto* column = page.findChild<QWidget*>("teamPageColumn");
                QVERIFY(column);
                auto* heading = column->findChild<QWidget*>("teamWaitingHeading");
                auto* submit = column->findChild<QWidget*>("teamDecisionSubmitAll");
                QVERIFY(heading && submit && submit->isEnabled());
                const int top = heading->mapTo(column, QPoint()).y() - 6;
                const int bottom = submit->mapTo(column, QPoint()).y() + submit->height() + 6;
                const QRect area(0, top, column->width(), bottom - top);
                QVERIFY(column->rect().contains(area));
                QVERIFY(column->grab(area).save(
                    QStringLiteral("%1/%2-%3.png").arg(directory, name).arg(zoom)));
            }
        }
    }

    void longContentStaysInsideThePage() {
#if defined(Q_OS_WIN)
        QSKIP("Text metrics with Windows fonts differ from the layout this test was written for; "
              "check on a real Windows desktop");
#endif
        QJsonObject team = fixture();
        const QString longest =
            "Theo nhóm sản phẩm: mỗi nhóm một lệnh, gom mọi món hết tồn trong 15 phút";
        QJsonObject decision = team.value("decisions").toArray().first().toObject();
        decision.insert("question", "Khi bán hàng chế biến mà hết tồn, hệ thống tự mở lệnh sản "
                                    "xuất theo cách nào để bếp không nhận quá nhiều lệnh nhỏ?");
        decision.insert("context",
                        QString("Lựa chọn này quyết định mô hình dữ liệu. ").repeated(6));
        decision.insert("choices",
                        QJsonArray{"Theo từng sản phẩm: mỗi món hết tồn mở một lệnh riêng", longest,
                                   "Không tự mở"});
        decision.insert("recommended", longest);
        team.insert("decisions", QJsonArray{decision});
        team.insert("name", "Sample release: thuế, nhập hàng loạt, bán tại quầy và báo cáo");
        team.insert(
            "goal",
            QString("Đưa Sample project vào chạy thử với thuế theo người mua. ").repeated(4));
        QJsonArray members = team.value("members").toArray();
        QJsonObject developer = members.at(1).toObject();
        developer.insert("name", "Developer 1 with a conversation title that goes on and on");
        developer.insert("provider", "Claude · Opus 5.5 · a provider label that is long");
        developer.insert("lane", "Thuế, Kế toán & Bán hàng, và mọi thứ quanh hoá đơn");
        developer.insert("paths", QJsonArray{"src/sample/", "src/sample/"});
        members.replace(1, developer);
        team.insert("members", members);
        QJsonArray tasks = team.value("tasks").toArray();
        QJsonObject first = tasks.first().toObject();
        first.insert("title",
                     "Thuế cho tổ chức trong nhập và sửa hàng loạt sản phẩm của catalogue");
        first.insert("lane", developer.value("lane"));
        tasks.replace(0, first);
        team.insert("tasks", tasks);
        start(team);
        daemon_.answers.insert(
            "team.get",
            {{"ok", true},
             {"team", team},
             {"updates",
              QJsonArray{
                  QJsonObject{
                      {"id", 1},
                      {"at", "2026-11-10T10:00:00.000Z"},
                      {"actor", "dev1"},
                      {"task_id", "T-1"},
                      {"text", QString("Đã xong phần nhập tệp, còn sửa hàng loạt. ").repeated(30)}},
                  QJsonObject{{"id", 2},
                              {"at", "2026-11-10T10:01:00.000Z"},
                              {"actor", "daemon"},
                              {"kind", "outside_lane"},
                              {"text", QString("src/sample/").repeated(20)}}}}});
        TeamPage page(teams_.get(), "7", "/work/shop");
        page.show();
        const QString grabs = qEnvironmentVariable("FAIFOCODE_TEAM_PAGE_GRABS");
        for (const int width : {480, 620, 800, 1024, 1440}) {
            page.resize(width, 900);
            QTRY_COMPARE(page.updates().size(), 2);
            QCoreApplication::processEvents();
            QWidget* content = page.scrollArea()->widget();
            QVERIFY2(content->width() <= page.scrollArea()->viewport()->width(),
                     qPrintable(QStringLiteral("page %1: content is %2 wide in %3")
                                    .arg(width)
                                    .arg(content->width())
                                    .arg(page.scrollArea()->viewport()->width())));
            for (QWidget* child : content->findChildren<QWidget*>()) {
                // The table lays its own cells out and elides them.
                if (!child->isVisibleTo(content) || page.tasksTable()->isAncestorOf(child))
                    continue;
                const QRect box(child->mapTo(content, QPoint(0, 0)), child->size());
                QVERIFY2(box.left() >= 0 && box.right() < content->width(),
                         qPrintable(QStringLiteral("page %1: %2 \"%3\" spans %4..%5 of %6")
                                        .arg(width)
                                        .arg(child->metaObject()->className(), child->objectName())
                                        .arg(box.left())
                                        .arg(box.right())
                                        .arg(content->width())));
            }
            // Every column the table shows fits; it has no sideways scroll either.
            const QHeaderView* header = page.tasksTable()->horizontalHeader();
            QVERIFY2(header->length() <= page.tasksTable()->viewport()->width(),
                     qPrintable(QStringLiteral("page %1: task columns need %2 of %3")
                                    .arg(width)
                                    .arg(header->length())
                                    .arg(page.tasksTable()->viewport()->width())));
            QCOMPARE(header->isSectionHidden(4), width < 1024); // the lane goes first
            if (!grabs.isEmpty()) {
                content->resize(content->width(), content->sizeHint().height());
                QVERIFY(content->grab().save(
                    QStringLiteral("%1/team-page-%2.png").arg(grabs).arg(width)));
            }
        }
        // Sentences are rows, the recommended one first; each still answers the decision.
        auto* card = page.findChild<QFrame*>("teamDecision_D-1");
        const auto rows = card->findChildren<faifo::Choice*>("teamDecisionChoice");
        QCOMPARE(rows.size(), 3);
        QCOMPARE(rows.first()->property("choice").toString(), longest);
        QVERIFY(rows.first()->accessibleName().endsWith("recommended"));
        QCOMPARE(rows.first()->kind(), faifo::ToggleKind::Radio);
        QCOMPARE(rows.first()->text(), "Theo nhóm sản phẩm · Recommended");
        QCOMPARE(rows.first()->description(),
                 "mỗi nhóm một lệnh, gom mọi món hết tồn trong 15 phút");
        // A paragraph shows three lines and the rest on request.
        auto* more = page.findChildren<faifo::Button*>("teamUpdateMore").last();
        auto* text = more->parentWidget()->findChild<team_page::Text*>("teamUpdate");
        QVERIFY(text->truncated() && more->isVisible());
        const int folded = text->height();
        more->click();
        QTRY_VERIFY(text->height() > folded);
        QVERIFY(!text->truncated() && more->isVisible());
        QCOMPARE(more->text(), QStringLiteral("Show less"));
        rows.at(1)->click();
        QCOMPARE(daemon_.count("team.decisions.answer_batch"), 0);
        page.findChild<faifo::Button*>("teamDecisionSubmitAll")->click();
        QCOMPARE(daemon_.last("team.decisions.answer_batch")
                     .value("answers")
                     .toArray()
                     .first()
                     .toObject()
                     .value("answer")
                     .toString(),
                 QStringLiteral("Theo từng sản phẩm: mỗi món hết tồn mở một lệnh riêng"));
    }

    void quiescedTeamShowsWhyItIsIdle() {
        QJsonObject data = fixture(1, 1, false, false);
        data.insert("quiesced", true);
        data.insert("quiesced_reason", "waiting_for_external_event");
        start(data);
        TeamPage page(teams_.get(), "7", "/work/shop");
        auto* banner = page.findChild<faifo::Banner*>("teamQuiescedBanner");
        QVERIFY(banner);
        QVERIFY(banner->message().contains("external event"));
    }

    void opensAndSavesTheSharedMarkdownPlan() {
        QJsonObject data = fixture();
        data.insert("planning_document_mode", true);
        start(data);
        daemon_.answers.insert("team.plan.get",
                               {{"ok", true}, {"revision", 3}, {"markdown", "# Next work"}});
        daemon_.answers.insert("team.plan.save",
                               {{"ok", true}, {"revision", 4}, {"markdown", "# Revised plan"}});
        TeamPage page(teams_.get(), "7", "/work/shop");
        page.resize(720, 640);
        page.show();
        auto* open = page.findChild<QAbstractButton*>("teamPlanDocumentOpen");
        QVERIFY(open);
        QVERIFY(!page.findChild<QAbstractButton*>("teamPlanningLockScope"));
        open->click();
        QTRY_VERIFY(page.findChild<QTextEdit*>("teamPlanMarkdown"));
        auto* markdown = page.findChild<QTextEdit*>("teamPlanMarkdown");
        QCOMPARE(markdown->toPlainText(), QString("# Next work"));
        markdown->setPlainText("# Revised plan");
        page.findChild<QAbstractButton*>("teamPlanSave")->click();
        QCOMPARE(daemon_.last("team.plan.save").value("expected_revision"), QJsonValue(3));
        QCOMPARE(daemon_.last("team.plan.save").value("markdown"), QJsonValue("# Revised plan"));
    }

    // Planning by pull request: the owner opens planning, follows the leader's plan PR, and the
    // earlier Markdown plan stays readable only.
    void planningByPullRequestOpensAndShowsThePlan() {
        QJsonObject data = fixture();
        data.insert("planning_document_mode", true);
        data.insert("plan_revision", 2);
        data.insert("plan_pull_request",
                    QJsonObject{{"number", 1}, {"branch", "team/7/plan-1"}, {"url", ""}});
        start(data);
        teams_->setPlanPullRequestSupported(true);
        daemon_.answers.insert("team.plan.get",
                               {{"ok", true}, {"revision", 2}, {"markdown", "# Old plan"}});
        {
            TeamPage page(teams_.get(), "7", "/work/shop");
            auto* entry = page.findChild<faifo::Banner*>("teamPlanningEntry");
            QVERIFY(entry);
            QVERIFY(entry->message().contains("team/shop"));
            QCOMPARE(entry->action()->objectName(), QStringLiteral("teamPlanningStart"));
            entry->action()->click();
            QCOMPARE(daemon_.last("team.update").value("planning").toBool(), true);
            QVERIFY(!page.findChild<QAbstractButton*>("teamPlanPullRequestOpen"));
            page.findChild<QAbstractButton*>("teamPlanDocumentOpen")->click();
            QTRY_VERIFY(page.findChild<QTextEdit*>("teamPlanMarkdown"));
            QVERIFY(page.findChild<QTextEdit*>("teamPlanMarkdown")->isReadOnly());
            QVERIFY(!page.findChild<QAbstractButton*>("teamPlanSave"));
        }

        const QString url = "https://github.com/acme/shop/pull/41";
        data.insert("planning", true);
        data.insert("plan_pull_request",
                    QJsonObject{{"number", 1}, {"branch", "team/7/plan-1"}, {"url", ""}});
        start(data);
        teams_->setPlanPullRequestSupported(true);
        {
            TeamPage page(teams_.get(), "7", "/work/shop");
            auto* banner = page.findChild<faifo::Banner*>("teamPlanningBanner");
            QVERIFY(banner);
            QVERIFY(banner->message().contains("team/7/plan-1"));
            QVERIFY(!page.findChild<faifo::Banner*>("teamPlanningEntry"));
        }
        data.insert("plan_pull_request",
                    QJsonObject{{"number", 1}, {"branch", "team/7/plan-1"}, {"url", url}});
        start(data);
        teams_->setPlanPullRequestSupported(true);
        openedUrls_.clear();
        QDesktopServices::setUrlHandler("https", this, "captureUrl");
        const auto restore = qScopeGuard([] { QDesktopServices::unsetUrlHandler("https"); });
        TeamPage page(teams_.get(), "7", "/work/shop");
        auto* banner = page.findChild<faifo::Banner*>("teamPlanningBanner");
        QVERIFY(banner->message().contains("merge it into team/shop"));
        page.findChild<QAbstractButton*>("teamPlanPullRequestOpen")->click();
        QCOMPARE(openedUrls_, QList<QUrl>{QUrl(url)});
        banner->action()->click();
        QCOMPARE(daemon_.count("team.update"), 0);
        auto* confirm = page.findChild<QAbstractButton*>("teamPlanningEndConfirm");
        QVERIFY(confirm);
        confirm->click();
        QCOMPARE(daemon_.last("team.update").value("planning").toBool(true), false);
    }

    void pullRequestPlanningCanCancelEndAndPreviewDocumentsBeforeSwitching() {
        auto data = fixture();
        data.insert("planning_document_mode", true);
        data.insert("planning_repository_switch", true);
        data.insert("planning", true);
        data.insert("plan_pull_request", QJsonObject{{"number", 1}, {"branch", "team/7/plan-1"}});
        start(data);
        teams_->setPlanPullRequestSupported(true);
        TeamPage page(teams_.get(), "7", "/work/shop");
        const auto captures = qEnvironmentVariable("FAIFOCODE_PLANNING_SWITCH_CAPTURE_DIR");
        const auto capture = [&](QWidget* widget, const QString& stage) {
            if (captures.isEmpty())
                return;
            QVERIFY(widget);
            QVERIFY(QDir().mkpath(captures));
            auto& appearance = faifo::Appearance::instance();
            const auto mode = appearance.mode();
            const auto zoom = appearance.zoom();
            const auto restore = qScopeGuard([&] {
                appearance.setMode(mode);
                appearance.setZoom(zoom);
            });
            for (bool dark : {false, true}) {
                appearance.setMode(dark ? faifo::Appearance::Mode::Dark
                                        : faifo::Appearance::Mode::Light);
                appearance.setZoom(dark ? 1.25 : 1.0);
                page.resize(dark ? 680 : 1040, 900);
                QCoreApplication::processEvents();
                const auto file =
                    QDir(captures).filePath(stage + (dark ? "-dark.png" : "-light.png"));
                QVERIFY(widget->grab().save(file));
            }
        };
        if (!captures.isEmpty()) {
            page.resize(1040, 900);
            page.show();
        }
        page.findChild<QAbstractButton*>("teamPlanningEnd")->click();
        auto* confirmation = page.findChild<QWidget*>("teamPlanningEndConfirmation");
        QVERIFY(confirmation);
        capture(confirmation, "end-planning");
        QTest::keyClick(confirmation, Qt::Key_Escape);
        QCOMPARE(daemon_.count("team.update"), 0);

        page.findChild<QAbstractButton*>("teamPlanningChangeRepository")->click();
        auto* paths = page.findChild<QTextEdit*>("teamPlanningDocuments");
        QVERIFY(paths);
        auto* path = page.findChild<QLineEdit*>("teamRepositoryPath");
        QVERIFY(path);
        path->setText("/work/destination");
        paths->setPlainText("docs/plan.md");
        capture(page.findChild<QWidget*>("teamRepositoryDialog"), "change-repository");
        daemon_.answers.insert(
            "team.planning.repository.preview",
            {{"ok", true},
             {"preview_id", "shown-to-owner"},
             {"repository", "/work/destination"},
             {"integration_branch", "integration"},
             {"documents",
              QJsonArray{QJsonObject{{"path", "docs/plan.md"}, {"text", "# Selected draft"}}}}});
        page.findChild<QAbstractButton*>("teamRepositorySave")->click();
        QCOMPARE(daemon_.count("team.update"), 0);
        QCOMPARE(daemon_.last("team.planning.repository.preview").value("documents").toArray(),
                 QJsonArray{"docs/plan.md"});
        auto* preview = page.findChild<QTextEdit*>("teamPlanningDocumentContents");
        QVERIFY(preview);
        QVERIFY(preview->isReadOnly());
        QVERIFY(preview->toPlainText().contains("# Selected draft"));
        capture(page.findChild<QWidget*>("teamPlanningDocumentsPreview"), "preview-documents");
        page.findChild<QAbstractButton*>("teamPlanningDocumentsConfirm")->click();
        const auto update = daemon_.last("team.update");
        QCOMPARE(update.value("planning_switch"), QJsonValue(true));
        QCOMPARE(update.value("preview_id").toString(), QStringLiteral("shown-to-owner"));
        QCOMPARE(update.value("expected_revision"), data.value("revision"));
    }

    // Legacy owner and client compatibility.
    void newPlanningUsesTheSavedWorkflowOnlyOnSubmit_data() {
        QTest::addColumn<bool>("v2");
        QTest::addColumn<bool>("specDriven");
        QTest::newRow("legacy spec-driven") << false << true;
        QTest::newRow("V2 spec-driven") << true << true;
        QTest::newRow("V2 standard") << true << false;
    }

    void newPlanningUsesTheSavedWorkflowOnlyOnSubmit() {
        QFETCH(bool, v2);
        QFETCH(bool, specDriven);
        auto data = fixture();
        data.insert("planning_document_mode", true);
        data.insert("planning_workflow_preference", "spec_driven");
        start(data);
        teams_->setPlanPullRequestSupported(true);
        teams_->setPlanningSddSupported(true);
        teams_->setPlanningSddV2Supported(v2);
        TeamPage page(teams_.get(), "7", "/work/shop");
        page.show();
        const auto open = [&page] {
            page.findChild<QAbstractButton*>("teamPlanningStart")->click();
            return page.findChild<faifo::Dialog*>("teamPlanningWorkflowDialog");
        };
        QPointer<faifo::Dialog> dialog(open());
        QVERIFY(dialog);
        auto* cards = dialog->findChild<team_planning::WorkflowCards*>("teamPlanningWorkflow");
        QVERIFY(cards);
        QCOMPARE(cards->workflow(), "spec_driven");
        // The two cards are one radio group: the arrows move the choice.
        auto* chosen = cards->findChild<faifo::Choice*>("teamPlanningWorkflowSpecDriven");
        page.activateWindow();
        chosen->setFocus();
        QTRY_VERIFY(chosen->hasFocus());
        QTest::keyClick(chosen, Qt::Key_Up);
        QCOMPARE(cards->workflow(), "standard");
        QTest::keyClick(dialog, Qt::Key_Escape);
        QTRY_VERIFY(!dialog);
        QCOMPARE(daemon_.count("team.update"), 0);
        dialog = open();
        QVERIFY(dialog);
        cards = dialog->findChild<team_planning::WorkflowCards*>("teamPlanningWorkflow");
        QCOMPARE(cards->workflow(), "spec_driven");
        QCOMPARE(cards->findChildren<faifo::Choice*>().size(), 2);
        cards->setWorkflow(specDriven ? "spec_driven" : "standard");
        dialog->findChild<QAbstractButton*>("teamPlanningWorkflowSubmit")->click();
        const auto payload = daemon_.last("team.update");
        QCOMPARE(payload.value("planning_workflow"),
                 QJsonValue(specDriven ? "spec_driven" : "standard"));
        if (v2 && specDriven)
            QCOMPARE(payload.value("planning_sdd_version"), QJsonValue(2));
        else
            QVERIFY(!payload.contains("planning_sdd_version"));
    }

    void specDrivenProgressUsesOwnerReadAndReflows_data() {
        QTest::addColumn<bool>("v2");
        QTest::newRow("V1") << false;
        QTest::newRow("V2") << true;
    }

    void specDrivenProgressUsesOwnerReadAndReflows() {
        QFETCH(bool, v2);
        const auto directory = qEnvironmentVariable("FAIFOCODE_PLANNING_GRABS");
        auto& appearance = faifo::Appearance::instance();
        ThemeManager theme(*qApp);
        const auto oldMode = theme.mode();
        const auto oldZoom = appearance.zoom();
        const auto restore = qScopeGuard([&] {
            theme.setMode(oldMode);
            appearance.setZoom(oldZoom);
        });
        auto data = fixture(7, 1, false, false);
        data.insert("planning_document_mode", true);
        data.insert("planning", true);
        data.insert("plan_pull_request", QJsonObject{{"number", 3}, {"branch", "team/7/plan-3"}});
        QJsonObject summary{{"revision", 4}, {"state", "invalid"}};
        if (v2)
            summary.insert("planning_sdd_version", 2);
        data.insert("plan_sdd", summary);
        start(data);
        teams_->setPlanPullRequestSupported(true);
        teams_->setPlanningSddSupported(true);
        QJsonObject diagnostic{
            {"path", (v2 ? "specs/" : "openspec/changes/") + QString(150, 'x') + "/spec.md"},
            {"line", 12},
            {v2 ? "remedy" : "message", "Thiếu một kịch bản."}};
        if (v2)
            diagnostic.insert("id", "AS-002");
        const QJsonObject validation{
            {v2 ? "specify" : "proposal", QJsonObject{{"presence", "missing"}}},
            {"tasks", QJsonObject{{"presence", "present"}, {"blocked", true}}},
            {"diagnostics", QJsonArray{diagnostic}}};
        QJsonObject record{{"number", 3},
                           {"revision", 4},
                           {"state", "invalid"},
                           {"validation", validation},
                           {"merge_problem", "wrong_head"},
                           {"archive", QJsonObject{{"state", "conflict"}}}};
        if (v2) {
            record.insert("planning_sdd_version", 2);
            record.insert("feature_id", "001-team-spec-kit");
            record.insert("convergence", QJsonObject{{"state", "pending"}});
        }
        daemon_.answers.insert("team.planning.sdd.get", {{"ok", true}, {"sdd", record}});
        TeamPage page(teams_.get(), "7", "/work/shop");
        page.show();
        const auto request = daemon_.last("team.planning.sdd.get");
        QCOMPARE(request.value("number"), QJsonValue(3));
        QCOMPARE(request.value("expected_revision"), QJsonValue(4));
        if (v2) {
            QCOMPARE(request.value("planning_sdd_version"), QJsonValue(2));
            QCOMPARE(page.findChild<QLabel*>("teamSddSpecify")->text(),
                     QString("Specify: Missing"));
            QCOMPARE(page.findChild<QLabel*>("teamSddRevision")->text(),
                     QString("Round 3 · Revision 4"));
            QVERIFY(page.findChild<QLabel*>("teamSddDiagnostic")->text().contains("AS-002"));
            QCOMPARE(page.findChild<QLabel*>("teamSddDispatch")->text(),
                     QString("Dispatch: Awaiting approval"));
            QCOMPARE(page.findChild<QLabel*>("teamSddConvergence")->text(),
                     QString("Convergence: Pending"));
            QVERIFY(!page.findChild<QLabel*>("teamSddArchive"));
        } else {
            QVERIFY(!request.contains("planning_sdd_version"));
            QCOMPARE(page.findChild<QLabel*>("teamSddProposal")->text(),
                     QString("Proposal: Missing"));
            QCOMPARE(page.findChild<QLabel*>("teamSddArchive")->text(),
                     QString("Archive: Conflict"));
        }
        QCOMPARE(page.findChild<QLabel*>("teamSddTasks")->text(),
                 QString("Tasks document: Blocked"));
        QVERIFY(
            page.findChild<QLabel*>("teamSddDiagnostic")->text().contains("Thiếu một kịch bản."));
        QVERIFY(page.findChild<QLabel*>("teamSddDiagnostic")->text().contains(":12"));
        const auto approval = page.findChild<QLabel*>("teamSddApproval")->text();
        QVERIFY(approval.contains("The merged commit is not the checked revision."));
        QVERIFY(!approval.contains("wrong_head"));
        for (const auto mode :
             {ThemeManager::Mode::Light, ThemeManager::Mode::Dark, ThemeManager::Mode::System}) {
            theme.setMode(mode);
            for (const int zoom : InterfaceZoomMetrics::steps()) {
                appearance.setZoom(InterfaceZoomMetrics::factor(zoom));
                for (const int width : {380, 1050}) {
                    page.resize(team_page::px(width), team_page::px(940));
                    auto* panel = page.findChild<QWidget*>("teamSddProgress");
                    auto* diagnostic = panel->findChild<team_page::Text*>("teamSddDiagnostic");
                    QTRY_VERIFY(diagnostic->width() > 0 &&
                                diagnostic->height() >=
                                    diagnostic->heightForWidth(diagnostic->width()));
                    QVERIFY(panel->rect().contains(diagnostic->geometry()));
                    if (!directory.isEmpty())
                        QVERIFY(panel->grab().save(QString("%1/sdd-v%2-%3-%4-%5.png")
                                                       .arg(directory)
                                                       .arg(v2 ? 2 : 1)
                                                       .arg(int(mode))
                                                       .arg(zoom)
                                                       .arg(width)));
                }
            }
        }
    }

    void specKitHistoryIgnoresAnEarlierRead() {
        auto data = fixture();
        data.insert("planning_document_mode", true);
        data.insert("plan_pull_request", QJsonObject{{"number", 3}});
        start(data);
        teams_->setPlanPullRequestSupported(true);
        teams_->setPlanningSddSupported(true);
        teams_->setPlanningSddV2Supported(true);
        TeamPage page(teams_.get(), "7", "/work/shop");
        page.show();
        page.findChild<QAbstractButton*>("teamSddHistoryOpen")->click();
        auto* dialog = page.window()->findChild<faifo::Dialog*>("teamSddHistoryDialog");
        QVERIFY(dialog);
        auto* round = dialog->findChild<faifo::TextField*>("teamSddHistoryRound");
        auto* revision = dialog->findChild<faifo::TextField*>("teamSddHistoryRevision");
        auto* read = dialog->findChild<QAbstractButton*>("teamSddHistoryRead");
        QVERIFY(round && revision && read);
        QCOMPARE(round->text(), QString("3"));
        daemon_.hold = true;
        auto respondWith = [&](int number, int check) {
            daemon_.answers.insert("team.planning.sdd.get",
                                   {{"ok", true},
                                    {"sdd", QJsonObject{{"planning_sdd_version", 2},
                                                        {"number", number},
                                                        {"revision", check},
                                                        {"state", "invalid"}}}});
        };
        round->setText("1");
        revision->setText("2");
        respondWith(1, 2);
        read->click();
        QCOMPARE(daemon_.last("team.planning.sdd.get").value("expected_revision"), QJsonValue(2));
        round->setText("2");
        revision->clear();
        respondWith(2, 5);
        read->click();
        const auto request = daemon_.last("team.planning.sdd.get");
        QCOMPARE(request.value("number"), QJsonValue(2));
        QCOMPARE(request.value("planning_sdd_version"), QJsonValue(2));
        QVERIFY(!request.contains("expected_revision"));
        QCOMPARE(daemon_.late.size(), 2);
        daemon_.late.takeLast()();
        daemon_.late.takeFirst()();
        QCOMPARE(dialog->findChildren<QLabel*>("teamSddRevision").size(), 1);
        QCOMPARE(dialog->findChild<QLabel*>("teamSddRevision")->text(),
                 QString("Round 2 · Revision 5"));
        QVERIFY(
            !page.findChild<QLabel*>("teamPlanningRoundWorkflow")->text().contains("Spec-driven"));
    }

    void specKitHistoryScrollsLongDiagnostics() {
        auto data = fixture();
        data.insert("planning_document_mode", true);
        data.insert("plan_pull_request", QJsonObject{{"number", 3}});
        start(data);
        teams_->setPlanPullRequestSupported(true);
        teams_->setPlanningSddSupported(true);
        teams_->setPlanningSddV2Supported(true);
        QJsonArray diagnostics;
        for (int line = 1; line <= 24; ++line)
            diagnostics.append(QJsonObject{
                {"path", "specs/001-team-spec-kit/contracts/profile.md"},
                {"line", line},
                {"id", "AS-002"},
                {"remedy", "Supply the missing scenario and describe its expected result."}});
        const QJsonObject record{{"planning_sdd_version", 2},
                                 {"number", 3},
                                 {"revision", 4},
                                 {"state", "invalid"},
                                 {"validation", QJsonObject{{"diagnostics", diagnostics}}}};
        daemon_.answers.insert("team.planning.sdd.get", {{"ok", true}, {"sdd", record}});
        TeamPage page(teams_.get(), "7", "/work/shop");
        page.resize(1050, 720);
        page.show();
        auto* open = page.findChild<QAbstractButton*>("teamSddHistoryOpen");
        QVERIFY(open);
        open->click();
        auto* dialog = page.findChild<faifo::Dialog*>("teamSddHistoryDialog");
        QVERIFY(dialog);
        auto* read = dialog->findChild<QAbstractButton*>("teamSddHistoryRead");
        QVERIFY(read);
        read->click();
        auto* scroll = dialog->findChild<QScrollArea*>("teamDialogScroll");
        QVERIFY(scroll);
        const auto labels = scroll->findChildren<team_page::Text*>("teamSddDiagnostic");
        QCOMPARE(labels.size(), diagnostics.size());
        const auto directory = qEnvironmentVariable("FAIFOCODE_PLANNING_GRABS");
        auto& appearance = faifo::Appearance::instance();
        ThemeManager theme(*qApp);
        const auto oldMode = theme.mode();
        const auto oldZoom = appearance.zoom();
        const auto restore = qScopeGuard([&] {
            theme.setMode(oldMode);
            appearance.setZoom(oldZoom);
        });
        for (const auto mode :
             {ThemeManager::Mode::Light, ThemeManager::Mode::Dark, ThemeManager::Mode::System}) {
            theme.setMode(mode);
            for (const int zoom : InterfaceZoomMetrics::steps()) {
                appearance.setZoom(InterfaceZoomMetrics::factor(zoom));
                for (const int width : {380, 1050}) {
                    page.resize(team_page::px(width), 720);
                    QTRY_VERIFY(scroll->viewport()->height() >= team_page::px(220));
                    QTRY_VERIFY(scroll->verticalScrollBar()->maximum() > 0);
                    for (auto* label : labels) {
                        QTRY_VERIFY(label->width() > 0 &&
                                    label->height() >= label->heightForWidth(label->width()));
                    }
                    auto* last = labels.constLast();
                    QCOMPARE(last->text(), QString("specs/001-team-spec-kit/contracts/profile.md:"
                                                   "24 · AS-002 · Supply the missing scenario "
                                                   "and describe its expected result."));
                    scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
                    QTRY_VERIFY(scroll->viewport()->rect().contains(
                        QRect(last->mapTo(scroll->viewport(), QPoint{}), last->size())));
                    const auto* footer = read->parentWidget();
                    const auto* viewport = scroll->viewport();
                    QTRY_VERIFY(viewport->mapTo(dialog, QPoint(0, viewport->height())).y() <=
                                footer->mapTo(dialog, QPoint{}).y());
                    QVERIFY(dialog->rect().contains(
                        QRect(read->mapTo(dialog, QPoint{}), read->size())));
                    if (!directory.isEmpty())
                        QVERIFY(dialog->grab().save(QString("%1/sdd-history-%2-%3-%4.png")
                                                        .arg(directory)
                                                        .arg(int(mode))
                                                        .arg(zoom)
                                                        .arg(width)));
                }
            }
        }
    }

    void specKitDeliveryEvidence_data() {
        QTest::addColumn<QString>("scenario");
        for (const auto* scenario : {"approval-only", "verified", "stale", "gap", "incomplete"})
            QTest::newRow(scenario) << QString::fromLatin1(scenario);
    }

    void specKitDeliveryEvidence() {
        QFETCH(QString, scenario);
        auto data = fixture();
        data.insert("planning_document_mode", true);
        data.insert("plan_pull_request", QJsonObject{{"number", 3}});
        data.insert("plan_sdd", QJsonObject{{"planning_sdd_version", 2}, {"revision", 4}});
        start(data);
        teams_->setPlanPullRequestSupported(true);
        teams_->setPlanningSddSupported(true);
        const QString merge(40, 'a');
        QJsonObject record{{"planning_sdd_version", 2},
                           {"number", 3},
                           {"revision", 4},
                           {"state", "approved"},
                           {"pull_request", "https://github.com/acme/shop/pull/42"},
                           {"merge_commit", merge},
                           {"convergence", QJsonObject{{"state", "verified"}}}};
        if (scenario != "approval-only") {
            auto binding =
                QJsonObject{{"planning_merge", merge}, {"revision", scenario == "stale" ? 3 : 4}};
            auto handoff = binding;
            handoff.insert("state", "dispatched");
            handoff.insert("tasks", QJsonObject{{"ui", "T-2"}});
            record.insert("handoff", handoff);
            binding.insert("state", scenario == "gap" ? "gaps" : "verified");
            if (scenario == "gap")
                binding.insert("gaps", QJsonArray{QJsonObject{
                                           {"deliverable", "ui"},
                                           {"source_ids", QJsonArray{"T005", "FR-002/AS-002"}},
                                           {"reason", "criteria_unmet"}}});
            else if (scenario != "incomplete")
                binding.insert(
                    "evidence",
                    QJsonArray{QJsonObject{{"deliverable", "ui"},
                                           {"task_id", "T-2"},
                                           {"pull_request", "https://github.com/acme/shop/pull/43"},
                                           {"accepted_head", QString(40, 'b')},
                                           {"merge_commit", QString(40, 'c')},
                                           {"source_ids", QJsonArray{"FR-002/AS-002"}}}});
            record.insert("convergence", binding);
        }
        daemon_.answers.insert("team.planning.sdd.get", {{"ok", true}, {"sdd", record}});
        TeamPage page(teams_.get(), "7", "/work/shop");
        page.show();
        QCOMPARE(labels(&page, "teamSddApproval"),
                 QStringList{"Planning approval: Verified merge " + merge});
        const bool dispatched = scenario != "approval-only" && scenario != "stale";
        QCOMPARE(labels(&page, "teamSddDispatch"),
                 QStringList{dispatched ? "Dispatch: Dispatched"
                                        : "Dispatch: Awaiting handoff evidence"});
        QCOMPARE(labels(&page, "teamSddConvergence"),
                 QStringList{scenario == "verified" ? "Convergence: Verified"
                             : scenario == "gap"    ? "Convergence: Gaps"
                                                    : "Convergence: Pending"});
        const auto gaps = labels(&page, "teamSddConvergenceGap");
        QCOMPARE(gaps.size(), scenario == "gap" ? 1 : 0);
        if (!gaps.isEmpty())
            QVERIFY(gaps.first().contains("FR-002/AS-002"));
        QCOMPARE(labels(&page, "teamSddConvergenceEvidence").size(),
                 scenario == "verified" ? 1 : 0);
    }

    void specDrivenReadKeepsArchiveEvidenceAndRevisionSeparate() {
        auto data = fixture();
        data.insert("planning_document_mode", true);
        data.insert("plan_pull_request", QJsonObject{{"number", 3}});
        data.insert("plan_sdd", QJsonObject{{"revision", 4}, {"state", "archived"}});
        start(data);
        teams_->setPlanPullRequestSupported(true);
        const QString planningMerge(40, 'a');
        const QString archiveMerge(40, 'b');
        QJsonObject archive{{"state", "archived"},
                            {"task_id", "T-7"},
                            {"pull_request", "https://github.com/acme/shop/pull/42"},
                            {"merge_commit", archiveMerge},
                            {"path", "openspec/changes/archive/task-filter"}};
        QJsonObject record{{"number", 3},
                           {"revision", 4},
                           {"state", "archived"},
                           {"merge_commit", planningMerge},
                           {"archive", archive}};
        const auto answer = [&](const QJsonObject& value) {
            daemon_.answers.insert("team.planning.sdd.get", {{"ok", true}, {"sdd", value}});
        };
        const auto lacksArchiveDetails = [](const TeamPage& page) {
            return !page.findChild<QWidget*>("teamSddArchiveTask") &&
                   !page.findChild<QWidget*>("teamSddArchivePath") &&
                   !page.findChild<QWidget*>("teamSddArchivePR");
        };
        answer(record);
        {
            TeamPage page(teams_.get(), "7", "/work/shop");
            QCOMPARE(daemon_.count("team.planning.sdd.get"), 0);
            QVERIFY(!page.findChild<QWidget*>("teamSddProgress"));
        }
        teams_->setPlanningSddSupported(true);
        for (const QString state : {"pending", "archived"}) {
            archive.insert("state", state);
            record.insert("archive", archive);
            answer(record);
            TeamPage page(teams_.get(), "7", "/work/shop");
            auto* approval = page.findChild<QLabel*>("teamSddApproval");
            auto* progress = page.findChild<QLabel*>("teamSddArchive");
            QVERIFY(approval);
            QVERIFY(progress);
            QVERIFY(approval->text().contains(planningMerge));
            if (state == "archived") {
                QVERIFY(progress->text().contains(archiveMerge));
                QVERIFY(page.findChild<QWidget*>("teamSddArchiveTask"));
                QVERIFY(page.findChild<QWidget*>("teamSddArchivePath"));
                QVERIFY(page.findChild<QWidget*>("teamSddArchivePR"));
            } else {
                QCOMPARE(progress->text(), QString("Archive: Pending"));
                QVERIFY(lacksArchiveDetails(page));
            }
        }
        record.insert("state", "approved");
        answer(record);
        {
            TeamPage page(teams_.get(), "7", "/work/shop");
            QCOMPARE(page.findChild<QLabel*>("teamSddArchive")->text(),
                     QString("Archive: No archive record"));
            QVERIFY(lacksArchiveDetails(page));
        }
        record.insert("state", "archived");
        for (const auto& replacement :
             {QJsonObject{{"path", "/private/path"}}, QJsonObject{{"path", "../outside"}},
              QJsonObject{{"path", "C:/outside"}},
              QJsonObject{{"merge_commit", archiveMerge + '\n'}}, QJsonObject{{"task_id", ""}}}) {
            auto invalidArchive = archive;
            for (auto it = replacement.begin(); it != replacement.end(); ++it)
                invalidArchive.insert(it.key(), it.value());
            auto invalid = record;
            invalid.insert("archive", invalidArchive);
            answer(invalid);
            TeamPage page(teams_.get(), "7", "/work/shop");
            QCOMPARE(page.findChild<QLabel*>("teamSddArchive")->text(),
                     QString("Archive: No archive record"));
            QVERIFY(lacksArchiveDetails(page));
        }
        for (const QString key : {"number", "revision"}) {
            auto stale = record;
            stale.insert(key, 2);
            answer(stale);
            TeamPage page(teams_.get(), "7", "/work/shop");
            QVERIFY(!page.findChild<QLabel*>("teamSddArchive"));
            QVERIFY(page.findChild<QLabel*>("teamSddReadStatus")->text().contains("unavailable"));
        }

        data.insert("plan_sdd", QJsonObject{{"state", "archived"}});
        start(data);
        teams_->setPlanPullRequestSupported(true);
        teams_->setPlanningSddSupported(true);
        TeamPage page(teams_.get(), "7", "/work/shop");
        QCOMPARE(daemon_.count("team.planning.sdd.get"), 0);
        QVERIFY(page.findChild<QLabel*>("teamSddReadStatus")->text().contains("unavailable"));
    }

    void planningBannerEndsPlanning() {
        QJsonObject data = fixture(1, 1, false, false);
        data.insert("planning", true);
        start(data);
        TeamPage page(teams_.get(), "7", "/work/shop");
        auto* banner = page.findChild<faifo::Banner*>("teamPlanningBanner");
        QVERIFY(banner);
        QCOMPARE(banner->action()->objectName(), QStringLiteral("teamPlanningEnd"));
        banner->action()->click();
        QCOMPARE(daemon_.last("team.update").value("planning").toBool(true), false);
        start(fixture(1, 1, false, false));
        TeamPage planned(teams_.get(), "7", "/work/shop");
        QVERIFY(!planned.findChild<faifo::Banner*>("teamPlanningBanner"));
    }

    void reopeningPlanningUsesDaemonRevisionAndDoesNotSendTwice() {
        const auto data = fixture(7, 1, false, false);
        start(data);
        TeamPage page(teams_.get(), "7", "/work/shop");
        QVERIFY(!page.findChild<QAbstractButton*>("teamPlanningStart"));
        teams_->setPlanningSupported(true);
        auto* button = page.findChild<QAbstractButton*>("teamPlanningStart");
        QVERIFY(button);
        QCoreApplication::processEvents();
        daemon_.hold = true;
        daemon_.answers.insert("team.planning.start",
                               {{"ok", false}, {"error_message", "Refresh and retry."}});
        button->click();
        button->click();
        QCOMPARE(daemon_.count("team.planning.start"), 1);
        const auto command = daemon_.last("team.planning.start");
        QCOMPARE(command.value("team_id").toString(), "7");
        QCOMPARE(command.value("expected_team_revision").toInt(), 7);
        QVERIFY(!command.value("request_id").toString().isEmpty());
        QVERIFY(!command.contains("actor"));
        daemon_.hold = false;
        daemon_.late.takeFirst()();
        QVERIFY(button->isEnabled());
        QCOMPARE(page.findChild<QLabel*>("teamPlanningStartStatus")->text(), "Refresh and retry.");
        auto managed = data;
        managed.insert("revision", 8);
        managed.insert("planning", true);
        managed.insert("planning_round", QJsonObject{{"id", "round"}, {"state", "empty"}});
        daemon_.answers.insert("team.planning.start", {{"ok", true}, {"team", managed}});
        button->click();
        QCOMPARE(daemon_.last("team.planning.start"), command);
        QTRY_VERIFY(!page.findChild<QAbstractButton*>("teamPlanningStart"));
        QVERIFY(!page.findChild<QAbstractButton*>("teamPlanningEnd"));
    }

    void mergedPlanningShowsHandoffAndMissingOwnerImpact() {
        auto data = fixture(7, 1, false, false);
        QJsonObject round{{"id", "round"},
                          {"number", 1},
                          {"state", "merged"},
                          {"revision", 10},
                          {"impact_options", QJsonArray{"T-1", "T-2"}}};
        data.insert("last_merged_plan", round);
        data.insert("planning_handoff", "preparing");
        start(data);
        teams_->setPlanningSupported(true);
        TeamPage page(teams_.get(), "7", "/work/shop");
        auto* progress = page.findChild<faifo::Banner*>("teamPlanningProgress");
        QVERIFY(progress);
        QVERIFY(progress->title().contains("Preparing the leader"));
        auto* apply = page.findChild<QAbstractButton*>("teamPlanningApply_T-1");
        QVERIFY(apply);
        QVERIFY(page.findChild<QAbstractButton*>("teamPlanningKeep_T-2"));
        apply->click();
        const auto request = daemon_.last("team.planning.impact");
        QCOMPARE(request.value("expected_revision").toInt(), 10);
        QCOMPARE(request.value("task_id").toString(), "T-1");
        QCOMPARE(request.value("decision").toString(), "apply");

        data.insert("planning_handoff", "notified");
        daemon_.answers["team.get"].insert("team", data);
        QTRY_COMPARE(page.findChild<faifo::Banner*>("teamPlanningProgress")->title(),
                     QStringLiteral("Plan merged. Leader notified."));
        round.insert("impact_options", QJsonArray{"T-2"});
        data.insert("last_merged_plan", round);
        data.insert("revision", 8);
        daemon_.answers["team.get"].insert("team", data);
        teams_->applyEvent("team.changed", {{"team", data}});
        QTRY_VERIFY(!page.findChild<QAbstractButton*>("teamPlanningApply_T-1"));
        QVERIFY(page.findChild<QAbstractButton*>("teamPlanningKeep_T-2"));
    }

    void managedPlanningUsesCurrentGatesWithoutArtifactNavigation() {
        auto data = fixture(7, 1, false, false);
        const QString path = "docs/team-plans/test-round.md";
        QJsonObject round{{"id", "round"},
                          {"number", 1},
                          {"state", "waiting_owner"},
                          {"revision", 4},
                          {"path", path},
                          {"commit", "commit-4"},
                          {"branch", "team/7/planning/round"},
                          {"integration_branch", "integration"},
                          {"continuing_tasks", QJsonArray{"T-1"}},
                          {"impacts", QJsonObject{{"T-1", "pending"}}}};
        data.insert("planning", true);
        data.insert("planning_round", round);
        start(data);
        teams_->setPlanningSupported(true);
        TeamPage page(teams_.get(), "7", "/work/shop");
        QVERIFY(!page.findChild<QAbstractButton*>("teamPlanningEnd"));
        QVERIFY(!page.findChild<QAbstractButton*>("teamPlanningLockScope"));
        QVERIFY(!page.findChild<QAbstractButton*>("teamPlanningMerge"));
        for (const auto* name :
             {"teamPlanningOpenLeader", "teamPlanningOpenArtifact", "teamPlanningHistory"})
            QVERIFY(!page.findChild<QAbstractButton*>(name));
        QVERIFY(!page.findChild<faifo::Dialog*>("teamPlanningArtifactDialog"));
        QVERIFY(!page.findChild<faifo::Dialog*>("teamPlanningHistoryDialog"));
        QCOMPARE(labels(&page, "teamPlanningContinuing"),
                 QStringList{"Tasks continuing in the existing scope: 1"});
        for (const auto& line : labels(&page, "teamPlanningHeld"))
            QVERIFY(!line.contains("T-"));
        auto* impact = page.findChild<QAbstractButton*>("teamPlanningKeep_T-1");
        QVERIFY(impact);
        impact->click();
        QCOMPARE(daemon_.last("team.planning.impact").value("decision").toString(), "keep");
        QCOMPARE(daemon_.last("team.planning.impact").value("expected_revision").toInt(), 4);
        QCOMPARE(daemon_.count("team.start"), 0);

        round.insert("impacts", QJsonObject{{"T-1", "keep"}});
        round.insert("revision", 5);
        round.insert("commit", "commit-5");
        data.insert("planning_round", round);
        data.insert("revision", 8);
        teams_->applyEvent("team.changed", {{"team", data}});
        QTRY_VERIFY(page.findChild<QAbstractButton*>("teamPlanningLockScope"));
        if (const auto captures = qEnvironmentVariable("FAIFOCODE_PLANNING_CAPTURE_DIR");
            !captures.isEmpty()) {
            QVERIFY(QDir().mkpath(captures));
            auto& appearance = faifo::Appearance::instance();
            const auto previousMode = appearance.mode();
            const auto previousZoom = appearance.zoom();
            const auto restore = qScopeGuard([&] {
                appearance.setMode(previousMode);
                appearance.setZoom(previousZoom);
            });
            page.resize(1040, 920);
            page.show();
            for (const auto mode :
                 {faifo::Appearance::Mode::Light, faifo::Appearance::Mode::Dark}) {
                appearance.setMode(mode);
                appearance.setZoom(mode == faifo::Appearance::Mode::Light ? 1.0 : 1.25);
                QCoreApplication::processEvents();
                const QString name = mode == faifo::Appearance::Mode::Light ? "light" : "dark";
                QVERIFY(page.grab().save(QDir(captures).filePath("planning-" + name + ".png")));
            }
        }
        page.findChild<QAbstractButton*>("teamPlanningLockScope")->click();
        QCOMPARE(daemon_.last("team.planning.scope").value("expected_revision").toInt(), 5);
        QCOMPARE(daemon_.count("team.start"), 0);
    }

    void changedPlanningTargetWaitsForTheOwner() {
        auto data = fixture(7, 1, false, false);
        const QString pr = "https://github.com/example/shop/pull/12";
        QJsonObject round{{"id", "round"},
                          {"number", 1},
                          {"state", "approved"},
                          {"revision", 4},
                          {"scope_locked", true},
                          {"review_approved", true},
                          {"integration_branch", "integration"},
                          {"pull_request", pr}};
        data.insert("planning", true);
        data.insert("planning_round", round);
        start(data);
        teams_->setPlanningSupported(true);
        TeamPage page(teams_.get(), "7", "/work/shop");
        page.resize(1024, 800);
        page.show();
        QVERIFY(!page.findChild<QWidget*>("teamPlanningTargetChanged"));
        auto* finalize = page.findChild<QAbstractButton*>("teamPlanningMerge");
        QVERIFY(finalize);
        QCOMPARE(finalize->text(), "Finalize Plan");
        const auto publish = [&] {
            data.insert("planning_round", round);
            data.insert("revision", data.value("revision").toInt() + 1);
            daemon_.answers.insert("team.get", {{"ok", true}, {"team", data}});
            teams_->applyEvent("team.changed", {{"team", data}});
        };
        const auto change = [&](const QString& state, QJsonObject block = {}) {
            round.insert("state", state);
            round.insert("merge_block", block);
            publish();
        };
        const auto phase = [&] {
            return page.findChild<faifo::Badge*>("teamPlanningState")->text();
        };
        change("merging");
        QTRY_COMPARE(phase(), "Merging and verifying");
        // Older daemons do not identify an interrupted operation.
        QVERIFY(!page.findChild<QAbstractButton*>("teamPlanningRetryVerification"));
        QVERIFY(!page.findChild<QWidget*>("teamPlanningTargetChanged"));
        round.insert("merge_recovery_available", true);
        change("merging");
        QTRY_COMPARE(phase(), "Merge verification interrupted");
        QVERIFY(page.findChild<QAbstractButton*>("teamPlanningRetryVerification"));
        QVERIFY(!page.findChild<QWidget*>("teamPlanningTargetChanged"));
        round.remove("merge_recovery_available");
        QJsonObject block{{"code", "target_changed"},       {"pull_request", pr},
                          {"expected_base", "integration"}, {"actual_base", "other"},
                          {"host_state", "open"},           {"merge_requested", false}};
        change("merge_failed", block);
        QTRY_VERIFY(page.findChild<QLabel*>("teamPlanningTargetChanged"));
        const auto details = page.findChild<QLabel*>("teamPlanningTargetChanged")->text();
        QVERIFY(details.contains(pr) && details.contains("integration") &&
                details.contains("other"));
        const auto prFact = page.findChild<QLabel*>("teamPlanningPR")->text();
        QVERIFY(prFact.contains("Last reported target: other"));
        QVERIFY(!prFact.contains("integration"));
        QVERIFY(page.findChild<QAbstractButton*>("teamPlanningRestoreTarget"));
        auto* wait = page.findChild<QAbstractButton*>("teamPlanningWaitForTarget");
        QVERIFY(wait);
        const auto gap = [&](QWidget* above, QWidget* below) {
            return below->mapTo(&page, QPoint()).y() -
                   above->mapTo(&page, QPoint(0, above->height())).y();
        };
        const int maxGap = team_page::px(16);
        QTRY_VERIFY(gap(page.findChild<QWidget*>("teamPlanningTitle"),
                        page.findChild<QWidget*>("teamPlanningState")) <= maxGap);
        QVERIFY(gap(page.findChild<QWidget*>("teamPlanningTargetOutcome"), wait) <= maxGap);
        const auto directory = qEnvironmentVariable("FAIFOCODE_PLANNING_GRABS");
        if (!directory.isEmpty())
            QVERIFY(page.findChild<QWidget*>("teamPlanningRound")
                        ->grab()
                        .save(directory + "/planning-target-changed.png"));
        wait->setFocus();
        QTest::keyClick(wait, Qt::Key_Space);
        auto* review = page.findChild<QAbstractButton*>("teamPlanningReviewTarget");
        QVERIFY(review->isVisible());
        QCOMPARE(QApplication::focusWidget(), review);
        QCOMPARE(daemon_.count("team.planning.merge"), 0);
        auto tasks = data.value("tasks").toArray();
        QVERIFY(!tasks.isEmpty());
        auto task = tasks.first().toObject();
        task.insert("state", "done");
        tasks.replace(0, task);
        data.insert("tasks", tasks);
        const QPointer<QAbstractButton> oldReview(review);
        publish();
        QTRY_VERIFY(oldReview.isNull());
        review = page.findChild<QAbstractButton*>("teamPlanningReviewTarget");
        QVERIFY(review->isVisible());
        QCOMPARE(QApplication::focusWidget(), review);
        QVERIFY(!page.findChild<QAbstractButton*>("teamPlanningRetryTarget")->isVisible());
        QTest::keyClick(review, Qt::Key_Space);
        auto* retry = page.findChild<QAbstractButton*>("teamPlanningRetryTarget");
        QVERIFY(retry->isVisible());
        daemon_.answers.insert("team.planning.merge",
                               {{"ok", false}, {"error_message", "Still on other."}});
        retry->click();
        const auto payload = daemon_.last("team.planning.merge");
        QCOMPARE(payload.value("expected_revision").toInt(), 4);
        QVERIFY(!payload.contains("force"));
        QCOMPARE(page.findChild<QLabel*>("teamPlanningActionStatus")->text(), "Still on other.");
        QVERIFY(page.findChild<QLabel*>("teamPlanningTargetChanged"));
        retry->click();
        QVERIFY(daemon_.last("team.planning.merge").value("request_id") !=
                payload.value("request_id"));
        // The target hold survives edits and a fresh approval; only the owner can recover it.
        round.insert("revision", 5);
        round.insert("scope_locked", false);
        round.insert("review_approved", false);
        change("waiting_owner", block);
        QTRY_VERIFY(page.findChild<QAbstractButton*>("teamPlanningLockScope"));
        QVERIFY(!page.findChild<QAbstractButton*>("teamPlanningRetryTarget"));
        round.insert("scope_locked", true);
        change("waiting_review", block);
        QTRY_COMPARE(phase(), "In independent review");
        QVERIFY(!page.findChild<QAbstractButton*>("teamPlanningRetryTarget"));
        change("changes_requested", block);
        QTRY_COMPARE(phase(), "Changes requested");
        QVERIFY(page.findChild<QLabel*>("teamPlanningTargetChanged"));
        round.insert("review_approved", true);
        change("approved", block);
        QTRY_COMPARE(phase(), "Approved");
        QVERIFY(page.findChild<QAbstractButton*>("teamPlanningRetryTarget"));
        QVERIFY(!page.findChild<QAbstractButton*>("teamPlanningMerge"));

        const int previousMerges = daemon_.count("team.planning.merge");
        teams_->setDisconnected();
        QTRY_VERIFY(page.findChild<QWidget*>("teamPlanningOffline"));
        QVERIFY(!page.findChild<QAbstractButton*>("teamPlanningRetryTarget"));
        QVERIFY(!page.findChild<QAbstractButton*>("teamPlanningWithdrawScope"));
        QVERIFY(page.findChild<QLabel*>("teamPlanningTargetChanged"));
        QCOMPARE(daemon_.count("team.planning.merge"), previousMerges);
        daemon_.answers.insert("team.list", {{"ok", true}, {"teams", QJsonArray{data}}});
        teams_->setAvailable(true);
        QTRY_VERIFY(page.findChild<QAbstractButton*>("teamPlanningRetryTarget"));
        QVERIFY(!page.findChild<QWidget*>("teamPlanningOffline"));
        round.insert("state", "merging");
        round.insert("merge_recovery_available", false);
        data.insert("planning_round", round);
        data.insert("revision", data.value("revision").toInt() + 1);
        daemon_.answers.insert("team.planning.merge", {{"ok", true}, {"team", data}});
        daemon_.answers.insert("team.get", {{"ok", true}, {"team", data}});
        page.findChild<QAbstractButton*>("teamPlanningRetryTarget")->click();
        QCOMPARE(daemon_.count("team.planning.merge"), previousMerges + 1);
        QCOMPARE(daemon_.last("team.planning.merge").value("expected_revision").toInt(), 5);
        QTRY_VERIFY(!page.findChild<QLabel*>("teamPlanningTargetChanged"));
        QVERIFY(!page.findChild<QAbstractButton*>("teamPlanningRetryTarget"));
        QVERIFY(!page.findChild<QAbstractButton*>("teamPlanningRetryVerification"));
        QCOMPARE(page.findChild<faifo::Badge*>("teamPlanningState")->text(),
                 "Merging and verifying");

        teams_->setDisconnected();
        QTRY_VERIFY(page.findChild<QWidget*>("teamPlanningOffline"));
        QVERIFY(!page.findChild<QAbstractButton*>("teamPlanningRetryVerification"));
        round.insert("merge_recovery_available", true);
        data.insert("planning_round", round);
        daemon_.answers.insert("team.list", {{"ok", true}, {"teams", QJsonArray{data}}});
        daemon_.answers.insert("team.get", {{"ok", true}, {"team", data}});
        teams_->setAvailable(true);
        QTRY_VERIFY(page.findChild<QAbstractButton*>("teamPlanningRetryVerification"));
        QCOMPARE(phase(), "Merge verification interrupted");
        const auto* restoredDetails = page.findChild<QLabel*>("teamPlanningTargetChanged");
        QVERIFY(restoredDetails && restoredDetails->isVisible());
        QVERIFY(restoredDetails->text().contains("Expected target: integration"));
        QVERIFY(restoredDetails->text().contains("Host reported target: other"));
        const auto* outcome = page.findChild<QLabel*>("teamPlanningTargetOutcome");
        QVERIFY(outcome && outcome->text().contains("current merge result is unknown"));
        const auto* restore = page.findChild<QAbstractButton*>("teamPlanningRestoreTarget");
        QVERIFY(restore && restore->isVisible());
        QCOMPARE(restore->text(), "Open PR to restore target");
        wait = page.findChild<QAbstractButton*>("teamPlanningWaitForTarget");
        QVERIFY(wait && wait->isVisible());
        auto* checkAgain = page.findChild<QAbstractButton*>("teamPlanningRetryVerification");
        QVERIFY(checkAgain->isVisible());
        QCOMPARE(checkAgain->text(), "Check target and retry");
        QVERIFY(!page.findChild<QAbstractButton*>("teamPlanningRetryTarget"));
        if (!directory.isEmpty())
            QVERIFY(page.findChild<QWidget*>("teamPlanningRound")
                        ->grab()
                        .save(directory + "/planning-target-interrupted.png"));
        round.insert("merge_recovery_available", false);
        data.insert("planning_round", round);
        data.insert("revision", data.value("revision").toInt() + 1);
        daemon_.answers.insert("team.planning.merge", {{"ok", true}, {"team", data}});
        daemon_.answers.insert("team.get", {{"ok", true}, {"team", data}});
        const auto firstRequest = daemon_.last("team.planning.merge").value("request_id");
        daemon_.hold = true;
        checkAgain->click();
        checkAgain->click();
        QCOMPARE(daemon_.count("team.planning.merge"), previousMerges + 2);
        const auto restarted = daemon_.last("team.planning.merge");
        QCOMPARE(restarted.value("expected_revision").toInt(), 5);
        QCOMPARE(restarted.value("round_id").toString(), "round");
        QVERIFY(restarted.value("request_id") != firstRequest);
        daemon_.hold = false;
        while (!daemon_.late.isEmpty())
            daemon_.late.takeFirst()();
        QTRY_COMPARE(phase(), "Merging and verifying");
        QVERIFY(!page.findChild<QLabel*>("teamPlanningTargetChanged"));
        QVERIFY(!page.findChild<QAbstractButton*>("teamPlanningRetryVerification"));

        block.insert("host_state", "merged");
        block.insert("merge_requested", true);
        change("merge_failed", block);
        QTRY_COMPARE(phase(), "Merge not verified");
        QVERIFY(page.findChild<QLabel*>("teamPlanningTargetChanged"));
        QVERIFY(!page.findChild<QAbstractButton*>("teamPlanningRetryTarget"));
        QVERIFY(!page.findChild<QAbstractButton*>("teamPlanningRetryVerification"));
        QCOMPARE(daemon_.count("team.start"), 0);
        QCOMPARE(daemon_.count("team.planning.release"), 0);
    }

    void planningFactsReflowAtEveryThemeAndZoom() {
        const auto directory = qEnvironmentVariable("FAIFOCODE_PLANNING_GRABS");
        auto& appearance = faifo::Appearance::instance();
        const auto oldMode = appearance.mode();
        const auto oldZoom = appearance.zoom();
        const auto restore = qScopeGuard([&] {
            appearance.setMode(oldMode);
            appearance.setZoom(oldZoom);
        });
        auto data = fixture(7, 1, false, false);
        data.insert("planning", true);
        data.insert("planning_round",
                    QJsonObject{{"id", "round"},
                                {"number", 1},
                                {"state", "waiting_owner"},
                                {"revision", 4},
                                {"path", "docs/team-plans/" + QString(155, 'x') + ".md"},
                                {"branch", "team/7/planning/round"},
                                {"checkout_ready", true},
                                {"integration_branch", "integration"}});
        start(data);
        teams_->setPlanningSupported(true);
        TeamPage page(teams_.get(), "7", "/work/shop");
        page.show();
        for (const auto mode : {faifo::Appearance::Mode::Light, faifo::Appearance::Mode::Dark,
                                faifo::Appearance::Mode::System}) {
            appearance.setMode(mode);
            for (const int zoom : InterfaceZoomMetrics::steps()) {
                appearance.setZoom(InterfaceZoomMetrics::factor(zoom));
                for (const auto [width, columns] : {std::pair{380, 1}, {640, 2}, {1050, 3}}) {
                    page.resize(team_page::px(width), team_page::px(940));
                    QTRY_COMPARE(page.findChild<QWidget*>("teamPlanningFacts")
                                     ->property("factColumns")
                                     .toInt(),
                                 columns);
                    auto* facts = page.findChild<QWidget*>("teamPlanningFacts");
                    const auto labels = facts->findChildren<team_page::Text*>();
                    QCOMPARE(labels.size(), 12);
                    for (auto* item : labels) {
                        const auto rect = QRect(item->mapTo(facts, QPoint()), item->size());
                        QVERIFY(facts->rect().contains(rect));
                        QVERIFY(item->height() >= item->heightForWidth(item->width()));
                    }
                    if (!directory.isEmpty()) {
                        auto* panel = page.findChild<QWidget*>("teamPlanningRound");
                        QVERIFY(panel->grab().save(QStringLiteral("%1/planning-%2-%3-%4.png")
                                                       .arg(directory)
                                                       .arg(int(mode))
                                                       .arg(zoom)
                                                       .arg(columns)));
                    }
                }
            }
        }
    }

    void pausedAndQueueBannersAndTheEmptyPage() {
        start(fixture(1, 4, true, false));
        TeamPage page(teams_.get(), "7", "/work/shop");
        auto* paused = page.findChild<faifo::Banner*>("teamPausedBanner");
        QVERIFY(paused);
        QVERIFY(paused->message().contains("automatic turns"));
        paused->action()->click();
        QCOMPARE(daemon_.last("team.update").value("paused").toBool(true), false);
        auto* queue = page.findChild<faifo::Banner*>("teamQueueBanner");
        QVERIFY(queue);
        QCOMPARE(queue->action()->objectName(), QStringLiteral("teamQueueAddReviewer"));
        QSignalSpy second(&page, &TeamPage::addReviewerRequested);
        queue->action()->click();
        QCOMPARE(second.first().first().toString(), QStringLiteral("7"));
        QVERIFY(!page.findChild<QLabel*>("teamWaitingHeading")); // nothing waits
        TeamPage empty(teams_.get(), "99", "/work/other");
        auto* state = empty.findChild<faifo::EmptyState*>("teamPageEmpty");
        QVERIFY(state);
        QSignalSpy create(&empty, &TeamPage::newTeamRequested);
        state->action()->click();
        QCOMPARE(create.first().first().toString(), QStringLiteral("/work/other"));
    }

    // T-23: two reviewers, each with its own review and queue; no queue banner, and either
    // one may be removed. FAIFOCODE_TEAM_REVIEWERS_CAPTURE (a folder) saves the page, the New team
    // dialog with two reviewers and the second reviewer's dialog beside the mock's.
    void twoReviewersShowTheirOwnReviews_data() {
        QTest::addColumn<bool>("dark");
        QTest::newRow("light") << false;
        QTest::newRow("dark") << true;
    }
    void twoReviewersShowTheirOwnReviews() {
        QFETCH(bool, dark);
        ThemeManager theme(*qApp);
        theme.setMode(dark ? ThemeManager::Mode::Dark : ThemeManager::Mode::Light);
        QJsonObject team = fixture(1, 4, false, false);
        QJsonArray members = team.value("members").toArray();
        members.append(member("rev2", "reviewer", "Review 2"));
        team.insert("members", members);
        team.insert(
            "reviews",
            QJsonArray{
                QJsonObject{
                    {"reviewer", "rev"}, {"reviewing", "T-1"}, {"queue", QJsonArray{"T-3"}}},
                QJsonObject{{"reviewer", "rev2"}, {"reviewing", ""}, {"queue", QJsonArray{}}}});
        team.insert("reviewing", "T-1");
        start(team);
        QWidget window;
        window.resize(1440, 1200);
        TeamPage page(teams_.get(), "7", "/work/shop", &window);
        page.resize(window.size());
        window.show();
        QTRY_VERIFY(page.findChild<QWidget*>("teamMember_rev2"));
        QVERIFY(!page.findChild<faifo::Banner*>("teamQueueBanner"));
        QVERIFY(page.findChild<QLabel*>("teamMembersHeading")
                    ->parentWidget()
                    ->accessibleName()
                    .endsWith("4 developers · 2 reviewers"));
        const auto status = [&](const char* session) {
            return labels(page.findChild<QWidget*>(QStringLiteral("teamMember_") + session),
                          "teamMemberStatus")
                .value(0);
        };
        QCOMPARE(status("rev"), QStringLiteral("Reviewing T-1 +1"));
        QCOMPARE(status("rev2"), QStringLiteral("Nothing queued"));
        auto* remove = page.findChild<QWidget*>("teamMember_rev2")
                           ->findChild<faifo::Button*>("teamMemberRemove");
        QVERIFY(remove);
        QVERIFY(remove->isEnabled());

        const QString capture = qEnvironmentVariable("FAIFOCODE_TEAM_REVIEWERS_CAPTURE");
        const QString name = dark ? QStringLiteral("dark") : QStringLiteral("light");
        if (!capture.isEmpty())
            window.grab().save(QStringLiteral("%1/app-team-two-%2.png").arg(capture, name));
        const QVariantList models{QVariantMap{{"provider", "claude"},
                                              {"model", "opus"},
                                              {"displayName", "Opus"},
                                              {"isDefault", true}}};
        auto* create = NewTeamForm::present(&page, teams_.get(), "/work/shop", models);
        auto* count = create->findChild<faifo::Select*>("teamReviewerCount");
        QTRY_VERIFY(count && count->isVisible());
        count->setCurrentIndex(2);
        QApplication::processEvents();
        if (!capture.isEmpty())
            window.grab().save(QStringLiteral("%1/app-new-team-%2.png").arg(capture, name));
        create->reject();
        QJsonObject one = fixture(1, 4, false, false);
        auto* second =
            AddMemberForm::present(&page, teams_.get(), one, models, QStringLiteral("reviewer"));
        QTRY_VERIFY(second->findChild<AddMemberForm*>()->isVisible());
        QCOMPARE(second->findChild<AddMemberForm*>()->role(), QStringLiteral("reviewer"));
        // The card fits the form once its help lines are wrapped: nothing scrolls.
        QTRY_COMPARE(
            second->findChild<QScrollArea*>("teamDialogScroll")->verticalScrollBar()->maximum(), 0);
        // The card follows its body on the next event loop pass: the body ends above the
        // footer's buttons.
        const auto* body = second->findChild<QScrollArea*>("teamDialogScroll");
        const auto* add = second->findChild<faifo::Button*>("addMemberButton");
        QTRY_VERIFY2(body->mapTo(second, QPoint(0, body->height())).y() <=
                         add->mapTo(second, QPoint()).y(),
                     qPrintable(QStringLiteral("body ends %1, Add starts %2, card %3")
                                    .arg(body->mapTo(second, QPoint(0, body->height())).y())
                                    .arg(add->mapTo(second, QPoint()).y())
                                    .arg(second->card()->height())));
        if (!capture.isEmpty())
            window.grab().save(QStringLiteral("%1/app-add-reviewer-%2.png").arg(capture, name));
        second->reject();
    }

    void answeringRemovesTheDecision() {
        start(fixture());
        TeamPage page(teams_.get(), "7", "/work/shop");
        daemon_.answers.insert(
            "team.decisions.answer_batch",
            {{"ok", true}, {"team", fixture(2, 2, false, false)}, {"accepted", QJsonArray{"D-1"}}});
        page.findChild<QFrame*>("teamDecision_D-1")
            ->findChildren<faifo::Choice*>("teamDecisionChoice")
            .first()
            ->click();
        QCOMPARE(daemon_.count("team.decisions.answer_batch"), 0);
        page.findChild<faifo::Button*>("teamDecisionSubmitAll")->click();
        const auto sent = daemon_.last("team.decisions.answer_batch");
        QCOMPARE(sent.value("team_id").toString(), "7");
        const auto answer = sent.value("answers").toArray().first().toObject();
        QCOMPARE(answer.value("decision_id").toString(), "D-1");
        QCOMPARE(answer.value("answer").toString(), "Stripe");
        QTRY_VERIFY(!page.findChild<QFrame*>("teamDecision_D-1"));
    }

    void aDraftSurvivesThePageAndSkipDoesNotSubmit() {
        start(fixture());
        {
            TeamPage page(teams_.get(), "7", "/work/shop");
            auto* choice = page.findChild<faifo::Choice*>("teamDecisionChoice");
            choice->click();
            QVERIFY(choice->isChecked());
            QVERIFY(page.findChild<faifo::Button*>("teamDecisionSubmitAll")->isEnabled());
            page.findChild<QAbstractButton*>("teamDecisionOther")->click();
            QTRY_VERIFY(page.findChild<faifo::TextArea*>("teamDecisionOtherText"));
            auto* submit = page.findChild<faifo::Button*>("teamDecisionSubmitAll");
            QVERIFY(!submit->isEnabled());
            QVERIFY(page.findChild<faifo::Choice*>("teamDecisionOther")->isChecked());
            QVERIFY(!page.findChild<faifo::Choice*>("teamDecisionChoice")->isChecked());
            page.findChild<faifo::TextArea*>("teamDecisionOtherText")->setText("Adyen");
            QVERIFY(submit->isEnabled());
            QCOMPARE(daemon_.count("team.decisions.answer_batch"), 0);
        }
        TeamPage page(teams_.get(), "7", "/work/shop");
        auto* field = page.findChild<faifo::TextArea*>("teamDecisionOtherText");
        QVERIFY(field);
        QCOMPARE(field->text(), "Adyen");
        QJsonObject updated = fixture(2);
        auto decisions = updated.value("decisions").toArray();
        auto second = decisions.first().toObject();
        second.insert("id", "D-2");
        second.insert("question", "A second question");
        decisions.append(second);
        updated.insert("decisions", decisions);
        teams_->applyEvent("team.changed", {{"team", updated}});
        QTRY_VERIFY(page.findChild<QFrame*>("teamDecision_D-2"));
        QCOMPARE(page.findChild<faifo::TextArea*>("teamDecisionOtherText")->text(), "Adyen");
        auto* skip = page.findChild<QFrame*>("teamDecision_D-1")
                         ->findChild<faifo::Button*>("teamDecisionSkip");
        QVERIFY(!skip->accessibleName().isEmpty());
        QVERIFY(skip->accessibleDescription().contains("T-2 stays blocked"));
        QTest::keyClick(skip, Qt::Key_Space);
        QTRY_VERIFY(!page.findChild<faifo::Button*>("teamDecisionSubmitAll")->isEnabled());
        QVERIFY(page.findChild<QFrame*>("teamDecision_D-1"));
        QCOMPARE(daemon_.count("team.decisions.answer_batch"), 0);
    }

    void decisionControlsFollowAppearanceAndKeepTheSelection() {
        start(fixture());
        TeamPage page(teams_.get(), "7", "/work/shop");
        page.resize(520, 720);
        page.show();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        auto& appearance = faifo::Appearance::instance();
        const auto oldMode = appearance.mode();
        const auto oldZoom = appearance.zoom();
        const auto restore = qScopeGuard([&] {
            appearance.setMode(oldMode);
            appearance.setZoom(oldZoom);
        });
        auto choices = page.findChildren<faifo::Choice*>("teamDecisionChoice");
        QCOMPARE(choices.size(), 2);
        QCOMPARE(choices.at(1)->accessibleName(), "PayPal");
        choices.at(1)->setFocus();
        QTest::keyClick(choices.at(1), Qt::Key_Space);
        QVERIFY(choices.at(1)->isChecked());
        QVERIFY(!choices.at(0)->isChecked());
        for (const auto mode : {faifo::Appearance::Mode::Light, faifo::Appearance::Mode::Dark,
                                faifo::Appearance::Mode::System}) {
            appearance.setMode(mode);
            for (const int zoom : InterfaceZoomMetrics::steps()) {
                appearance.setZoom(InterfaceZoomMetrics::factor(zoom));
                QApplication::processEvents();
                const auto* card = page.findChild<QFrame*>("teamDecision_D-1");
                choices = card->findChildren<faifo::Choice*>("teamDecisionChoice");
                QVERIFY(choices.at(1)->isChecked());
                QVERIFY(!choices.at(0)->isChecked());
                const auto* other = card->findChild<faifo::Choice*>("teamDecisionOther");
                QVERIFY(!other->isChecked());
                QVERIFY(!other->accessibleName().isEmpty());
                QVERIFY(other->description().contains("Opens a field"));
                QVERIFY(card->rect().contains(other->geometry()));
                QVERIFY(other->height() >= other->heightForWidth(other->width()));
                QCOMPARE(page.focusWidget(), static_cast<QWidget*>(choices.at(1)));
            }
        }
        QTest::keyClick(page.findChild<faifo::Choice*>("teamDecisionOther"), Qt::Key_Space);
        QTRY_VERIFY(page.findChild<faifo::TextArea*>("teamDecisionOtherText"));
        QCOMPARE(daemon_.count("team.decisions.answer_batch"), 0);
    }

    void closedDecisionsAndDeletedTeamsDropTheirDrafts() {
        start(fixture());
        const QString key = QStringLiteral("teams/decisionAnswers/7");
        TeamPage page(teams_.get(), "7", "/work/shop");
        page.findChild<QAbstractButton*>("teamDecisionOther")->click();
        QTRY_VERIFY(page.findChild<faifo::TextArea*>("teamDecisionOtherText"));
        page.findChild<faifo::TextArea*>("teamDecisionOtherText")->setText("Adyen");
        QTRY_VERIFY(QSettings().contains(key));

        auto updated = fixture(2);
        auto decisions = updated.value("decisions").toArray();
        auto closed = decisions.at(0).toObject();
        closed.insert("state", "answered");
        decisions.replace(0, closed);
        updated.insert("decisions", decisions);
        teams_->applyEvent("team.changed", {{"team", updated}});
        QTRY_VERIFY(!QSettings().contains(key));

        QSettings().setValue(key, QVariantMap{{"D-2", "Stripe"}});
        teams_->applyEvent("team.removed", {{"team_id", "7"}});
        QVERIFY(!QSettings().contains(key));
    }

    // T-55 review M1: the team changes while the answer is being written. The page rebuilds, and
    // the new field has the text, the cursor, the selection and the keyboard where they were. A
    // word the input method is still composing holds the rebuild until it is committed.
    void aTeamChangeKeepsTheAnswerBeingWritten() {
        start(fixture());
        TeamPage page(teams_.get(), "7", "/work/shop");
        page.resize(1100, 900);
        page.show();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        const auto field = [&] {
            auto* card = page.findChild<QFrame*>("teamDecision_D-1");
            return card ? card->findChild<faifo::TextArea*>("teamDecisionOtherText") : nullptr;
        };
        page.findChild<QFrame*>("teamDecision_D-1")
            ->findChild<QAbstractButton*>("teamDecisionOther")
            ->click();
        QTRY_VERIFY(field());
        QTRY_COMPARE(page.focusWidget(), static_cast<QWidget*>(field()->editor()));
        QTest::keyClicks(field()->editor(), "Neither: use Adyen");
        // Back in the middle: "use" selected, from its end to its start.
        QTextCursor cursor = field()->editor()->textCursor();
        cursor.setPosition(12);
        cursor.setPosition(9, QTextCursor::KeepAnchor);
        field()->editor()->setTextCursor(cursor);

        int revision = 5;
        const auto change = [&] {
            QJsonObject next = fixture(revision++);
            next.insert("name", QStringLiteral("Shop %1").arg(revision));
            // T-6: the card is built again only when its decision changed.
            QJsonArray decisions = next.value("decisions").toArray();
            QJsonObject decision = decisions.at(0).toObject();
            decision.insert("context",
                            QStringLiteral("Payments need a provider (%1).").arg(revision));
            decisions.replace(0, decision);
            next.insert("decisions", decisions);
            teams_->applyEvent("team.changed", {{"team", next}});
            QApplication::processEvents();
        };
        QPointer<faifo::TextArea> before(field());
        change();
        QVERIFY(!before); // the content was rebuilt
        QVERIFY(field());
        QCOMPARE(field()->text(), QStringLiteral("Neither: use Adyen"));
        QCOMPARE(field()->editor()->textCursor().anchor(), 12);
        QCOMPARE(field()->editor()->textCursor().position(), 9);
        QCOMPARE(field()->editor()->textCursor().selectedText(), QStringLiteral("use"));
        QCOMPARE(page.focusWidget(), static_cast<QWidget*>(field()->editor()));
        // The next keys replace the selection, not land at the end.
        QTest::keyClicks(field()->editor(), "pay with");
        QCOMPARE(field()->text(), QStringLiteral("Neither: pay with Adyen"));
        QCOMPARE(field()->editor()->textCursor().position(), 17);

        // Mid-composition the field stays as it is; the rebuild comes once the word is in.
        QInputMethodEvent composing(QStringLiteral("Vi"), {});
        QCoreApplication::sendEvent(field()->editor(), &composing);
        before = field();
        change();
        QVERIFY(before);
        QTest::qWait(300);
        QVERIFY(before); // still composing: the rebuild waits again
        QInputMethodEvent commit;
        commit.setCommitString(QStringLiteral(" Việt"));
        QCoreApplication::sendEvent(field()->editor(), &commit);
        QTRY_VERIFY(!before);
        QCOMPARE(field()->text(), QStringLiteral("Neither: pay with Việt Adyen"));
        QCOMPARE(field()->editor()->textCursor().position(), 22);
        QCOMPARE(page.findChild<QLabel*>("teamPageName")->text(), QStringLiteral("Shop 7"));
    }

    // ADR 2026-12-09: a task with steps shows them, only the step in progress open, and the
    // board, as the mock's epic board, counts steps and names that step under the title.
    void theTaskDialogShowsStepsWithTheCurrentOneOpen() {
        QJsonObject team = fixture();
        QJsonArray tasks = team.value("tasks").toArray();
        QJsonObject stepped = tasks.at(0).toObject();
        stepped.insert("steps", QJsonArray{QJsonObject{{"title", "Build the page"}, {"kind", ""}},
                                           QJsonObject{{"title", "Close the finding"},
                                                       {"kind", "follow_up"}}});
        stepped.insert(
            "criteria",
            QJsonArray{QJsonObject{{"text", "It renders"}, {"met", true}, {"step", 0}},
                       QJsonObject{{"text", "It is paid"}, {"met", true}, {"step", 0}},
                       QJsonObject{{"text", "Finding fixed"}, {"met", false}, {"step", 1}}});
        stepped.insert("criteria_met", 2);
        stepped.insert("current_step", 1);
        tasks.replace(0, stepped);
        team.insert("tasks", tasks);
        start(team);
        QWidget window;
        window.resize(1024, 640);
        TeamPage page(teams_.get(), "7", "/work/shop", &window);
        window.show();
        QTableWidget* board = page.tasksTable();
        QCOMPARE(board->horizontalHeaderItem(0)->text(), QStringLiteral("Epic"));
        QCOMPARE(board->horizontalHeaderItem(2)->text(), QStringLiteral("Steps"));
        QCOMPARE(board->item(0, 2)->text(), QStringLiteral("1/2"));
        QVERIFY(!board->item(0, 1)->text().contains("Step"));
        QCOMPARE(board->item(0, 1)->data(team_page::TaskRows::kStepRole).toString(),
                 QStringLiteral("Step 2 of 2: Close the finding"));
        // A task without steps on an epic board has no step count.
        QCOMPARE(board->item(1, 2)->text(), QString::fromUtf8("—"));
        auto* dialog = page.openTask("T-1");
        QVERIFY(dialog->findChild<QWidget*>("teamTaskSteps"));
        QVERIFY(!dialog->findChild<QLabel*>("teamTaskCriteriaHeading"));
        QCOMPARE(labels(dialog, "teamTaskStepTitle"),
                 (QStringList{"Step 1 · Build the page", "Step 2 · Close the finding"}));
        QVERIFY(labels(dialog, "teamTaskStepsCount").first().startsWith("1 of 2 done"));
        // Only the step in progress shows its criteria; its fold opens the done one.
        QCOMPARE(labels(dialog, "teamTaskCriterion"), QStringList{"Finding fixed"});
        dialog->findChildren<faifo::IconButton*>("teamTaskStepFold").first()->click();
        QTRY_COMPARE(labels(dialog, "teamTaskCriterion").size(), 3);
        dialog->findChildren<faifo::IconButton*>("teamTaskStepFold").last()->click();
        QTRY_COMPARE(labels(dialog, "teamTaskCriterion").size(), 2);

        // Each step of a task not done that has another step can be removed, after the user
        // confirms; the dialog names what goes with it.
        const auto removes = dialog->findChildren<faifo::IconButton*>("teamTaskStepRemove");
        QCOMPARE(removes.size(), 2);
        removes.last()->click();
        QPointer<faifo::Dialog> removal =
            window.findChild<faifo::Dialog*>("teamTaskStepRemoveDialog");
        QVERIFY(removal && removal->isOpen());
        QCOMPARE(labels(removal, "teamTaskStepRemoveTitle"),
                 QStringList{"Step 2 · Close the finding"});
        QVERIFY(
            labels(removal, "teamTaskStepRemoveConsequence").first().contains("criteria below"));
        removal->reject();
        QTRY_VERIFY(!removal);
        QCOMPARE(daemon_.count("team.task.step.remove"), 0);
        dialog->findChildren<faifo::IconButton*>("teamTaskStepRemove").first()->click();
        removal = window.findChild<faifo::Dialog*>("teamTaskStepRemoveDialog");
        QVERIFY(removal && removal->isOpen());
        removal->findChild<faifo::Button*>("teamTaskStepRemoveConfirm")->click();
        const QJsonObject removed = daemon_.last("team.task.step.remove");
        QCOMPARE(removed.value("team_id").toString(), QStringLiteral("7"));
        QCOMPARE(removed.value("task_id").toString(), QStringLiteral("T-1"));
        QCOMPARE(removed.value("step").toInt(-1), 0);
        QTRY_VERIFY(!removal);

        // A single step, a done task and a task without steps offer no removal.
        QVERIFY(TeamTaskSteps::stepsRemovable(stepped));
        QJsonObject done = stepped;
        done.insert("state", "done");
        QVERIFY(!TeamTaskSteps::stepsRemovable(done));
        QJsonObject single = stepped;
        single.insert("steps", QJsonArray{stepped.value("steps").toArray().first()});
        QVERIFY(!TeamTaskSteps::stepsRemovable(single));
        QVERIFY(!TeamTaskSteps::stepsRemovable(tasks.at(1).toObject()));
    }

    void theTaskDialogShowsHistoryAndHandsOver() {
        start(fixture());
        QWidget window;
        window.resize(1024, 640);
        TeamPage page(teams_.get(), "7", "/work/shop", &window);
        window.show();
        auto* dialog = page.openTask("T-1");
        auto* body = dialog->findChild<TeamTaskDialog*>();
        QVERIFY(body);
        const QStringList history = labels(dialog, "teamTaskHistory");
        QCOMPARE(history.size(), 3);
        QVERIFY(history.at(1).contains("Criteria changed"));
        QVERIFY(history.at(2).contains("Lane changed"));
        QCOMPARE(labels(dialog, "teamTaskCriterion").size(), 2);
        // Only another developer can take it; a reason is required.
        QCOMPARE(body->handoverOwner()->count(), 1);
        QCOMPARE(body->handoverOwner()->currentData().toString(), QStringLiteral("dev2"));
        // The handover is a dialog of its own, opened from the task's actions.
        QVERIFY(!window.findChild<faifo::Button*>("teamHandoverButton"));
        QVERIFY(dialog->findChild<faifo::Button*>("teamHandoverOpen")->isVisibleTo(dialog));
        QVERIFY(dialog->findChild<faifo::Button*>("teamTaskOpenOwner")->isVisibleTo(dialog));
        dialog->findChild<faifo::Button*>("teamHandoverOpen")->click();
        QPointer<faifo::Dialog> handover = window.findChild<faifo::Dialog*>("teamHandoverDialog");
        QVERIFY(handover && handover->isOpen());
        // Cancelled, it opens again as a new dialog with the same fields.
        handover->reject();
        QTRY_VERIFY(!handover);
        QVERIFY(body->handoverOwner());
        dialog->findChild<faifo::Button*>("teamHandoverOpen")->click();
        handover = window.findChild<faifo::Dialog*>("teamHandoverDialog");
        QVERIFY(handover && handover->isOpen());
        QVERIFY(body->handoverReason()->isVisibleTo(&window));
        window.findChild<faifo::Button*>("teamHandoverButton")->click();
        QCOMPARE(daemon_.count("team.task.handover"), 0);
        QVERIFY(!body->error().isEmpty());
        body->handoverReason()->setText("Dev 1 is on T-3");
        QJsonObject after = fixture(3);
        QJsonArray tasks = after.value("tasks").toArray();
        QJsonObject moved = tasks.at(0).toObject();
        moved.insert("owner", "dev2");
        tasks.replace(0, moved);
        after.insert("tasks", tasks);
        daemon_.answers.insert("team.task.handover", {{"ok", true}, {"team", after}});
        window.findChild<faifo::Button*>("teamHandoverButton")->click();
        const QJsonObject sent = daemon_.last("team.task.handover");
        QCOMPARE(sent.value("task_id").toString(), QStringLiteral("T-1"));
        QCOMPARE(sent.value("owner").toString(), QStringLiteral("dev2"));
        QCOMPARE(sent.value("reason").toString(), QStringLiteral("Dev 1 is on T-3"));
        QVERIFY(body->error().isEmpty());
        // The row and the open dialog show the new owner.
        QTRY_VERIFY(page.tasksTable()->item(0, 3)->text().startsWith("Dev 2"));
        QVERIFY(dialog->isOpen());
        QVERIFY(dialog->findChild<QLabel*>("teamTaskOwner")->text().contains("Dev 2"));
        // The handover closed itself and left its fields with the task.
        QTRY_VERIFY(!handover);
        QVERIFY(body->handoverOwner());
        // And after a handover that went through: Dev 1 can take it back.
        dialog->findChild<faifo::Button*>("teamHandoverOpen")->click();
        handover = window.findChild<faifo::Dialog*>("teamHandoverDialog");
        QVERIFY(handover && handover->isOpen());
        QCOMPARE(body->handoverOwner()->currentData().toString(), QStringLiteral("dev1"));
        handover->reject();
        QTRY_VERIFY(!handover);
        QSignalSpy asked(&page, &TeamPage::conversationRequested);
        dialog->findChild<faifo::Button*>("teamTaskOpenOwner")->click();
        QCOMPARE(asked.size(), 1);
        QCOMPARE(asked.first().first().toString(), QStringLiteral("dev2"));
    }

    // The user owns the team: they edit a task and its criteria, change its state and add a
    // task of their own (2026-12-08-owner-controls-team-tasks.md).
    void theOwnerEditsMovesAndCreatesTasks() {
        start(fixture());
        QWidget window;
        window.resize(1024, 640);
        TeamPage page(teams_.get(), "7", "/work/shop", &window);
        window.show();
        auto* dialog = page.openTask("T-1");
        QVERIFY(!labels(dialog, "teamTaskCriteriaNote").first().contains("Only the leader"));
        QVERIFY(dialog->findChild<faifo::Button*>("teamTaskEditOpen")->isVisibleTo(dialog));
        QVERIFY(dialog->findChild<faifo::Button*>("teamTaskStateOpen")->isVisibleTo(dialog));
        // No open finding: nothing to close.
        QVERIFY(!dialog->findChild<faifo::Button*>("teamTaskFindingsOpen")->isVisibleTo(dialog));

        dialog->findChild<faifo::Button*>("teamTaskEditOpen")->click();
        QPointer<faifo::Dialog> edit = window.findChild<faifo::Dialog*>("teamTaskEditDialog");
        QVERIFY(edit && edit->isOpen());
        edit->findChild<faifo::TextField*>("teamTaskFormTitle")->setText("Renamed");
        auto removes = edit->findChildren<faifo::Button*>("teamTaskFormCriterionRemove");
        QCOMPARE(removes.size(), 2);
        removes.at(1)->click();
        edit->findChild<faifo::Button*>("teamTaskFormAddCriterion")->click();
        // An empty criterion is not sent.
        edit->findChild<faifo::Button*>("teamTaskFormSave")->click();
        QCOMPARE(daemon_.count("team.task.criteria.set"), 0);
        QVERIFY(!labels(edit, "teamTaskFormError").first().isEmpty());
        for (auto* field : edit->findChildren<faifo::TextField*>("teamTaskFormCriterionText"))
            if (field->text().isEmpty())
                field->setText("Documented");
        edit->findChild<faifo::Button*>("teamTaskFormSave")->click();
        QCOMPARE(daemon_.last("team.task.criteria.set").value("criteria").toArray(),
                 (QJsonArray{"Works", "Documented"}));
        const QJsonObject update = daemon_.last("team.task.update");
        QCOMPARE(update.value("title").toString(), QStringLiteral("Renamed"));
        QCOMPARE(update.value("met").toArray().size(), 2);
        QVERIFY(update.value("met").toArray().at(0).toObject().value("met").toBool());
        QVERIFY(!update.value("met").toArray().at(1).toObject().value("met").toBool());
        QTRY_VERIFY(!edit);

        dialog->findChild<faifo::Button*>("teamTaskStateOpen")->click();
        QPointer<faifo::Dialog> move = window.findChild<faifo::Dialog*>("teamTaskStateDialog");
        QVERIFY(move && move->isOpen());
        QVERIFY(move->findChild<faifo::Choice*>("teamTaskState_done"));
        QVERIFY(move->findChild<faifo::Choice*>("teamTaskState_todo"));
        QVERIFY(move->findChild<faifo::Choice*>("teamTaskState_blocked"));
        // Closing needs a note.
        move->findChild<faifo::Button*>("teamTaskStateApply")->click();
        QCOMPARE(daemon_.count("team.task.move"), 0);
        move->findChild<faifo::TextArea*>("teamTaskStateNote")->setText("Shipped by hand");
        move->findChild<faifo::Button*>("teamTaskStateApply")->click();
        const QJsonObject moved = daemon_.last("team.task.move");
        QCOMPARE(moved.value("state").toString(), QStringLiteral("done"));
        QVERIFY(moved.value("user_override").toBool());
        QCOMPARE(moved.value("note").toString(), QStringLiteral("Shipped by hand"));
        QTRY_VERIFY(!move);
        dialog->reject();

        window.findChild<faifo::Button*>("teamTaskCreateOpen")->click();
        QPointer<faifo::Dialog> create = window.findChild<faifo::Dialog*>("teamTaskCreateDialog");
        QVERIFY(create && create->isOpen());
        create->findChild<faifo::Button*>("teamTaskFormSave")->click();
        QCOMPARE(daemon_.count("team.task.create"), 0);
        create->findChild<faifo::TextField*>("teamTaskFormTitle")->setText("Write the docs");
        const auto dependencies = create->findChildren<faifo::Checkbox*>("teamTaskFormDependency");
        QCOMPARE(dependencies.size(), 4);
        dependencies.first()->setChecked(true);
        create->findChild<faifo::Button*>("teamTaskFormSave")->click();
        const QJsonObject created = daemon_.last("team.task.create");
        QCOMPARE(created.value("title").toString(), QStringLiteral("Write the docs"));
        QCOMPARE(created.value("depends_on").toArray(), (QJsonArray{"T-1"}));
        QTRY_VERIFY(!create);
    }

    void followUpFormRequiresDaemonCapabilityAndValidSource() {
        auto team = fixture();
        team.insert(
            "plan_sdd",
            QJsonObject{{"state", "approved"}, {"planning_sdd_version", 2}, {"revision", 5}});
        team.insert("plan_pull_request", QJsonObject{{"number", 3}});
        start(team);
        teams_->setPlanningSddSupported(true);
        teams_->setPlanningSddV2Supported(true);
        QWidget window;
        window.resize(700, 600);
        TeamPage page(teams_.get(), "7", "/work/shop", &window);
        window.show();
        auto* create = window.findChild<faifo::Button*>("teamTaskCreateOpen");
        QVERIFY(create);
        create->click();
        QPointer<faifo::Dialog> form = window.findChild<faifo::Dialog*>("teamTaskCreateDialog");
        QVERIFY(form && !form->findChild<faifo::Checkbox*>("teamTaskFormFollowUp"));
        form->reject();
        QTRY_VERIFY(!form);

        teams_->setSddFollowUpSupported(true);
        create->click();
        form = window.findChild<faifo::Dialog*>("teamTaskCreateDialog");
        QVERIFY(form);
        const auto field = [&](const QString& name) {
            return form->findChild<faifo::TextField*>(name);
        };
        auto* followUp = form->findChild<faifo::Checkbox*>("teamTaskFormFollowUp");
        auto* kind = form->findChild<faifo::Select*>("teamTaskFormFollowUpKind");
        auto* save = form->findChild<faifo::Button*>("teamTaskFormSave");
        QVERIFY(followUp && kind && save);
        field("teamTaskFormTitle")->setText("Document a new case");
        followUp->setFocus();
        QTest::keyClick(followUp, Qt::Key_Space);
        QVERIFY(followUp->isChecked());
        save->setFocus();
        QTest::keyClick(save, Qt::Key_Space);
        QCOMPARE(daemon_.count("team.task.create"), 0);
        auto* error = form->findChild<QLabel*>("teamTaskFormError");
        QVERIFY(error && error->isVisible() && !error->text().isEmpty());
        kind->setCurrentIndex(1);
        field("teamTaskFormFollowUp_id")->setText("audit-1");
        field("teamTaskFormFollowUp_reason")->setText("Observed after approval");
        QCOMPARE(field("teamTaskFormFollowUp_round")->text(), QString("3"));
        QCOMPARE(field("teamTaskFormFollowUp_revision")->text(), QString("5"));
        QTest::keyClick(save, Qt::Key_Space);
        QCOMPARE(daemon_.count("team.task.create"), 0);
        field("teamTaskFormFollowUp_repository")->setText("/work/audit");
        teams_->setSddFollowUpSupported(false); // A different daemon connected while open.
        QTest::keyClick(save, Qt::Key_Space);
        QCOMPARE(daemon_.count("team.task.create"), 0);
        teams_->setSddFollowUpSupported(true);
        QTest::keyClick(save, Qt::Key_Space);
        const auto created = daemon_.last("team.task.create");
        QCOMPARE(created.value("repository"), QJsonValue("/work/audit"));
        const auto source = created.value("sdd_follow_up").toObject();
        QCOMPARE(source.value("kind"), QJsonValue("cross_repository"));
        QCOMPARE(source.value("id"), QJsonValue("audit-1"));
        QCOMPARE(source.value("round"), QJsonValue(3));
        QTRY_VERIFY(!form);
    }

    // An answer that arrives after its handover dialog was cancelled belongs to that dialog:
    // it neither closes the one opened since nor clears what the user wrote there.
    // ADR 0115: the task's history comes from team.task.get a page at a time.
    void theTaskDialogReadsItsHistoryPageByPage() {
        start(fixture());
        QJsonObject paged = task("T-1", "in_progress", "dev1");
        QJsonArray newest;
        for (int index = 70; index < 120; ++index)
            newest.append(QJsonObject{{"at", "2026-11-10T10:00:00.000Z"},
                                      {"actor", "daemon"},
                                      {"text", QStringLiteral("Entry %1").arg(index)}});
        paged.insert("history", newest);
        paged.insert("history_total", 120);
        paged.insert("history_start", 70);
        daemon_.answers.insert("team.task.get", {{"ok", true}, {"task", paged}});
        QWidget window;
        window.resize(1024, 640);
        TeamPage page(teams_.get(), "7", "/work/shop", &window);
        window.show();
        auto* dialog = page.openTask("T-1");
        QCOMPARE(daemon_.last("team.task.get").value("task_id").toString(), QStringLiteral("T-1"));
        QTRY_COMPARE(labels(dialog, "teamTaskHistory").size(), 50);
        QVERIFY(labels(dialog, "teamTaskHistory").last().contains("Entry 119"));
        auto* earlier = dialog->findChild<faifo::Button*>("teamTaskHistoryEarlier");
        QVERIFY(earlier);
        QJsonObject older = paged;
        QJsonArray first;
        for (int index = 20; index < 70; ++index)
            first.append(QJsonObject{{"at", "2026-11-10T10:00:00.000Z"},
                                     {"actor", "daemon"},
                                     {"text", QStringLiteral("Entry %1").arg(index)}});
        older.insert("history", first);
        older.insert("history_start", 20);
        daemon_.answers.insert("team.task.get", {{"ok", true}, {"task", older}});
        earlier->click();
        QCOMPARE(daemon_.last("team.task.get").value("history_before").toInt(), 70);
        QTRY_COMPARE(labels(dialog, "teamTaskHistory").size(), 100);
        QVERIFY(labels(dialog, "teamTaskHistory").first().contains("Entry 20"));
        QVERIFY(labels(dialog, "teamTaskHistory").last().contains("Entry 119"));
    }

    // ADR 0115: older Updates come a page at a time.
    void olderUpdatesComeOnRequest() {
        start(fixture());
        QJsonObject get = daemon_.answers.value("team.get");
        get.insert("updates_has_more", true);
        daemon_.answers.insert("team.get", get);
        TeamPage page(teams_.get(), "7", "/work/shop");
        page.resize(1024, 640);
        page.show();
        QTRY_VERIFY(page.findChild<faifo::Button*>("teamUpdatesOlder"));
        daemon_.answers.insert(
            "team.updates.list",
            {{"ok", true},
             {"updates",
              QJsonArray{QJsonObject{
                  {"id", 0}, {"at", "2026-11-10T09:00:00.000Z"}, {"text", "Team created"}}}},
             {"has_more", false}});
        page.findChild<faifo::Button*>("teamUpdatesOlder")->click();
        QCOMPARE(daemon_.last("team.updates.list").value("before_id").toInt(), 1);
        QTRY_COMPARE(labels(&page, "teamUpdate").size(), 3);
        QVERIFY(labels(&page, "teamUpdate").last().contains("Team created"));
        QVERIFY(!page.findChild<faifo::Button*>("teamUpdatesOlder"));
    }

    void aLateHandoverAnswerLeavesANewDialogAlone() {
        start(fixture());
        QWidget window;
        window.resize(1024, 640);
        TeamPage page(teams_.get(), "7", "/work/shop", &window);
        window.show();
        auto* dialog = page.openTask("T-1");
        auto* body = dialog->findChild<TeamTaskDialog*>();
        QPointer<faifo::Dialog> first = body->openHandover();
        QVERIFY(first);
        body->handoverReason()->setText("First reason");
        daemon_.hold = true;
        body->handOver();
        QCOMPARE(daemon_.late.size(), 1);
        first->reject();
        QTRY_VERIFY(!first);
        QPointer<faifo::Dialog> second = body->openHandover();
        QVERIFY(second && second->isOpen());
        body->handoverReason()->setText("A new draft");
        daemon_.hold = false;
        daemon_.late.takeFirst()();
        QCoreApplication::processEvents();
        QVERIFY(second && second->isOpen());
        QCOMPARE(body->handoverReason()->text(), QStringLiteral("A new draft"));
        QVERIFY(body->error().isEmpty());
        second->reject();
        dialog->reject();
    }

    // A leader writes a task as Markdown, often long: the dialog renders it, cuts it and keeps
    // itself and its actions inside the window.
    void aLongDescriptionIsCutAndStaysInsideTheWindow() {
        QJsonObject team = fixture(2);
        QJsonArray tasks = team.value("tasks").toArray();
        QJsonObject long1 = tasks.at(0).toObject();
        long1.insert("description",
                     QString("## Scope\n\nMove `src/sample/` to the new pipeline.\n\n") +
                         QString("- Keep the public API of `ImportJob` as it is\n").repeated(14) +
                         "\n```\nnpm run test -- import\n```\n");
        long1.insert("worktree", QString("/work/shop/.worktrees/") + QString("deep/").repeated(30));
        tasks.replace(0, long1);
        team.insert("tasks", tasks);
        start(team);
        const QString grabs = qEnvironmentVariable("FAIFOCODE_TEAM_PAGE_GRABS");
        for (const QSize size : {QSize(1024, 640), QSize(520, 560)}) {
            QWidget window;
            window.resize(size);
            TeamPage page(teams_.get(), "7", "/work/shop", &window);
            page.resize(size);
            window.show();
            auto* dialog = page.openTask("T-1");
            auto* body = dialog->findChild<TeamTaskDialog*>();
            QCoreApplication::processEvents();
            auto* all = dialog->findChild<faifo::Button*>("teamTaskDescriptionAll");
            QVERIFY(all && all->isVisibleTo(dialog));
            QCOMPARE(all->text(), QStringLiteral("Show all"));
            auto* clip = dialog->findChild<QWidget*>("teamTaskDescriptionClip");
            auto* markdown = dialog->findChild<faifo::MarkdownView*>("teamTaskDescription");
            QVERIFY(markdown && markdown->isVisibleTo(dialog));
            QVERIFY(markdown->findChild<faifo::MarkdownText*>()->toPlainText().contains("Scope"));
            const int cut = clip->height();
            QVERIFY(cut < 200);
            if (!grabs.isEmpty())
                window.grab().save(
                    QStringLiteral("%1/team-task-%2.png").arg(grabs).arg(size.width()));
            // Everything the dialog shows is inside the window, the actions included.
            const QRect frame(QPoint(0, 0), window.size());
            for (const auto* button : dialog->findChildren<faifo::Button*>())
                if (button->isVisibleTo(&window) && !body->isAncestorOf(button))
                    QVERIFY2(
                        frame.contains(QRect(button->mapTo(&window, QPoint(0, 0)), button->size())),
                        qPrintable(button->text()));
            auto* details = dialog->findChild<QWidget*>("teamTaskDetails");
            QVERIFY(details->width() <= body->width());
            all->click();
            QCoreApplication::processEvents();
            all = dialog->findChild<faifo::Button*>("teamTaskDescriptionAll");
            QCOMPARE(all->text(), QStringLiteral("Show less"));
            QVERIFY(dialog->findChild<QWidget*>("teamTaskDescriptionClip")->height() > cut);
            if (!grabs.isEmpty())
                window.grab().save(
                    QStringLiteral("%1/team-task-%2-all.png").arg(grabs).arg(size.width()));
            dialog->reject();
        }
    }

    void taskProseStartsAtTheTopOfItsCollapsedDescription() {
        auto team = fixture();
        auto tasks = team.value("tasks").toArray();
        auto first = tasks.at(0).toObject();
        first.insert("description",
                     QString("Keep callback validation scoped to the active workspace and cover "
                             "the transition with a fake transport. ")
                         .repeated(60));
        tasks.replace(0, first);
        team.insert("tasks", tasks);
        start(team);
        QWidget window;
        window.resize(1200, 1000);
        TeamPage page(teams_.get(), "7", "/work/shop", &window);
        page.resize(window.size());
        window.show();
        auto* dialog = page.openTask("T-1");
        QCoreApplication::processEvents();
        auto* clip = dialog->findChild<QWidget*>("teamTaskDescriptionClip");
        auto* prose = clip->findChild<faifo::MarkdownText*>();
        QVERIFY(prose && prose->isVisibleTo(dialog));
        const int top = prose->mapTo(clip, QPoint()).y();
        const QString grabs = qEnvironmentVariable("FAIFOCODE_TEAM_PAGE_GRABS");
        if (!grabs.isEmpty())
            window.grab().save(grabs + "/task-prose.png");
        QVERIFY2(top >= 0 && top < team_page::px(20),
                 "The first paragraph must start inside the collapsed preview");
        dialog->findChild<faifo::Button*>("teamTaskDescriptionAll")->click();
        QCoreApplication::processEvents();
        clip = dialog->findChild<QWidget*>("teamTaskDescriptionClip");
        prose = clip->findChild<faifo::MarkdownText*>();
        QCOMPARE(prose->mapTo(clip, QPoint()).y(), 0);
        QVERIFY(qAbs(clip->height() - prose->height()) <= 2);
        dialog->reject();
    }

    void taskDescriptionRefreshesWithoutBlankSpace_data() {
        QTest::addColumn<QString>("language");
        QTest::addColumn<QSize>("size");
        QTest::addColumn<bool>("dark");
        QTest::addColumn<qreal>("zoom");
        QTest::newRow("en-desktop-light") << QString("en") << QSize(1200, 900) << false << 1.0;
        QTest::newRow("vi-desktop-dark-zoom") << QString("vi") << QSize(1200, 900) << true << 1.25;
        QTest::newRow("en-narrow-dark") << QString("en") << QSize(520, 700) << true << 1.0;
        QTest::newRow("vi-narrow-light-zoom") << QString("vi") << QSize(520, 700) << false << 1.25;
    }

    void taskDescriptionRefreshesWithoutBlankSpace() {
        QFETCH(QString, language);
        QFETCH(QSize, size);
        QFETCH(bool, dark);
        QFETCH(qreal, zoom);
        auto& appearance = faifo::Appearance::instance();
        const auto oldMode = appearance.mode();
        const auto oldZoom = appearance.zoom();
        const auto restore = qScopeGuard([&] {
            appearance.setMode(oldMode);
            appearance.setZoom(oldZoom);
        });
        appearance.setMode(dark ? faifo::Appearance::Mode::Dark : faifo::Appearance::Mode::Light);
        appearance.setZoom(zoom);
        remote::team_language::Scope speaking(language);
        QJsonObject team = fixture();
        team.insert("language", language);
        auto tasks = team.value("tasks").toArray();
        auto first = tasks.at(0).toObject();
        const QString shortText = "## Scope\n\nRead **visible text**.\n\nKeep `sample.cpp`.";
        first.insert("description", shortText);
        first.insert("pull_request", "https://example.org/projects/sample/pull/42");
        tasks.replace(0, first);
        team.insert("tasks", tasks);
        start(team);
        QWidget window;
        window.resize(size);
        TeamPage page(teams_.get(), "7", "/work/shop", &window);
        page.resize(size);
        window.show();
        auto* dialog = page.openTask("T-1");
        QCoreApplication::processEvents();
        auto description = [&] {
            return dialog->findChild<faifo::MarkdownView*>("teamTaskDescription");
        };
        QVERIFY(description() && description()->isVisibleTo(dialog));
        QCOMPARE(description()->markdown(), shortText);
        auto* pr = dialog->findChild<faifo::Button*>("teamTaskPullRequest");
        QVERIFY(pr && pr->isVisibleTo(dialog));
        QCOMPARE(pr->text(), remote::team_language::text(language, "Team", "Open"));
        QVERIFY(description()->findChild<faifo::MarkdownText*>()->toPlainText().contains(
            "visible text"));
        QVERIFY(!dialog->findChild<faifo::Button*>("teamTaskDescriptionAll")->isVisibleTo(dialog));
        if (size.width() > 1000)
            QVERIFY(dialog->card()->width() >= team_page::px(700));
        // Three facts to a line, as the mock: owner, reviewer and pull request share the first.
        auto* owner = dialog->findChild<QLabel*>("teamTaskOwner");
        QVERIFY(owner->width() > dialog->card()->width() / 5);
        QCOMPARE(owner->mapTo(dialog, QPoint()).y(),
                 dialog->findChild<QLabel*>("teamTaskReviewer")->mapTo(dialog, QPoint()).y());
        QCOMPARE(owner->mapTo(dialog, QPoint()).y(), pr->mapTo(dialog, QPoint()).y());
        const QRect frame(QPoint(), window.size());
        QVERIFY(frame.contains(
            QRect(dialog->card()->mapTo(&window, QPoint()), dialog->card()->size())));
        auto update = [&](const QString& text) {
            first.insert("description", text);
            tasks.replace(0, first);
            team.insert("tasks", tasks);
            team.insert("revision", team.value("revision").toInt() + 1);
            teams_->applyEvent("team.changed", {{"team", team}});
            QCoreApplication::processEvents();
        };
        const QString longText = shortText + "\n\n" +
                                 QString("- Preserve every line of Markdown\n").repeated(24) +
                                 "\n```cpp\nrun();\n```\n";
        update(longText);
        QVERIFY(description() && description()->isVisibleTo(dialog));
        QCOMPARE(description()->markdown(), longText);
        const int collapsed = dialog->findChild<QWidget*>("teamTaskDescriptionClip")->height();
        auto* all = dialog->findChild<faifo::Button*>("teamTaskDescriptionAll");
        QVERIFY(all->isVisibleTo(dialog));
        QCOMPARE(all->text(), remote::team_language::text(language, "Team", "Show all"));
        const QString grabs = qEnvironmentVariable("FAIFOCODE_TEAM_PAGE_GRABS");
        if (!grabs.isEmpty()) {
            QVERIFY(QDir().mkpath(grabs));
            QVERIFY(window.grab().save(grabs + "/task-" + QTest::currentDataTag() + ".png"));
        }
        all->click();
        QCoreApplication::processEvents();
        QVERIFY(description()->isVisibleTo(dialog));
        QCOMPARE(description()->markdown(), longText);
        QVERIFY(dialog->findChild<QWidget*>("teamTaskDescriptionClip")->height() > collapsed);
        all = dialog->findChild<faifo::Button*>("teamTaskDescriptionAll");
        QCOMPARE(all->text(), remote::team_language::text(language, "Team", "Show less"));
        update(shortText);
        QVERIFY(description()->isVisibleTo(dialog));
        QVERIFY(!dialog->findChild<faifo::Button*>("teamTaskDescriptionAll")->isVisibleTo(dialog));
        update(longText);
        all = dialog->findChild<faifo::Button*>("teamTaskDescriptionAll");
        all->click();
        QCoreApplication::processEvents();
        QVERIFY(description()->isVisibleTo(dialog));
        QCOMPARE(dialog->findChild<QWidget*>("teamTaskDescriptionClip")->height(), collapsed);
        update("  \n");
        QVERIFY(!description());
        QVERIFY(!dialog->findChild<QWidget*>("teamTaskDescriptionClip"));
        QVERIFY(!dialog->findChild<QWidget*>("teamTaskDescriptionHeading"));
        update(shortText);
        QVERIFY(description() && description()->isVisibleTo(dialog));
        QVERIFY(!dialog->findChild<faifo::Button*>("teamTaskDescriptionAll")->isVisibleTo(dialog));
        auto* body = dialog->findChild<TeamTaskDialog*>();
        for (const auto* button : dialog->findChildren<faifo::Button*>())
            if (button->isVisibleTo(&window) && !body->isAncestorOf(button))
                QVERIFY2(frame.contains(QRect(button->mapTo(&window, QPoint()), button->size())),
                         qPrintable(button->text()));
        dialog->reject();
    }

    void taskPullRequestOnlyOpensMetadataWebUrls() {
        openedUrls_.clear();
        QDesktopServices::setUrlHandler("https", this, "captureUrl");
        QDesktopServices::setUrlHandler("http", this, "captureUrl");
        const auto restore = qScopeGuard([] {
            QDesktopServices::unsetUrlHandler("https");
            QDesktopServices::unsetUrlHandler("http");
        });
        QJsonObject team = fixture();
        start(team);
        QWidget window;
        window.resize(1100, 800);
        TeamPage page(teams_.get(), "7", "/work/shop", &window);
        page.resize(window.size());
        window.show();
        auto* dialog = page.openTask("T-1");
        QCoreApplication::processEvents();
        QVERIFY(!dialog->findChild<faifo::Button*>("teamTaskPullRequest"));
        QCOMPARE(dialog->findChild<QLabel*>("teamTaskPullRequest")->text(), QString::fromUtf8("–"));
        auto update = [&](const QString& url) {
            auto tasks = team.value("tasks").toArray();
            auto first = tasks.at(0).toObject();
            first.insert("pull_request", url);
            tasks.replace(0, first);
            team.insert("tasks", tasks);
            team.insert("revision", team.value("revision").toInt() + 1);
            teams_->applyEvent("team.changed", {{"team", team}});
            QCoreApplication::processEvents();
        };
        const QString url = "https://example.org/projects/sample/pull/42";
        update(url);
        auto* open = dialog->findChild<faifo::Button*>("teamTaskPullRequest");
        QVERIFY(open && open->isVisibleTo(dialog));
        QCOMPARE(open->toolTip(), url);
        QVERIFY(open->accessibleName().contains(url));
        open->setFocus(Qt::TabFocusReason);
        QTest::keyClick(open, Qt::Key_Space);
        QCOMPARE(openedUrls_, QList<QUrl>{QUrl(url)});
        const QString next = "http://example.org/changes/43";
        update(next);
        dialog->findChild<faifo::Button*>("teamTaskPullRequest")->click();
        QCOMPARE(openedUrls_, (QList<QUrl>{QUrl(url), QUrl(next)}));
        for (const QString invalid :
             {"javascript:alert(1)", "file:///tmp/sample", "data:text/plain,hi", "/pull/42",
              "https://", "https://bad host/pull/42", "https://user:password@example.org/pull/42",
              ""}) {
            update(invalid);
            QVERIFY2(!dialog->findChild<faifo::Button*>("teamTaskPullRequest"),
                     qPrintable(invalid));
            auto* text = dialog->findChild<QLabel*>("teamTaskPullRequest");
            QVERIFY(text);
            QCOMPARE(text->text(), invalid.isEmpty() ? QString::fromUtf8("–") : invalid);
        }
        QCOMPARE(openedUrls_.size(), 2);
        dialog->reject();
    }

    // ADR 0114, open point 2: the header's turns and the team's budget dialog, in both themes,
    // inside the window. FAIFOCODE_TEAM_BUDGET_CAPTURE (a folder) saves them beside the mock's.
    void theTeamsBudgetFitsInBothThemes_data() {
        QTest::addColumn<bool>("dark");
        QTest::newRow("light") << false;
        QTest::newRow("dark") << true;
    }
    void theTeamsBudgetFitsInBothThemes() {
        QFETCH(bool, dark);
        ThemeManager theme(*qApp);
        theme.setMode(dark ? ThemeManager::Mode::Dark : ThemeManager::Mode::Light);
        start(fixture());
        QWidget window;
        window.resize(1440, 900);
        TeamPage page(teams_.get(), "7", "/work/shop", &window);
        page.resize(window.size());
        window.show();
        auto* turns = page.findChild<QLabel*>("teamPageTurns");
        QTRY_VERIFY(turns && turns->isVisible());
        const QRect frame(QPoint(0, 0), window.size());
        QVERIFY(frame.contains(QRect(turns->mapTo(&window, QPoint()), turns->size())));
        const QString capture = qEnvironmentVariable("FAIFOCODE_TEAM_BUDGET_CAPTURE");
        const QString name = dark ? QStringLiteral("dark") : QStringLiteral("light");
        auto* dialog = TeamTurnBudgetForm::present(&page, teams_.get(), *teams_->team("7"));
        auto* field = dialog->findChild<faifo::TextField*>("teamTurnBudget");
        QTRY_VERIFY(field && field->isVisible());
        QCOMPARE(field->text(), QStringLiteral("60"));
        QVERIFY(frame.contains(QRect(field->mapTo(&window, QPoint()), field->size())));
        if (!capture.isEmpty())
            QVERIFY(window.grab().save(capture + "/app-team-budget-" + name + ".png"));
        dialog->reject();
    }

    // ADR 0114: a long goal on the team page, folded under the heading with Show more and its
    // mention named after its conversation, as the mock's team page, in both themes.
    // FAIFOCODE_TEAM_GOAL_CAPTURE (a folder) saves it folded and open beside the mock's.
    void theFoldedGoalFitsInBothThemes_data() {
        QTest::addColumn<bool>("dark");
        QTest::newRow("light") << false;
        QTest::newRow("dark") << true;
    }
    void theFoldedGoalFitsInBothThemes() {
        QFETCH(bool, dark);
        ThemeManager theme(*qApp);
        theme.setMode(dark ? ThemeManager::Mode::Dark : ThemeManager::Mode::Light);
        QJsonObject team = fixture();
        team.insert("goal", QStringLiteral(
                                "Ship the new navigation, the repository picker and Settings.\n\n"
                                "Context: the old sidebar confused people who work in several "
                                "repositories. @agent/8213 rebuilt the picker and knows its "
                                "edge cases.\n\nOut of scope: the account flow.\n\n"
                                "Done when every screen matches the mock in light and dark."));
        start(team);
        QWidget window;
        window.resize(1280, 860);
        TeamPage page(teams_.get(), "7", "/work/shop", &window);
        page.setConversationDirectory([] {
            return QVariantList{
                QVariantMap{{"number", "8213"}, {"title", "Finish the repository picker"}}};
        });
        page.resize(window.size());
        window.show();
        // The page rebuilds its sections when the team changes, so the goal is looked up again.
        const auto goal = [&page] {
            return page.findChild<faifo::ExpandableText*>("teamPageGoal");
        };
        QTRY_VERIFY(goal() && goal()->isVisible() && goal()->text().contains("@agent/8213"));
        QTest::qWait(100);
        QVERIFY(goal()->isFoldable());
        QCOMPARE(goal()->visibleLineCount(), team_goal::foldedLines);
        QVERIFY(goal()->accessibleDescription().contains("Finish the repository picker"));
        const QRect frame(QPoint(0, 0), window.size());
        QVERIFY(frame.contains(QRect(goal()->mapTo(&window, QPoint()), goal()->size())));
        const QString capture = qEnvironmentVariable("FAIFOCODE_TEAM_GOAL_CAPTURE");
        const QString name = dark ? QStringLiteral("dark") : QStringLiteral("light");
        if (!capture.isEmpty())
            QVERIFY(window.grab().save(capture + "/app-team-page-" + name + ".png"));
        const int folded = goal()->height();
        goal()->setExpanded(true);
        QTRY_VERIFY(goal() && goal()->visibleLineCount() > team_goal::foldedLines);
        // The page makes room for the whole goal and Show less.
        QTRY_VERIFY(goal()->height() >= goal()->heightForWidth(goal()->width()));
        QVERIFY(goal()->height() > folded);
        QVERIFY(page.findChild<QWidget*>("teamPageFacts")->geometry().top() >=
                goal()->geometry().bottom());
        if (!capture.isEmpty())
            QVERIFY(window.grab().save(capture + "/app-team-page-open-" + name + ".png"));
    }

    // A team.changed from another client updates the page in place of where the reader was.
    void aLiveUpdateKeepsTheScrollPosition() {
        start(fixture());
        TeamPage page(teams_.get(), "7", "/work/shop");
        page.resize(700, 300);
        page.show();
        QApplication::processEvents();
        auto* bar = page.scrollArea()->verticalScrollBar();
        QVERIFY(bar->maximum() > 40);
        bar->setValue(40);
        QJsonObject next = fixture(5);
        next.insert("name", "Shop 2");
        teams_->applyEvent("team.changed", {{"team", next}});
        // T-6: the page follows once the event loop has handled the burst of changes.
        QApplication::processEvents();
        QCOMPARE(page.findChild<QLabel*>("teamPageName")->text(), QStringLiteral("Shop 2"));
        QCOMPARE(bar->value(), 40);
    }

    void anotherTeamsChangeLeavesThePageAlone() {
        start(fixture());
        TeamPage page(teams_.get(), "7", "/work/shop");
        page.resize(900, 700);
        page.show();
        QApplication::processEvents();
        const QPointer<QWidget> content(page.scrollArea()->widget());
        QJsonObject other = fixture(9);
        other.insert("id", "8");
        other.insert("name", "Billing");
        teams_->applyEvent("team.changed", {{"team", other}});
        QApplication::processEvents();
        QVERIFY(content);
        QCOMPARE(page.scrollArea()->widget(), content.data());
        // Its own change still shows, in the section it changed (T-6).
        const QPointer<QWidget> heading(page.findChild<QWidget*>("teamSectionHeading"));
        QJsonObject next = fixture(5);
        next.insert("name", "Shop 2");
        teams_->applyEvent("team.changed", {{"team", next}});
        QApplication::processEvents();
        QVERIFY(!heading);
        QCOMPARE(page.scrollArea()->widget(), content.data());
        QCOMPARE(page.findChild<QLabel*>("teamPageName")->text(), QStringLiteral("Shop 2"));
    }

    void aLiveUpdateKeepsTheFocusAndTheCurrentTask() {
        start(fixture());
        TeamPage page(teams_.get(), "7", "/work/shop");
        page.resize(900, 700);
        page.show();
        QApplication::processEvents();
        QVERIFY(page.tasksTable()->rowCount() > 0);
        page.tasksTable()->setCurrentCell(0, 0);
        const QString task = page.tasksTable()->item(0, 0)->text();
        const QList<QAbstractButton*> open = page.findChildren<QAbstractButton*>("teamMemberOpen");
        QVERIFY(open.size() > 1);
        const QString row = open.last()->parentWidget()->objectName();
        QVERIFY(row.startsWith("teamMember_"));
        const QPointer<QAbstractButton> before(open.last());
        before->setFocus();
        QCOMPARE(page.window()->focusWidget(), open.last());
        // A member renamed: the members and the tasks that name them are built again (T-6).
        QJsonObject next = fixture(5);
        QJsonArray members = next.value("members").toArray();
        QJsonObject renamed = members.last().toObject();
        renamed.insert("name", "Review 2");
        members.replace(members.size() - 1, renamed);
        next.insert("members", members);
        teams_->applyEvent("team.changed", {{"team", next}});
        QApplication::processEvents();
        QVERIFY(!before); // the content was rebuilt
        QWidget* focused = page.window()->focusWidget();
        QVERIFY(focused);
        QCOMPARE(focused->objectName(), QStringLiteral("teamMemberOpen"));
        QCOMPARE(focused->parentWidget()->objectName(), row);
        QCOMPARE(page.tasksTable()->item(page.tasksTable()->currentRow(), 0)->text(), task);
    }

    // A banner's button keeps the keyboard through a live update: Space still resumes the team.
    // So does a part without a name, which is found again by its place in the banner.
    void aLiveUpdateKeepsTheFocusOnABannersButton() {
        start(fixture(1, 4, true, false));
        TeamPage page(teams_.get(), "7", "/work/shop");
        page.resize(900, 700);
        page.show();
        QApplication::processEvents();
        for (const bool named : {true, false}) {
            const QPointer<QAbstractButton> before(
                page.findChild<faifo::Banner*>("teamPausedBanner")->action());
            QCOMPARE(before->objectName(), QStringLiteral("teamPausedResume"));
            if (!named)
                before->setObjectName(QString());
            before->setFocus();
            QCOMPARE(page.window()->focusWidget(), before.data());
            QJsonObject next = fixture(named ? 5 : 6, 4, true, false);
            next.insert("name", named ? "Shop 2" : "Shop 3");
            // T-6: the banners are built again only when what they say changed.
            next.insert("paused_reason", named ? "user" : "empty_role");
            teams_->applyEvent("team.changed", {{"team", next}});
            QApplication::processEvents();
            QVERIFY(!before); // the content was rebuilt
            QWidget* focused = page.window()->focusWidget();
            QVERIFY(focused);
            QCOMPARE(focused, page.findChild<faifo::Banner*>("teamPausedBanner")->action());
            const int sent = daemon_.count("team.update");
            QTest::keyClick(focused, Qt::Key_Space);
            QCOMPARE(daemon_.count("team.update"), sent + 1);
            QCOMPARE(daemon_.last("team.update").value("paused").toBool(true), false);
        }
        QVERIFY(page.findChild<QAbstractButton*>("teamQueueAddReviewer"));
    }
};

QTEST_MAIN(TeamPageTest)
#include "TeamPageTest.moc"
