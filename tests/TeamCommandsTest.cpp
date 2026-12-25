// A team command shows at once that it was taken and is sent once (TeamCommands): the team
// page's banner and menu, and its dialogs, against a daemon that holds its answers until the
// test delivers them. The user's answers to decisions show as answered before the daemon
// confirmed them (TeamDirectoryDecisions.cpp).

#include "teams/TeamCommands.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoChoice.h"
#include "FaifoDialog.h"
#include "FaifoStyle.h"
#include "FaifoTextField.h"
#include "daemon/TestSettings.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPage.h"
#include "teams/TeamTurnBudget.h"

#include <QAction>
#include <QApplication>
#include <QJsonArray>
#include <QLabel>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QStandardPaths>
#include <QtTest>

#include <functional>
#include <memory>

using namespace faifocode;

namespace {

QJsonObject member(const QString& session, const QString& role, const QString& name) {
    return {{"session_id", session}, {"role", role}, {"name", name}, {"state", "idle"}};
}

QJsonObject fixture(int revision = 1, bool paused = false, bool decision = true) {
    QJsonArray decisions;
    if (decision)
        decisions.append(QJsonObject{{"id", "D-1"},
                                     {"kind", "question"},
                                     {"question", "Use Stripe?"},
                                     {"choices", QJsonArray{"PayPal", "Stripe"}},
                                     {"recommended", "Stripe"},
                                     {"raised_by", "lead"},
                                     {"raised_at", "2026-11-10T10:00:00.000Z"},
                                     {"state", "open"}});
    QJsonArray tasks;
    for (int index = 1; index <= 12; ++index)
        tasks.append(QJsonObject{{"id", QStringLiteral("T-%1").arg(index)},
                                 {"title", QStringLiteral("Task %1").arg(index)},
                                 {"state", "ready"},
                                 {"owner", "dev1"}});
    return {{"id", "7"},
            {"name", "Shop"},
            {"repository", "/work/shop"},
            {"merge_policy", "leader"},
            {"paused", paused},
            {"paused_reason", paused ? "user" : ""},
            {"turn_budget", 60},
            {"members",
             QJsonArray{member("lead", "leader", "Lead"), member("dev1", "developer", "Dev 1"),
                        member("rev", "reviewer", "Review")}},
            {"tasks", tasks},
            {"decisions", decisions},
            {"open_decisions", decision ? 1 : 0},
            {"revision", revision}};
}

// Every answer waits in `late` until the test delivers it, as a busy daemon would.
struct SlowDaemon {
    QList<QPair<QString, QJsonObject>> sent;
    QHash<QString, QJsonObject> answers;
    bool hold{false};
    QList<std::function<void()>> late;
    TeamDirectory::Transport transport() {
        return [this](const QString& type, const QJsonObject& payload, TeamDirectory::Reply reply) {
            sent.append({type, payload});
            const QJsonObject answer = answers.value(type, {{"ok", true}});
            auto deliver = [answer, reply] {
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
    QJsonArray lastAnswers() const {
        for (auto it = sent.crbegin(); it != sent.crend(); ++it)
            if (it->first == "team.decisions.answer_batch")
                return it->second.value("answers").toArray();
        return {};
    }
    void deliver() {
        const auto waiting = std::exchange(late, {});
        for (const auto& answer : waiting)
            answer();
    }
};

bool pressed(const QAbstractButton* control) {
    return control->property("teamCommandPending").toBool();
}

} // namespace

class TeamCommandsTest final : public QObject {
    Q_OBJECT

    SlowDaemon daemon_;
    std::unique_ptr<TeamDirectory> teams_;

    void start(const QJsonObject& team) {
        QSettings().remove(QStringLiteral("teams/decisionAnswers/7"));
        daemon_ = {};
        daemon_.answers.insert("team.list", {{"ok", true}, {"teams", QJsonArray{team}}});
        daemon_.answers.insert("team.get", {{"ok", true}, {"team", team}});
        teams_ = std::make_unique<TeamDirectory>();
        teams_->setTransport(daemon_.transport());
        teams_->setAvailable(true);
    }
    // The decision's choices, in the page's order: Stripe (recommended), then PayPal.
    static QList<faifo::Choice*> choices(TeamPage& page) {
        return page.findChild<QFrame*>("teamDecision_D-1")
            ->findChildren<faifo::Choice*>("teamDecisionChoice");
    }
    static QLabel* decisionStatus(TeamPage& page) {
        return page.findChild<QLabel*>("teamDecisionError");
    }

  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        isolateTestSettings("TeamCommandsTest");
        faifo::Style::install(*qApp);
    }

    // An answer shows its result at once: the card goes, and every reader of the directory
    // (the sidebar, Attention) counts one less, before the daemon answered. It is sent once.
    void aSubmitTakesTheCardAwayAtOnceAndIsSentOnce() {
        start(fixture());
        TeamPage page(teams_.get(), "7", "/work/shop");
        daemon_.hold = true;
        choices(page).first()->click();
        QCOMPARE(daemon_.count("team.decisions.answer_batch"), 0);
        const QPointer<faifo::Button> submit =
            page.findChild<faifo::Button*>("teamDecisionSubmitAll");
        submit->click();
        QVERIFY(!submit->isEnabled());
        submit->click();
        QVERIFY(teams_->isAnswering("7", "D-1"));
        QCOMPARE(teams_->team("7")->value("open_decisions").toInt(), 0);
        QCOMPARE(teams_->teams().first().value("open_decisions").toInt(), 0);
        QTRY_VERIFY(!page.findChild<QFrame*>("teamDecision_D-1"));
        QVERIFY(!page.findChild<QLabel*>("teamWaitingHeading"));
        QCOMPARE(daemon_.count("team.decisions.answer_batch"), 1);
        const auto sent = daemon_.lastAnswers();
        QCOMPARE(sent.first().toObject().value("answer").toString(), "Stripe");
        // The answer is kept until the daemon has it.
        QVERIFY(QSettings().contains("teams/decisionAnswers/7"));
        teams_->answerDecisions("7", sent);
        QCOMPARE(daemon_.count("team.decisions.answer_batch"), 1);

        // An event from before the answer does not bring the card back.
        QJsonObject next = fixture(5);
        next.insert("name", "Shop 2");
        teams_->applyEvent("team.changed", {{"team", next}});
        QCoreApplication::processEvents();
        QVERIFY(!page.findChild<QFrame*>("teamDecision_D-1"));
        QCOMPARE(teams_->team("7")->value("open_decisions").toInt(), 0);
    }

    // Criterion 3: the daemon's answer confirms what is shown; the scroll position and the focus
    // stay in the page.
    void theAnswerConfirmsWhatIsShown() {
        start(fixture());
        TeamPage page(teams_.get(), "7", "/work/shop");
        page.resize(700, 320);
        page.show();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        QApplication::processEvents();
        auto* bar = page.scrollArea()->verticalScrollBar();
        daemon_.hold = true;
        daemon_.answers.insert(
            "team.decisions.answer_batch",
            {{"ok", true}, {"team", fixture(2, false, false)}, {"accepted", QJsonArray{"D-1"}}});
        faifo::Choice* paypal = choices(page).at(1);
        paypal->setFocus();
        QTest::keyClick(paypal, Qt::Key_Space);
        page.findChild<faifo::Button*>("teamDecisionSubmitAll")->click();
        QTRY_VERIFY(!page.findChild<QFrame*>("teamDecision_D-1"));
        QApplication::processEvents();
        QVERIFY(bar->maximum() > 60);
        bar->setValue(60);
        daemon_.deliver();
        QVERIFY(!teams_->isAnswering("7", "D-1"));
        QTRY_VERIFY(!QSettings().contains("teams/decisionAnswers/7"));
        QApplication::processEvents();
        QVERIFY(!page.findChild<QFrame*>("teamDecision_D-1"));
        QVERIFY(!page.findChild<QLabel*>("teamWaitingHeading"));
        QCOMPARE(bar->value(), 60);
        QWidget* focused = page.window()->focusWidget();
        QVERIFY(focused);
        QVERIFY(page.isAncestorOf(focused));
        QCOMPARE(daemon_.count("team.decisions.answer_batch"), 1);
    }

    // The team in the answer is older than an event that came first, and an event carries the
    // decision as it was: what the daemon accepted does not come back.
    void anAcceptedAnswerStaysAwayWhenANewerEventCameFirst() {
        start(fixture());
        TeamPage page(teams_.get(), "7", "/work/shop");
        daemon_.hold = true;
        daemon_.answers.insert(
            "team.decisions.answer_batch",
            {{"ok", true}, {"team", fixture(2, false, false)}, {"accepted", QJsonArray{"D-1"}}});
        choices(page).first()->click();
        page.findChild<faifo::Button*>("teamDecisionSubmitAll")->click();
        teams_->applyEvent("team.changed", {{"team", fixture(3)}});
        daemon_.deliver();
        QCoreApplication::processEvents();
        QVERIFY(!page.findChild<QFrame*>("teamDecision_D-1"));
        QCOMPARE(teams_->team("7")
                     ->value("decisions")
                     .toArray()
                     .first()
                     .toObject()
                     .value("state")
                     .toString(),
                 QStringLiteral("answered"));
    }

    // Criterion 4: a refusal or a lost daemon brings the card back with the answer still chosen
    // and the reason under it.
    void aRefusalBringsTheCardBack() {
        for (const bool transport : {false, true}) {
            start(fixture());
            TeamPage page(teams_.get(), "7", "/work/shop");
            page.resize(900, 700);
            page.show();
            QVERIFY(QTest::qWaitForWindowExposed(&page));
            daemon_.hold = true;
            const QString reason = transport ? QStringLiteral("FaifoEngine is not reachable.")
                                             : QStringLiteral("The decision is already answered.");
            daemon_.answers.insert("team.decisions.answer_batch",
                                   {{"ok", false}, {"error_message", reason}});
            choices(page).at(1)->click();
            page.findChild<faifo::Button*>("teamDecisionSubmitAll")->click();
            QTRY_VERIFY(!page.findChild<QFrame*>("teamDecision_D-1"));
            daemon_.deliver();
            QCOMPARE(teams_->team("7")->value("open_decisions").toInt(), 1);
            QTRY_VERIFY(page.findChild<QFrame*>("teamDecision_D-1"));
            for (faifo::Choice* choice : choices(page))
                QVERIFY(choice->isEnabled());
            QVERIFY(choices(page).at(1)->isChecked());
            QCOMPARE(decisionStatus(page)->text(), reason);
            QVERIFY(decisionStatus(page)->isVisibleTo(&page));
            // It can be sent again, and the old reason goes.
            page.findChild<faifo::Button*>("teamDecisionSubmitAll")->click();
            QCOMPARE(daemon_.count("team.decisions.answer_batch"), 2);
            QVERIFY(teams_->decisionRefusal("7").isEmpty());
        }
    }

    // While one answer is on its way, another decision is answered on its own; each comes back
    // or goes by its own reply.
    void anotherDecisionIsAnsweredMeanwhile() {
        QJsonObject team = fixture();
        QJsonArray decisions = team.value("decisions").toArray();
        QJsonObject second = decisions.first().toObject();
        second.insert("id", "D-2");
        second.insert("question", "Ship on Friday?");
        decisions.append(second);
        team.insert("decisions", decisions);
        team.insert("open_decisions", 2);
        start(team);
        TeamPage page(teams_.get(), "7", "/work/shop");
        daemon_.hold = true;
        daemon_.answers.insert("team.decisions.answer_batch",
                               {{"ok", false}, {"error_message", "Try again."}});
        choices(page).first()->click();
        page.findChild<faifo::Button*>("teamDecisionSubmitAll")->click();
        QTRY_VERIFY(!page.findChild<QFrame*>("teamDecision_D-1"));
        QCOMPARE(teams_->team("7")->value("open_decisions").toInt(), 1);
        auto* card = page.findChild<QFrame*>("teamDecision_D-2");
        QVERIFY(card);
        daemon_.answers.insert("team.decisions.answer_batch",
                               {{"ok", true}, {"accepted", QJsonArray{"D-2"}}});
        card->findChild<faifo::Choice*>("teamDecisionChoice")->click();
        auto* submit = page.findChild<faifo::Button*>("teamDecisionSubmitAll");
        QVERIFY(submit->isEnabled());
        submit->click();
        QCOMPARE(daemon_.count("team.decisions.answer_batch"), 2);
        const auto sent = daemon_.lastAnswers();
        QCOMPARE(sent.size(), 1);
        QCOMPARE(sent.first().toObject().value("decision_id").toString(), "D-2");
        QCOMPARE(teams_->team("7")->value("open_decisions").toInt(), 0);
        daemon_.deliver();
        QTRY_VERIFY(page.findChild<QFrame*>("teamDecision_D-1"));
        QVERIFY(!page.findChild<QFrame*>("teamDecision_D-2"));
        QCOMPARE(decisionStatus(page)->text(), QStringLiteral("Try again."));
    }

    void aPartialRefusalKeepsTheDraftAndErrorAcrossARebuild() {
        start(fixture());
        TeamPage page(teams_.get(), "7", "/work/shop");
        daemon_.answers.insert(
            "team.decisions.answer_batch",
            {{"ok", true},
             {"accepted", QJsonArray{}},
             {"rejected",
              QJsonArray{QJsonObject{{"decision_id", "D-1"}, {"error_message", "Try again."}}}}});
        choices(page).at(0)->click();
        page.findChild<faifo::Button*>("teamDecisionSubmitAll")->click();
        QTRY_VERIFY(decisionStatus(page) && decisionStatus(page)->text() == "Try again.");

        QJsonObject next = fixture(5);
        auto decisions = next.value("decisions").toArray();
        auto decision = decisions.at(0).toObject();
        decision.insert("context", "Updated context.");
        decisions.replace(0, decision);
        next.insert("decisions", decisions);
        const QPointer<QLabel> old = decisionStatus(page);
        teams_->applyEvent("team.changed", {{"team", next}});
        QTRY_VERIFY(old.isNull());
        QTRY_VERIFY(decisionStatus(page) && decisionStatus(page)->text() == "Try again.");
        QVERIFY(choices(page).at(0)->isChecked());
    }

    // The leader's choice: after the limit the control says it is still waiting and stays
    // pending; the answer still ends it.
    void aSlowAnswerSaysItIsStillWaiting() {
        start(fixture(1, true, true));
        teams_->commands()->setStillWaitingForTesting(50);
        TeamPage page(teams_.get(), "7", "/work/shop");
        page.resize(900, 700);
        page.show();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        daemon_.hold = true;
        // The answers are chosen when the requests are sent, delivered at the end.
        daemon_.answers.insert("team.update", {{"ok", true}, {"team", fixture(2, false, true)}});
        daemon_.answers.insert("team.decisions.answer_batch",
                               {{"ok", false}, {"error_message", "No."}});
        auto* banner = page.findChild<faifo::Banner*>("teamPausedBanner");
        QVERIFY(banner);
        auto* resume = banner->action();
        QVERIFY(resume);
        QCOMPARE(resume->text(), QStringLiteral("Resume"));
        resume->click();
        QVERIFY(pressed(resume) && !resume->isEnabled());
        QTRY_COMPARE(resume->text(), QStringLiteral("Still waiting…"));
        QVERIFY(!resume->isEnabled());
        QVERIFY(teams_->commands()->isWaitingLong(TeamCommands::key("7", "paused")));
        QVERIFY(page.findChild<QFrame*>("teamDecision_D-1"));
        QVERIFY(!choices(page).isEmpty());
        faifo::Choice* stripe = choices(page).at(0);
        stripe->click();
        auto* submit = page.findChild<faifo::Button*>("teamDecisionSubmitAll");
        QVERIFY(submit);
        QVERIFY(submit->isEnabled());
        submit->click();
        // Its card is gone; the page says that the answer is still on its way.
        const auto waiting = [&page] {
            return page.findChild<QLabel*>("teamDecisionStillWaiting");
        };
        QTRY_VERIFY(waiting() && waiting()->isVisibleTo(&page));
        QVERIFY(waiting()->text().startsWith("Still waiting"));
        QVERIFY(!page.findChild<QFrame*>("teamDecision_D-1"));

        // The pause in the page's menu waits for the same command.
        QAction pause("Pause automatic turns");
        teams_->commands()->bind(&pause, TeamCommands::key("7", "paused"));
        QVERIFY(!pause.isEnabled());
        QVERIFY(pause.text().endsWith("(still waiting)"));

        daemon_.deliver();
        QTRY_VERIFY(!page.findChild<faifo::Banner*>("teamPausedBanner"));
        QVERIFY(pause.isEnabled());
        QCOMPARE(pause.text(), QStringLiteral("Pause automatic turns"));
        QTRY_VERIFY(decisionStatus(page));
        QCOMPARE(decisionStatus(page)->text(), QStringLiteral("No."));
        QTRY_VERIFY(!waiting());
        QCOMPARE(daemon_.count("team.update"), 1);
    }

    // Criterion 7 in a dialog: Save of the automatic turns waits for the daemon, sent once.
    void aDialogsActionIsSentOnce() {
        start(fixture());
        QWidget window;
        window.resize(900, 700);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        daemon_.hold = true;
        QPointer<faifo::Dialog> dialog =
            TeamTurnBudgetForm::present(&window, teams_.get(), *teams_->team("7"));
        auto* form = dialog->findChild<TeamTurnBudgetForm*>();
        form->budgetField()->setText("80");
        auto* save = dialog->findChild<faifo::Button*>("teamTurnBudgetSave");
        save->click();
        QVERIFY(pressed(save) && !save->isEnabled());
        save->click();
        QTest::keyClick(form->budgetField(), Qt::Key_Return);
        QCOMPARE(daemon_.count("team.update"), 1);
        daemon_.deliver();
        QTRY_VERIFY(!dialog || !dialog->isOpen());
    }
};

QTEST_MAIN(TeamCommandsTest)
#include "TeamCommandsTest.moc"
