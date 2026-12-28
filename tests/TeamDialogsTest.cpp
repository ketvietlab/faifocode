// #465: New team and Add a developer. The defaults, the validation, the request that is sent,
// the refused create, the Claude-only reviewer and the small window, against a fake daemon.
// Run with QT_QPA_PLATFORM=offscreen.
#include "teams/TeamDialogs.h"
#include "FaifoAppearance.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoChoice.h"
#include "FaifoDialog.h"
#include "FaifoFieldRow.h"
#include "FaifoProfile.h"
#include "FaifoSegmentedControl.h"
#include "FaifoSelect.h"
#include "FaifoStyle.h"
#include "FaifoTextArea.h"
#include "FaifoTextField.h"
#include "FaifoToggle.h"
#include "app/AgentWorktreeDialog.h"
#include "teams/TeamAgentDialog.h"
#include "teams/TeamDeveloperRows.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamFieldGrid.h"
#include "teams/TeamMenus.h"
#include "teams/TeamTurnBudget.h"
#include "ui/Theme.h"

#include <QAccessible>
#include <QApplication>
#include <QDir>
#include <QJsonArray>
#include <QLabel>
#include <QScrollArea>
#include <QScrollBar>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QtTest>

using namespace faifocode;

namespace {

QVariantMap model(const QString& provider, const QString& id, const QString& name,
                  bool isDefault = false) {
    return {{"provider", provider},
            {"model", id},
            {"displayName", name},
            {"isDefault", isDefault},
            {"defaultReasoningEffort", "medium"},
            {"supportedReasoningEfforts", QVariantList{QVariantMap{{"reasoningEffort", "low"}},
                                                       QVariantMap{{"reasoningEffort", "medium"}},
                                                       QVariantMap{{"reasoningEffort", "high"}}}}};
}

const QVariantList bothProviders{model("codex", "gpt-5", "GPT-5", true),
                                 model("claude", "opus", "Opus", true),
                                 model("claude", "sonnet", "Sonnet")};

struct FakeDaemon {
    QList<QPair<QString, QJsonObject>> sent;
    QHash<QString, QJsonObject> answers;
    TeamDirectory::Transport transport() {
        return [this](const QString& type, const QJsonObject& payload, TeamDirectory::Reply reply) {
            // Reads are not what a form sends: the list, and the global budget it starts from.
            if (type != "team.list" && type != "team.settings.get")
                sent.append({type, payload});
            const QJsonObject answer = answers.value(type, {{"ok", true}});
            reply(answer, answer.value("ok").toBool() ? QString{}
                                                      : answer.value("error_message").toString());
        };
    }
};

QJsonObject team(int developers, int reviewers = 1) {
    QJsonArray members{QJsonObject{{"session_id", "lead"}, {"role", "leader"}}};
    for (int index = 0; index < developers; ++index)
        members.append(
            QJsonObject{{"session_id", QStringLiteral("dev%1").arg(index)}, {"role", "developer"}});
    // The name is built before the JSON on purpose. With a "%1" literal in one branch of a
    // conditional inside the initializer list, AppleClang 16 and 17 at -O3 destroy that literal
    // without the null check a static QString needs, and this function crashes.
    for (int index = 1; index <= reviewers; ++index) {
        QString id = QStringLiteral("rev");
        if (index > 1)
            id += QString::number(index);
        members.append(QJsonObject{{"session_id", id}, {"role", "reviewer"}});
    }
    return {{"id", "7"}, {"name", "Shop"}, {"repository", "/repo"}, {"members", members}};
}

} // namespace

class TeamDialogsTest final : public QObject {
    Q_OBJECT

  private:
    FakeDaemon daemon_;
    std::unique_ptr<TeamDirectory> teams_;

  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        faifo::Style::install(*qApp);
        faifo::Profile::setCurrent(faifo::Profile::ketPlus());
    }

    void cleanup() { faifo::Appearance::instance().setZoom(1.0); }

    void init() {
        daemon_ = {};
        teams_ = std::make_unique<TeamDirectory>();
        teams_->setTransport(daemon_.transport());
        teams_->setAvailable(true);
    }

    // Claude leads and reviews, the other ready provider develops, two developers.
    void theDefaultsMakeATeamOfFour() {
        NewTeamForm form(teams_.get(), "/repo", bothProviders);
        QCOMPARE(form.agent("leader").provider, QStringLiteral("claude"));
        QCOMPARE(form.agent("leader").model, QStringLiteral("opus"));
        QCOMPARE(form.agent("leader").effort, QStringLiteral("high"));
        QCOMPARE(form.agent("developer").provider, QStringLiteral("codex"));
        QCOMPARE(form.agent("reviewer").provider, QStringLiteral("claude"));
        QCOMPARE(form.memberCount(), 4);
        QCOMPARE(form.agentButton("leader")->text(), QStringLiteral("Claude · Opus · high  ▾"));
        QVERIFY(form.hint().isEmpty());
        QCOMPARE(form.findChild<faifo::SegmentedControl*>("teamMerges")->currentIndex(), 0);
        QVERIFY(form.findChild<faifo::Checkbox*>("teamLeaderWritesRequirements")->isChecked());
        QVERIFY(!form.findChild<faifo::Checkbox*>("teamPlanningFirst")->isChecked());
        QVERIFY(!form.payload().value("planning").toBool(true));
        QSignalSpy counted(&form, &NewTeamForm::memberCountChanged);
        form.developerCount()->setCurrentIndex(4);
        QCOMPARE(counted.last().first().toInt(), 7);
    }

    void oneProviderRunsEverythingAndSaysSo() {
        NewTeamForm claude(teams_.get(), "/repo", {model("claude", "opus", "Opus")});
        QCOMPARE(claude.agent("developer").provider, QStringLiteral("claude"));
        QVERIFY(claude.hint().contains("second provider"));
        // Without Claude there is no reviewer, and the dialog says where to set it up.
        NewTeamForm codex(teams_.get(), "/repo", {model("codex", "gpt-5", "GPT-5")});
        codex.nameField()->setText("Shop");
        QVERIFY(codex.agent("reviewer").isEmpty());
        QVERIFY(!codex.validate());
        QVERIFY(codex.error("reviewer").contains("Claude"));
        QVERIFY(daemon_.sent.isEmpty());
    }

    void anEmptyNameIsMarkedAndNothingIsSent() {
        NewTeamForm form(teams_.get(), "/repo", bothProviders);
        form.nameField()->setText("   ");
        form.submit({});
        QVERIFY(!form.error("name").isEmpty());
        QVERIFY(form.nameField()->isInvalid());
        QVERIFY(daemon_.sent.isEmpty());
        form.nameField()->setText("Shop");
        QVERIFY(form.error("name").isEmpty());
    }

    void createSendsOneRequestWithThePlan() {
        NewTeamForm form(teams_.get(), "/repo", bothProviders);
        form.nameField()->setText(" Shop ");
        form.goalField()->setText("Checkout in one page");
        form.findChild<faifo::TextField*>("teamIntegrationBranchField")->setText("team/shop");
        form.findChild<faifo::SegmentedControl*>("teamMerges")->setCurrentIndex(1);
        form.findChild<faifo::Checkbox*>("teamPlanningFirst")->setChecked(true);
        // Workspace unless chosen; the help says what the choice means.
        auto* permissions = form.findChild<faifo::Select*>("teamPermissions");
        QCOMPARE(permissions->currentData().toString(), QStringLiteral("ask"));
        QCOMPARE(form.payload().value("execution_policy").toString(), QStringLiteral("ask"));
        QVERIFY(!form.payload().value("risk_acknowledged").toBool());
        permissions->setCurrentIndex(2);
        QCOMPARE(permissions->currentText(), QStringLiteral("Full access"));
        form.developerCount()->setCurrentIndex(2);
        form.setAgent("developer", {"codex", "gpt-5", "high"});
        daemon_.answers.insert(
            "team.create", {{"ok", true}, {"team", QJsonObject{{"id", "9"}, {"name", "Shop"}}}});
        QJsonObject created;
        form.submit([&](const QJsonObject& team) { created = team; });
        QCOMPARE(daemon_.sent.size(), 1);
        const QJsonObject sent = daemon_.sent.first().second;
        QCOMPARE(daemon_.sent.first().first, QStringLiteral("team.create"));
        QCOMPARE(sent.value("repository").toString(), QStringLiteral("/repo"));
        QCOMPARE(sent.value("name").toString(), QStringLiteral("Shop"));
        QCOMPARE(sent.value("goal").toString(), QStringLiteral("Checkout in one page"));
        QCOMPARE(sent.value("integration_branch").toString(), QStringLiteral("team/shop"));
        QCOMPARE(sent.value("merge_policy").toString(), QStringLiteral("user"));
        QCOMPARE(sent.value("execution_policy").toString(), QStringLiteral("full"));
        QVERIFY(sent.value("risk_acknowledged").toBool());
        QVERIFY(sent.value("leader_writes_requirements").toBool());
        QVERIFY(sent.value("planning").toBool());
        QVERIFY(!sent.contains("planning_mode"));
        const QJsonObject plan = sent.value("plan").toObject();
        QCOMPARE(plan.value("developers").toObject().value("count").toInt(), 3);
        QCOMPARE(plan.value("developers").toObject().value("effort").toString(),
                 QStringLiteral("high"));
        QCOMPARE(plan.value("leader").toObject().value("provider").toString(),
                 QStringLiteral("claude"));
        QCOMPARE(plan.value("reviewer").toObject().value("model").toString(),
                 QStringLiteral("opus"));
        QCOMPARE(created.value("id").toString(), QStringLiteral("9"));
        QVERIFY(teams_->team("9"));
    }

    void managedPlanningIsAnExplicitOptIn() {
        NewTeamForm form(teams_.get(), "/repo", bothProviders);
        teams_->setPlanningSupported(true);
        auto* planning = form.findChild<faifo::Checkbox*>("teamPlanningFirst");
        QVERIFY(!planning->isChecked());
        QCOMPARE(form.payload().value("planning_mode").toString(), "rounds");
        QVERIFY(!form.payload().value("planning").toBool());
        planning->setChecked(true);
        QVERIFY(form.payload().value("planning").toBool());
        teams_->setPlanningSupported(false);
        QVERIFY(!form.payload().contains("planning_mode"));
        QVERIFY(planning->isChecked());
        // An engine that plans by pull request gets that mode, before the document.
        teams_->setPlanDocumentSupported(true);
        QCOMPARE(form.payload().value("planning_mode").toString(), "document");
        teams_->setPlanPullRequestSupported(true);
        QCOMPARE(form.payload().value("planning_mode").toString(), "pull_request");
        QVERIFY(planning->accessibleDescription().contains("merge the plan"));
    }

    // ADR 0114, open point 2: the form starts from Settings → Teams, sends the team's own
    // budget, and refuses one out of range in words before anything is sent.
    void theBudgetStartsFromTheGlobalValue() {
        daemon_.answers.insert("team.settings.get",
                               {{"ok", true}, {"settings", QJsonObject{{"turn_budget", 70}}}});
        NewTeamForm form(teams_.get(), "/repo", bothProviders);
        QCOMPARE(form.budgetField()->text(), QStringLiteral("70"));
        QCOMPARE(form.payload().value("turn_budget").toInt(), 70);
        form.nameField()->setText("Shop");
        for (const QString& bad : {"4", "201", "7.5", "", "forty"}) {
            form.budgetField()->setText(bad);
            QVERIFY(!form.validate());
            QCOMPARE(form.error("turn_budget"),
                     QStringLiteral("Automatic turns are a whole number from 5 to 200."));
            QVERIFY(form.budgetField()->isInvalid());
        }
        form.submit({});
        QCOMPARE(daemon_.sent.size(), 0);
        form.budgetField()->setText("12");
        daemon_.answers.insert(
            "team.create", {{"ok", true}, {"team", QJsonObject{{"id", "9"}, {"name", "Shop"}}}});
        form.submit({});
        QCOMPARE(daemon_.sent.size(), 1);
        QCOMPARE(daemon_.sent.first().second.value("turn_budget").toInt(), 12);
        QVERIFY(!form.budgetField()->isInvalid());
        // A daemon without team settings: the standard 40.
        daemon_.answers.insert("team.settings.get", {{"ok", false}, {"error_message", "unknown"}});
        NewTeamForm older(teams_.get(), "/repo", bothProviders);
        QCOMPARE(older.budgetField()->text(), QStringLiteral("40"));
    }

    // A team without a limit: the global value fills the form, and the running team's dialog
    // turns it on and off.
    void aTeamCanHaveNoLimit() {
        daemon_.answers.insert("team.settings.get",
                               {{"ok", true}, {"settings", QJsonObject{{"turn_budget", 0}}}});
        NewTeamForm form(teams_.get(), "/repo", bothProviders);
        QVERIFY(form.budgetInput()->noLimit()->isChecked());
        QCOMPARE(form.payload().value("turn_budget").toInt(-1), 0);
        form.nameField()->setText("Shop");
        QVERIFY(form.validate());
        form.budgetInput()->noLimit()->click();
        QCOMPARE(form.payload().value("turn_budget").toInt(-1), 40);

        QJsonObject running{{"id", "7"},         {"name", "Shop"},
                            {"turn_budget", 40}, {"automatic_turns", 40},
                            {"paused", true},    {"paused_reason", "budget"}};
        TeamTurnBudgetForm limited(teams_.get(), running);
        limited.input()->noLimit()->click();
        bool saved = false;
        limited.submit([&] { saved = true; });
        QVERIFY(saved);
        QCOMPARE(daemon_.sent.last().second, (QJsonObject{{"team_id", "7"}, {"turn_budget", 0}}));

        running.insert("turn_budget", 0);
        running.insert("automatic_turns", 312);
        QCOMPARE(team_budget::usage(running), QStringLiteral("312 automatic turns used, no limit"));
        TeamTurnBudgetForm unlimited(teams_.get(), running);
        QVERIFY(unlimited.input()->noLimit()->isChecked());
        unlimited.input()->noLimit()->click();
        unlimited.budgetField()->setText("80");
        unlimited.submit([] {});
        QCOMPARE(daemon_.sent.last().second, (QJsonObject{{"team_id", "7"}, {"turn_budget", 80}}));
    }

    // The field in both themes, inside the dialog. FAIFOCODE_TEAM_BUDGET_CAPTURE (a folder)
    // saves the form beside the mock's.
    void theBudgetFieldFitsInBothThemes_data() {
        QTest::addColumn<bool>("dark");
        QTest::newRow("light") << false;
        QTest::newRow("dark") << true;
    }
    void theBudgetFieldFitsInBothThemes() {
#if defined(Q_OS_WIN)
        QSKIP("Text metrics with Windows fonts differ from the layout this test was written for; "
              "check on a real Windows desktop");
#endif
        QFETCH(bool, dark);
        ThemeManager theme(*qApp);
        theme.setMode(dark ? ThemeManager::Mode::Dark : ThemeManager::Mode::Light);
        QWidget window;
        window.resize(1440, 900);
        window.show();
        faifo::Dialog* dialog = NewTeamForm::present(&window, teams_.get(), "/repo", bothProviders);
        auto* form = dialog->findChild<NewTeamForm*>();
        QTRY_VERIFY(form->budgetField()->isVisible());
        // Below the review settings the form scrolls to it.
        dialog->findChild<QScrollArea*>("teamDialogScroll")
            ->ensureWidgetVisible(form->budgetField());
        QTRY_VERIFY(dialog->card()->geometry().contains(
            QRect(form->budgetField()->mapTo(dialog->card(), QPoint()), form->budgetField()->size())
                .translated(dialog->card()->pos())));
        const QString capture = qEnvironmentVariable("FAIFOCODE_TEAM_BUDGET_CAPTURE");
        if (!capture.isEmpty())
            QVERIFY(window.grab().save(capture + "/app-new-team-" +
                                       (dark ? QStringLiteral("dark") : QStringLiteral("light")) +
                                       ".png"));
        dialog->reject();
    }

    // A running team's budget: checked in words, sent as team.update, the daemon's refusal
    // shown on the field.
    void aTeamsBudgetChangesWhileItRuns() {
        const QJsonObject running{{"id", "7"},         {"name", "Shop"},
                                  {"turn_budget", 40}, {"automatic_turns", 40},
                                  {"paused", true},    {"paused_reason", "budget"}};
        QCOMPARE(team_budget::usage(running), QStringLiteral("40 of 40 automatic turns used"));
        TeamTurnBudgetForm form(teams_.get(), running);
        QCOMPARE(form.budgetField()->text(), QStringLiteral("40"));
        bool saved = false;
        form.budgetField()->setText("300");
        form.submit([&] { saved = true; });
        QVERIFY(!saved);
        QCOMPARE(form.error(), QStringLiteral("Automatic turns are a whole number from 5 to 200."));
        QCOMPARE(daemon_.sent.size(), 0);
        form.budgetField()->setText("60");
        form.submit([&] { saved = true; });
        QVERIFY(saved);
        QCOMPARE(daemon_.sent.size(), 1);
        QCOMPARE(daemon_.sent.first().first, QStringLiteral("team.update"));
        QCOMPARE(daemon_.sent.first().second, (QJsonObject{{"team_id", "7"}, {"turn_budget", 60}}));
        daemon_.answers.insert("team.update", {{"ok", false},
                                               {"error_code", "stale_team"},
                                               {"error_message", "The team changed meanwhile."}});
        saved = false;
        form.budgetField()->setText("80");
        form.submit([&] { saved = true; });
        QVERIFY(!saved);
        QCOMPARE(form.error(), QStringLiteral("The team changed meanwhile."));
    }

    // A refusal keeps what was typed and shows the error at the role it names.
    void aRefusedCreateStaysOpenWithTheError() {
        faifo::Dialog* dialog = nullptr;
        QWidget window;
        window.resize(1024, 640);
        window.show();
        dialog = NewTeamForm::present(&window, teams_.get(), "/repo", bothProviders);
        auto* form = dialog->findChild<NewTeamForm*>();
        form->nameField()->setText("Shop");
        daemon_.answers.insert("team.create", {{"ok", false},
                                               {"error_code", "provider_unavailable"},
                                               {"error_message", "Sign in to Codex first."},
                                               {"role", "developer"}});
        dialog->findChild<faifo::Button*>("teamCreateButton")->click();
        QCOMPARE(daemon_.sent.size(), 1);
        QVERIFY(dialog->isOpen());
        QCOMPARE(form->error("developer"), QStringLiteral("Sign in to Codex first."));
        QCOMPARE(form->nameField()->text(), QStringLiteral("Shop"));
        QVERIFY(!teams_->teams().size());
        // A name refusal lands on the name.
        daemon_.answers.insert(
            "team.create", {{"ok", false},
                            {"error_code", "invalid_payload"},
                            {"error_message", "The name of The team is longer than 120 bytes."}});
        dialog->findChild<faifo::Button*>("teamCreateButton")->click();
        QVERIFY(!form->error("name").isEmpty());
        QVERIFY(form->error("developer").isEmpty());
        dialog->reject();
    }

    void theReviewerChoosesCodexOnlyWithFullAccess() {
        // faifocode#295: without Full access Codex is listed, disabled, and Claude is kept.
        TeamAgentChooser chooser(bothProviders, {"codex", "gpt-5", {}}, AgentChoice::reviewer);
        QCOMPARE(chooser.providers()->count(), 2);
        QCOMPARE(chooser.providers()->currentData().toString(), QStringLiteral("claude"));
        QVERIFY(!chooser.providers()->isEnabled());
        QVERIFY(chooser.hasChoice());
        const auto* items = qobject_cast<QStandardItemModel*>(chooser.providers()->model());
        QVERIFY(items);
        QVERIFY(!items->item(chooser.providers()->findData("codex"))->isEnabled());
        // With Full access Codex can be chosen.
        TeamAgentChooser full(bothProviders, {"codex", "gpt-5", {}},
                              AgentChoice::fullAccessReviewer);
        QCOMPARE(full.providers()->count(), 2);
        QVERIFY(full.providers()->isEnabled());
        QCOMPARE(full.agent().provider, QStringLiteral("codex"));
    }

    void theReviewerChoosesClaudeOnly() {
        TeamAgentChooser chooser(bothProviders, {"claude", "opus", "medium"},
                                 AgentChoice::reviewer);
        QCOMPARE(chooser.providers()->count(), 2);
        QCOMPARE(chooser.providers()->currentData().toString(), QStringLiteral("claude"));
        QVERIFY(!chooser.providers()->isEnabled());
        QCOMPARE(chooser.modelSelect()->count(), 2);
        chooser.modelSelect()->setCurrentIndex(1);
        QCOMPARE(chooser.agent().model, QStringLiteral("sonnet"));
        QCOMPARE(chooser.agent().effort, QStringLiteral("medium"));
        // Another role offers every ready provider.
        TeamAgentChooser open(bothProviders, {"claude", "opus", {}});
        QCOMPARE(open.providers()->count(), 2);
        open.providers()->setCurrentIndex(open.providers()->findData("codex"));
        QCOMPARE(open.agent().model, QStringLiteral("gpt-5"));
    }

    // T-12: the provider is a select with its label above, company first; the model and effort
    // selects follow it, each the dialog's width.
    void theProviderIsASelectAboveModelAndEffort() {
        TeamAgentChooser chooser(bothProviders, {"claude", "opus", {}});
        chooser.resize(420, chooser.sizeHint().height());
        chooser.show();
        QVERIFY(QTest::qWaitForWindowExposed(&chooser));
        QCOMPARE(chooser.providers()->itemText(chooser.providers()->findData("claude")),
                 QStringLiteral("Anthropic \u2013 Claude"));
        QCOMPARE(chooser.providers()->itemText(chooser.providers()->findData("codex")),
                 QStringLiteral("OpenAI \u2013 Codex"));
        const auto rows = chooser.findChildren<faifo::FieldRow*>();
        QCOMPARE(rows.size(), 3);
        for (const faifo::FieldRow* row : rows)
            QVERIFY(row->isStacked());
        const QRect provider(chooser.providers()->mapTo(&chooser, QPoint{}),
                             chooser.providers()->size());
        const QPoint model = chooser.modelSelect()->mapTo(&chooser, QPoint{});
        const QPoint effort =
            chooser.findChild<QWidget*>("teamAgentEffort")->mapTo(&chooser, QPoint{});
        QVERIFY(provider.width() > chooser.width() * 0.8);
        QVERIFY(model.y() > provider.bottom());
        QVERIFY(effort.y() > model.y());
        QCOMPARE(effort.x(), model.x());
    }

    // At 1024 x 640 the card stays inside the window and its buttons stay reachable.
    void theDialogFitsASmallWindow() {
        QWidget window;
        window.resize(1024, 640);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* dialog = NewTeamForm::present(&window, teams_.get(), "/repo", bothProviders);
        QApplication::processEvents();
        const QRect card = dialog->card()->geometry();
        QVERIFY2(card.bottom() <= window.height() && card.top() >= 0,
                 qPrintable(QStringLiteral("card %1..%2").arg(card.top()).arg(card.bottom())));
        auto* create = dialog->findChild<faifo::Button*>("teamCreateButton");
        QVERIFY(create->isVisible());
        QCOMPARE(create->text(), QStringLiteral("Create with 4 members"));
        QVERIFY(dialog->findChild<QWidget*>("teamDialogScroll"));
        dialog->reject();
    }

    // In a narrow window the card is narrower than its 900 px: the form follows it instead of
    // keeping its width behind the card's edge, where the labels were cut off.
    void theFormFollowsANarrowCard() {
        QWidget window;
        window.resize(480, 640);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* dialog = NewTeamForm::present(&window, teams_.get(), "/repo", bothProviders);
        QApplication::processEvents();
        auto* scroll = dialog->findChild<QScrollArea*>("teamDialogScroll");
        auto* form = dialog->findChild<NewTeamForm*>();
        QStringList widest;
        for (const QWidget* child : form->findChildren<QWidget*>(Qt::FindDirectChildrenOnly))
            widest.append(
                QStringLiteral("%1/%2=%3")
                    .arg(QString::fromLatin1(child->metaObject()->className()), child->objectName())
                    .arg(child->minimumSizeHint().width()));
        QTRY_VERIFY2(form->width() <= scroll->viewport()->width(),
                     qPrintable(QStringLiteral("form %1 > viewport %2: %3")
                                    .arg(form->width())
                                    .arg(scroll->viewport()->width())
                                    .arg(widest.join(QLatin1Char(' ')))));
        QVERIFY(dialog->card()->geometry().right() <= window.width());
        // The count and the developers' agent both end inside the form.
        const QWidget* count = form->developerCount();
        const QWidget* agent = form->agentButton("developer");
        QVERIFY(count->mapTo(form, count->rect().bottomRight()).x() < form->width());
        QVERIFY(agent->mapTo(form, agent->rect().bottomRight()).x() < form->width());
        if (qEnvironmentVariableIsSet("FAIFOCODE_TEST_GRAB"))
            window.grab().save(qEnvironmentVariable("FAIFOCODE_TEST_GRAB"));
        dialog->reject();

        // A window with room keeps them side by side.
        QWidget wide;
        wide.resize(1024, 640);
        wide.show();
        QVERIFY(QTest::qWaitForWindowExposed(&wide));
        auto* roomy = NewTeamForm::present(&wide, teams_.get(), "/repo", bothProviders);
        QApplication::processEvents();
        auto* roomyForm = roomy->findChild<NewTeamForm*>();
        QTRY_VERIFY(roomyForm->developerCount()->geometry().right() <
                    roomyForm->agentButton("developer")->geometry().left());
        roomy->reject();
    }

    // The same at 125 % and 150 %, where the card is narrower still and the controls wider:
    // opened narrow, zoomed while open, and while the window is resized. Every control ends
    // inside the form, and the form inside the card.
    void theFormFitsANarrowCardAtEveryZoom() {
#if defined(Q_OS_WIN)
        QSKIP("Text metrics with Windows fonts differ from the layout this test was written for; "
              "check on a real Windows desktop");
#endif
        const QVariantList longNames{
            model("codex", "gpt-6.1-super", "GPT-6.1-Super-Long-Context (recommended)", true),
            model("claude", "default", "Default (recommended) with a very long name", true)};
        const auto misfit = [](faifo::Dialog* dialog, const QString& when) -> QString {
            auto* scroll = dialog->findChild<QScrollArea*>("teamDialogScroll");
            auto* form = dialog->findChild<NewTeamForm*>();
            QString widest;
            for (const QWidget* child : form->findChildren<QWidget*>())
                if (child->minimumSizeHint().width() >= scroll->viewport()->width() ||
                    child->minimumWidth() >= scroll->viewport()->width())
                    widest += QStringLiteral(" %1/%2=%3")
                                  .arg(QString::fromLatin1(child->metaObject()->className()),
                                       child->objectName())
                                  .arg(child->minimumSizeHint().width());
            if (form->width() > scroll->viewport()->width())
                return (QStringLiteral("%1: form %2 > viewport %3 (needs %4, scroll %5, card %6)") +
                        widest)
                    .arg(when)
                    .arg(form->width())
                    .arg(scroll->viewport()->width())
                    .arg(form->minimumSizeHint().width())
                    .arg(scroll->width())
                    .arg(dialog->card()->width());
            for (const TeamField* field : form->findChildren<TeamField*>()) {
                const QWidget* control = field->control();
                if (control->mapTo(form, control->rect().bottomRight()).x() >= form->width())
                    return QStringLiteral("%1: a control ends outside the form").arg(when);
            }
            // A label that wraps gets every line of it, not only the first.
            const auto* requirements =
                form->findChild<faifo::Checkbox*>("teamLeaderWritesRequirements");
            if (requirements->height() < requirements->heightForWidth(requirements->width()))
                return QStringLiteral("%1: the requirements label is cut off (%2 < %3)")
                    .arg(when)
                    .arg(requirements->height())
                    .arg(requirements->heightForWidth(requirements->width()));
            const auto* minor = form->findChild<faifo::Checkbox*>("teamReviewDeveloperFixesMinor");
            if (minor->height() < minor->heightForWidth(minor->width()))
                return QStringLiteral("%1: the minor findings label is cut off (%2 < %3)")
                    .arg(when)
                    .arg(minor->height())
                    .arg(minor->heightForWidth(minor->width()));
            const auto* notice = form->findChild<faifo::Banner*>("teamEnterpriseNotice");
            for (const QLabel* label : notice->findChildren<QLabel*>())
                if (label->wordWrap() && label->height() < label->heightForWidth(label->width()))
                    return QStringLiteral("%1: the notice is cut off (%2 < %3)")
                        .arg(when)
                        .arg(label->height())
                        .arg(label->heightForWidth(label->width()));
            const QRect card = dialog->card()->geometry();
            if (card.left() < 0 || card.right() >= dialog->parentWidget()->width())
                return QStringLiteral("%1: the card leaves the window").arg(when);
            return {};
        };
        const auto settled = [&](faifo::Dialog* dialog, const QString& when) {
            QString problem;
            // The card is placed again after a resize or a zoom; give it a moment.
            for (int attempt = 0; attempt < 20; ++attempt) {
                QTest::qWait(25);
                problem = misfit(dialog, when);
                if (problem.isEmpty())
                    break;
            }
            return problem;
        };
        QStringList problems;
        for (const qreal zoom : {1.0, 1.25, 1.5}) {
            faifo::Appearance::instance().setZoom(zoom);
            QWidget window;
            window.resize(480, 640);
            window.show();
            QVERIFY(QTest::qWaitForWindowExposed(&window));
            auto* dialog = NewTeamForm::present(&window, teams_.get(), "/repo", longNames);
            problems << settled(dialog, QStringLiteral("opened at %1").arg(zoom));
            for (const int width : {1024, 480, 640, 480}) {
                window.resize(width, 640);
                problems << settled(dialog, QStringLiteral("%1 px at %2").arg(width).arg(zoom));
            }
            dialog->reject();
        }
        faifo::Appearance::instance().setZoom(1.0);
        QWidget window;
        window.resize(480, 640);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* dialog = NewTeamForm::present(&window, teams_.get(), "/repo", bothProviders);
        for (const qreal zoom : {1.25, 1.5, 1.25, 1.0}) {
            faifo::Appearance::instance().setZoom(zoom);
            problems << settled(dialog, QStringLiteral("zoomed to %1 while open").arg(zoom));
        }
        // With room again the compound controls return side by side.
        window.resize(1024, 640);
        auto* form = dialog->findChild<NewTeamForm*>();
        QTRY_VERIFY(form->developerCount()->geometry().right() <
                    form->agentButton("developer")->geometry().left());
        dialog->reject();
        problems.removeAll(QString{});
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QLatin1Char('\n'))));
    }

    // What a team costs stands above every field, for a screen reader too, and stops nothing:
    // Create sends the team without anything to acknowledge.
    void theNoticeSaysWhatATeamIsForAndStopsNothing() {
        QWidget window;
        window.resize(1024, 640);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* dialog = NewTeamForm::present(&window, teams_.get(), "/repo", bothProviders);
        auto* form = dialog->findChild<NewTeamForm*>();
        const auto notices = form->findChildren<faifo::Banner*>("teamEnterpriseNotice");
        QCOMPARE(notices.size(), 1);
        faifo::Banner* notice = notices.first();
        QCOMPARE(notice->tone(), faifo::BannerTone::Warning);
        QVERIFY(notice->title().contains("enterprise-scale"));
        for (const char* said : {"time and tokens", "small or quick task", "one conversation"})
            QVERIFY2(notice->message().contains(QLatin1String(said)), said);
        QTRY_VERIFY(notice->isVisible());
        QTRY_VERIFY(notice->geometry().bottom() < form->nameField()->mapTo(form, QPoint{}).y());
        // Seen on opening, before any scrolling, and there is nothing to close it with.
        auto* scroll = dialog->findChild<QScrollArea*>("teamDialogScroll");
        QTRY_VERIFY(scroll->viewport()->rect().contains(
            QRect(notice->mapTo(scroll->viewport(), QPoint{}), notice->size())));
        QVERIFY(!notice->action());
        QAccessibleInterface* spoken = QAccessible::queryAccessibleInterface(notice);
        QVERIFY(spoken);
        QCOMPARE(spoken->text(QAccessible::Name), notice->title());
        QCOMPARE(spoken->text(QAccessible::Description), notice->message());
        QVERIFY(!spoken->state().invisible);

        form->nameField()->setText("Checkout");
        auto* create = dialog->findChild<faifo::Button*>("teamCreateButton");
        QVERIFY(create->isEnabled());
        create->click();
        QCOMPARE(daemon_.sent.size(), 1);
        QCOMPARE(daemon_.sent.first().first, QStringLiteral("team.create"));
    }

    // A long model name elides inside its button instead of widening the form past the card.
    void longModelNamesStayInsideTheCard() {
        const QVariantList longNames{
            model("codex", "gpt-6.1-super", "GPT-6.1-Super-Long-Context (recommended)", true),
            model("claude", "default", "Default (recommended) with a very long name", true)};
        QWidget window;
        window.resize(1024, 640);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* dialog = NewTeamForm::present(&window, teams_.get(), "/repo", longNames);
        QApplication::processEvents();
        auto* scroll = dialog->findChild<QScrollArea*>("teamDialogScroll");
        QVERIFY(scroll);
        auto* form = dialog->findChild<NewTeamForm*>();
        QTRY_VERIFY2(form->width() <= scroll->viewport()->width(),
                     qPrintable(QStringLiteral("form %1 > viewport %2")
                                    .arg(form->width())
                                    .arg(scroll->viewport()->width())));
        for (const QString& role : {"leader", "developer", "reviewer"}) {
            faifo::Button* button = form->agentButton(role);
            QVERIFY(button->geometry().right() < form->width());
            QVERIFY(button->toolTip().contains(QStringLiteral("recommended")));
            QVERIFY(button->sizeHint().width() <= button->width() + 1);
        }
        dialog->reject();
    }

    // T-23: two or three reviewers go as "reviewers", all on the reviewer's agent.
    void aTeamIsCreatedWithSeveralReviewers() {
        NewTeamForm form(teams_.get(), "/repo", bothProviders);
        auto* count = form.findChild<faifo::Select*>("teamReviewerCount");
        QVERIFY(count);
        QCOMPARE(count->currentIndex(), 1);
        const int members = form.memberCount();
        count->setCurrentIndex(2);
        QCOMPARE(form.memberCount(), members + 1);
        const QJsonObject plan = form.payload().value("plan").toObject();
        QVERIFY(!plan.contains("reviewer"));
        const QJsonArray reviewers = plan.value("reviewers").toArray();
        QCOMPARE(reviewers.size(), 2);
        for (const auto& value : reviewers)
            QCOMPARE(value.toObject().value("provider").toString(), QStringLiteral("claude"));
        // Three is the most.
        QCOMPARE(count->count(), 4);
        QCOMPARE(count->itemText(3), QStringLiteral("3"));
        count->setCurrentIndex(3);
        QCOMPARE(form.memberCount(), members + 2);
        QCOMPARE(form.payload().value("plan").toObject().value("reviewers").toArray().size(), 3);
        count->setCurrentIndex(1);
        QVERIFY(form.payload().value("plan").toObject().contains("reviewer"));
    }

    // No reviewer: the leader reviews. The plan names none, the reviewer's agent is not
    // chosen, and a leader that could not review is refused on its row before asking.
    void aTeamIsCreatedWithoutAReviewer() {
        NewTeamForm form(teams_.get(), "/repo", bothProviders);
        auto* count = form.findChild<faifo::Select*>("teamReviewerCount");
        QVERIFY(count);
        const int members = form.memberCount();
        count->setCurrentIndex(0);
        QCOMPARE(form.memberCount(), members - 1);
        auto* reviewerAgent = form.findChild<QAbstractButton*>("teamAgent_reviewer");
        QVERIFY(reviewerAgent && !reviewerAgent->isEnabled());
        const QJsonObject plan = form.payload().value("plan").toObject();
        QVERIFY(!plan.contains("reviewer"));
        QVERIFY(plan.contains("reviewers"));
        QVERIFY(plan.value("reviewers").toArray().isEmpty());
        form.nameField()->setText("Shop");
        form.setAgent("leader", {"codex", "gpt-5", "high"});
        QVERIFY(!form.validate());
        QVERIFY(form.error("leader").contains("the leader reviews"));
        form.setAgent("leader", {"claude", "opus", "high"});
        QVERIFY(form.validate());
        count->setCurrentIndex(1);
        QVERIFY(reviewerAgent->isEnabled());
    }

    // T-23: Add a member's Role offers Reviewer while the team has one; the reviewer
    // has no lane, runs on Claude and may leave its name to the daemon.
    void moreReviewersAreAddedUpToThree() {
        AddMemberForm form(teams_.get(), team(3), bothProviders);
        QCOMPARE(form.role(), QStringLiteral("developer"));
        auto* second = form.findChild<faifo::Choice*>("addMemberReviewer");
        QVERIFY(second && second->isEnabled());
        second->click();
        QCOMPARE(form.role(), QStringLiteral("reviewer"));
        QVERIFY(!form.laneField()->isVisibleTo(&form));
        QCOMPARE(form.nameField()->placeholderText(), QStringLiteral("Reviewer 2"));
        QVERIFY(form.hint().isEmpty());
        form.submit({});
        QCOMPARE(daemon_.sent.size(), 1);
        QCOMPARE(daemon_.sent.first().first, QStringLiteral("team.member.add"));
        const QJsonObject sent = daemon_.sent.first().second;
        QCOMPARE(sent.value("role").toString(), QStringLiteral("reviewer"));
        QCOMPARE(sent.value("provider").toString(), QStringLiteral("claude"));
        QCOMPARE(sent.value("team_id").toString(), QStringLiteral("7"));
        QVERIFY(!sent.contains("lane"));
        QVERIFY(!sent.contains("name"));
        // Opened on Reviewer, as the team menu and the queue banner do.
        AddMemberForm preset(teams_.get(), team(3), bothProviders, QStringLiteral("reviewer"));
        QCOMPARE(preset.role(), QStringLiteral("reviewer"));
        QVERIFY(preset.findChild<faifo::Choice*>("addMemberReviewer")->isChecked());
        // Two reviewers take a third, named after it.
        AddMemberForm third(teams_.get(), team(3, 2), bothProviders, QStringLiteral("reviewer"));
        QCOMPARE(third.role(), QStringLiteral("reviewer"));
        QCOMPARE(third.nameField()->placeholderText(), QStringLiteral("Reviewer 3"));
        // Three reviewers: the choice is off and a reviewer request is not sent.
        AddMemberForm fourth(teams_.get(), team(3, 3), bothProviders, QStringLiteral("reviewer"));
        QCOMPARE(fourth.role(), QStringLiteral("developer"));
        QVERIFY(!fourth.findChild<faifo::Choice*>("addMemberReviewer")->isEnabled());
    }

    // Claude set up while Add member is open: the reviewer gets it, also in the open chooser,
    // and a developer's agent the user chose stays.
    void aNewerListReachesAddMemberAndItsChooser() {
        const QVariantList codexOnly{model("codex", "gpt-5", "GPT-5", true),
                                     model("codex", "gpt-5-mini", "GPT-5 mini")};
        QWidget window;
        window.resize(1024, 640);
        window.show();
        auto* dialog = AddMemberForm::present(&window, teams_.get(), team(2), codexOnly);
        auto* form = dialog->findChild<AddMemberForm*>();
        const TeamAgent chosen{"codex", "gpt-5-mini", "low"};
        form->setAgent(chosen);
        form->setRole(QStringLiteral("reviewer"));
        QVERIFY(form->agent("reviewer").isEmpty());
        form->findChild<faifo::Button*>("teamAgent_reviewer")->click();
        auto* use = window.findChild<faifo::Button*>("teamAgentUse");
        QVERIFY(use);
        QVERIFY(!use->isEnabled());
        form->setModels(codexOnly + bothProviders.mid(1));
        QCOMPARE(form->agent("reviewer").model, QStringLiteral("opus"));
        QVERIFY(form->findChild<faifo::Button*>("teamAgent_reviewer")->text().contains("Opus"));
        QCOMPARE(form->agent("developer"), chosen);
        QVERIFY(use->isEnabled());
        use->click();
        QCOMPARE(form->agent("reviewer").model, QStringLiteral("opus"));
        dialog->reject();
    }

    void addingADeveloperNeedsANameAndStopsAtTen() {
        AddMemberForm form(teams_.get(), team(2), bothProviders);
        QVERIFY(form.hint().contains("single reviewer"));
        form.submit({});
        QVERIFY(daemon_.sent.isEmpty());
        QVERIFY(form.nameField()->isInvalid());
        form.nameField()->setText("Payments");
        form.laneField()->setText("API");
        QVERIFY(!form.findChild<QWidget*>("developerPathsField"));
        bool added = false;
        form.submit([&] { added = true; });
        QVERIFY(added);
        const QJsonObject sent = daemon_.sent.first().second;
        QCOMPARE(daemon_.sent.first().first, QStringLiteral("team.member.add"));
        QCOMPARE(sent.value("team_id").toString(), QStringLiteral("7"));
        QCOMPARE(sent.value("name").toString(), QStringLiteral("Payments"));
        QCOMPARE(sent.value("lane").toString(), QStringLiteral("API"));
        QVERIFY(!sent.contains("paths"));
        QCOMPARE(sent.value("provider").toString(), QStringLiteral("codex"));
        // One developer: no queue hint yet.
        AddMemberForm small(teams_.get(), team(1), bothProviders);
        QVERIFY(small.hint().isEmpty());
        // Ten: the entry is disabled.
        QWidget window;
        window.resize(1024, 640);
        window.show();
        auto* dialog = AddMemberForm::present(&window, teams_.get(), team(10), bothProviders);
        auto* form5 = dialog->findChild<AddMemberForm*>();
        // T-23: ten developers and one reviewer open on Reviewer, which may be added.
        QCOMPARE(form5->role(), QStringLiteral("reviewer"));
        QVERIFY(dialog->findChild<faifo::Button*>("addMemberButton")->isEnabled());
        QVERIFY(!form5->findChild<faifo::Choice*>("addMemberDeveloper")->isEnabled());
        form5->setRole(QStringLiteral("developer"));
        QVERIFY(!dialog->findChild<faifo::Button*>("addMemberButton")->isEnabled());
        QVERIFY(form5->hint().contains("ten"));
        dialog->reject();
    }

    // T-4: Add member adds up to the room left at once: one agent, a name and a lane each, named
    // after the team's developers and editable; a name or lane the team has is refused here.
    void severalDevelopersAreAddedAtOnce() {
        QJsonObject named = team(2);
        QJsonArray members = named.value("members").toArray();
        for (qsizetype index = 1; index <= 2; ++index) {
            QJsonObject member = members.at(index).toObject();
            member.insert("name", QStringLiteral("Developer %1").arg(index));
            member.insert("lane",
                          index == 1 ? QStringLiteral("Web") : QStringLiteral("Developer 4"));
            members[index] = member;
        }
        named.insert("members", members);
        QCOMPARE(team_developers::nextNames(named, 2), (QStringList{"Developer 3", "Developer 5"}));

        QWidget window;
        window.resize(1024, 640);
        window.show();
        auto* dialog = AddMemberForm::present(&window, teams_.get(), named, bothProviders);
        auto* form = dialog->findChild<AddMemberForm*>();
        auto* add = dialog->findChild<faifo::Button*>("addMemberButton");
        faifo::Select* count = form->countSelect();
        QVERIFY(count && count->isVisibleTo(form));
        QCOMPARE(count->count(), 8); // ten developers at most, two there
        QCOMPARE(add->text(), QStringLiteral("Add"));
        // The first row keeps what the single fields held.
        form->nameField()->setText("Payments");
        count->setCurrentIndex(2);
        QCOMPARE(form->developerCount(), 3);
        QCOMPARE(add->text(), QStringLiteral("Add 3 developers"));
        QVERIFY(!form->nameField()->isVisibleTo(form));
        QVERIFY(!form->laneField()->isVisibleTo(form));
        TeamDeveloperRows* rows = form->developerRows();
        QVERIFY(rows->isVisibleTo(form));
        QCOMPARE(rows->count(), 3);
        QCOMPARE(rows->nameField(0)->text(), QStringLiteral("Payments"));
        QCOMPARE(rows->nameField(1)->text(), QStringLiteral("Developer 3"));
        QCOMPARE(rows->laneField(1)->text(), QStringLiteral("Developer 3"));
        QCOMPARE(rows->nameField(2)->text(), QStringLiteral("Developer 5"));
        QVERIFY(form->hint().contains("5 developers"));

        // A lane the team has, and a name twice, are marked and nothing is sent.
        rows->laneField(1)->setText("web");
        form->submit({});
        QVERIFY(daemon_.sent.isEmpty());
        QVERIFY(rows->laneField(1)->isInvalid());
        rows->laneField(1)->setText("Docs");
        rows->nameField(2)->setText("payments");
        form->submit({});
        QVERIFY(daemon_.sent.isEmpty());
        QVERIFY(rows->nameField(2)->isInvalid());
        rows->nameField(2)->setText("Billing");
        rows->laneField(2)->clear();

        // Fewer rows keep the ones edited.
        count->setCurrentIndex(1);
        QCOMPARE(rows->count(), 2);
        count->setCurrentIndex(2);
        QCOMPARE(rows->nameField(1)->text(), QStringLiteral("Developer 3"));
        QCOMPARE(rows->nameField(2)->text(), QStringLiteral("Developer 5"));
        rows->nameField(2)->setText("Billing");
        rows->laneField(2)->clear();

        add->click();
        QCOMPARE(daemon_.sent.size(), 1);
        QCOMPARE(daemon_.sent.first().first, QStringLiteral("team.member.add"));
        const QJsonObject sent = daemon_.sent.first().second;
        QCOMPARE(sent.value("team_id").toString(), QStringLiteral("7"));
        QCOMPARE(sent.value("provider").toString(), QStringLiteral("codex"));
        QVERIFY(!sent.contains("name") && !sent.contains("lane") && !sent.contains("paths"));
        QCOMPARE(sent.value("developers").toArray(),
                 (QJsonArray{QJsonObject{{"name", "Payments"}, {"lane", "Payments"}},
                             QJsonObject{{"name", "Developer 3"}, {"lane", "Docs"}},
                             QJsonObject{{"name", "Billing"}, {"lane", "Billing"}}}));
        dialog->reject();

        // A reviewer is added alone; nine developers leave room for one, so no count shows.
        AddMemberForm reviewer(teams_.get(), team(3), bothProviders, QStringLiteral("reviewer"));
        QVERIFY(!reviewer.countSelect()->isVisibleTo(&reviewer));
        AddMemberForm last(teams_.get(), team(9), bothProviders);
        QCOMPARE(last.countSelect()->count(), 1);
    }

    // T-89: the window lets one Add member dialog open at a time; closing it lets the next open.
    void aClosedAddMemberDialogDoesNotHoldTheNextOne() {
        const QVariantList& models = bothProviders;
        QWidget window;
        window.resize(1024, 640);
        window.show();
        QVERIFY(!agentDialogOpen(&window, QStringLiteral("addMemberDialog")));
        auto* first = AddMemberForm::present(&window, teams_.get(), team(1), models);
        QVERIFY(first);
        QVERIFY(agentDialogOpen(&window, QStringLiteral("addMemberDialog")));
        first->reject();
        QTRY_VERIFY(!agentDialogOpen(&window, QStringLiteral("addMemberDialog")));
        auto* second = AddMemberForm::present(&window, teams_.get(), team(1), models);
        QVERIFY(second);
        QVERIFY(agentDialogOpen(&window, QStringLiteral("addMemberDialog")));
        second->reject();
    }

    void deletingATeamCanDeleteItsConversations() {
        const QJsonObject team{
            {"id", "7"},
            {"name", "Ads"},
            {"members", QJsonArray{QJsonObject{{"session_id", "lead"}, {"role", "leader"}},
                                   QJsonObject{{"session_id", "dev"}, {"role", "developer"}}}}};
        QHash<QString, QVariantList> listed{
            {"/repo",
             {QVariantMap{{"id", "c-lead"}, {"sessionId", "lead"}},
              QVariantMap{{"id", "c-other"}, {"sessionId", "other"}}}},
            {"/repo-wt", {QVariantMap{{"id", "c-dev"}, {"sessionId", "dev"}}}}};
        TeamMemberConversations members = teamMemberConversations(team, listed);
        QCOMPARE(members.conversations.size(), 2);
        QVERIFY(members.conversations.contains(
            qMakePair(QStringLiteral("/repo"), QStringLiteral("c-lead"))));
        QVERIFY(members.conversations.contains(
            qMakePair(QStringLiteral("/repo-wt"), QStringLiteral("c-dev"))));
        QCOMPARE(members.running, 0);

        QWidget window;
        window.resize(1024, 640);
        window.show();
        auto* dialog = teamDeleteConfirmation(&window, team, members);
        auto* option = dialog->findChild<faifo::Checkbox*>("teamDeleteConversations");
        QVERIFY(option != nullptr);
        QVERIFY(option->isEnabled());
        QVERIFY(option->isChecked());
        QVERIFY(option->text().contains("2 conversations"));
        QVERIFY(deletesTeamConversations(dialog));
        option->setChecked(false);
        QVERIFY(!deletesTeamConversations(dialog));
        dialog->reject();

        // An engine that cannot delete a running member's conversation locks the box.
        listed["/repo-wt"] = {
            QVariantMap{{"id", "c-dev"}, {"sessionId", "dev"}, {"running", true}}};
        members = teamMemberConversations(team, listed);
        QCOMPARE(members.running, 1);
        dialog = teamDeleteConfirmation(&window, team, members);
        option = dialog->findChild<faifo::Checkbox*>("teamDeleteConversations");
        QVERIFY(!option->isEnabled());
        QVERIFY(!option->isChecked());
        QVERIFY(!deletesTeamConversations(dialog));
        QVERIFY(dialog->findChild<QLabel*>("teamDeleteRunningNote") == nullptr);
        QVERIFY(dialog->findChild<QLabel*>("teamConfirmationText")->text().contains("stay, back"));
        dialog->reject();

        // One that stops them itself does not, and says what happens to the running ones.
        dialog = teamDeleteConfirmation(&window, team, members, true);
        option = dialog->findChild<faifo::Checkbox*>("teamDeleteConversations");
        QVERIFY(option->isEnabled());
        QVERIFY(option->isChecked());
        QVERIFY(deletesTeamConversations(dialog));
        const auto* note = dialog->findChild<QLabel*>("teamDeleteRunningNote");
        QVERIFY(note != nullptr);
        QCOMPARE(note->text(), QStringLiteral("1 is running and will be stopped first."));
        option->setChecked(false);
        QVERIFY(!deletesTeamConversations(dialog));
        QCOMPARE(note->text(), QStringLiteral("1 is running and keeps running."));
        QVERIFY(dialog->findChild<QLabel*>("teamConfirmationText")->text().contains("untick"));
        dialog->reject();

        members.running = 2;
        dialog = teamDeleteConfirmation(&window, team, members, true);
        QCOMPARE(dialog->findChild<QLabel*>("teamDeleteRunningNote")->text(),
                 QStringLiteral("2 are running and will be stopped first."));
        dialog->reject();

        // What the engine could not delete is named with its reason; nothing left, no dialog.
        QVERIFY(teamKeptConversations(&window, {{"ok", true}}) == nullptr);
        const QJsonObject stuck{{"session_id", "dev"},
                                {"title", "Developer 1"},
                                {"reason", "Its turn did not stop in time."}};
        const QJsonObject outcome{{"deleted", QJsonArray{"lead"}}, {"kept", QJsonArray{stuck}}};
        auto* report = teamKeptConversations(&window, {{"ok", true}, {"conversations", outcome}});
        QVERIFY(report != nullptr);
        QCOMPARE(report->findChild<QLabel*>("teamKeptConversationsText")->text(),
                 QStringLiteral("Developer 1 — Its turn did not stop in time."));
        report->reject();

        // No listed conversation: no box.
        dialog = teamDeleteConfirmation(&window, team, {});
        QVERIFY(dialog->findChild<faifo::Checkbox*>("teamDeleteConversations") == nullptr);
        // T-10: and no done task with a worktree, so nothing offers to remove one.
        QVERIFY(dialog->findChild<faifo::Checkbox*>("teamDeleteWorktrees") == nullptr);
        QVERIFY(!removesTeamWorktrees(dialog));
        dialog->reject();
    }

    // T-10: a done task's worktree is offered for removal, ticked; an open task's is not, and
    // the answer is told in a line, with a dialog only for what was kept.
    static QJsonObject worktreeRow(const QString& name, const int uncommitted = 0,
                                   const int unpushed = 0, const QString& blocked = {},
                                   const QString& session = {}) {
        return {{"path", "/wt/" + name},
                {"branch", "feat/" + name},
                {"task_id", session.isEmpty() ? "T-1" : ""},
                {"task_state", session.isEmpty() ? "done" : ""},
                {"title", name},
                {"session_ids", session.isEmpty() ? QJsonArray{} : QJsonArray{session}},
                {"size_bytes", 1000000000},
                {"uncommitted", uncommitted},
                {"unpushed", unpushed},
                {"blocked", blocked},
                {"mark", "mark-" + name}};
    }

    // T-69: the three groups, what is ticked, and what the dialog says it will do.
    void deletingATeamChoosesEachWorktree() {
        const QJsonObject team{{"id", "7"}, {"name", "Ads"}};
        const TeamMemberConversations members{.conversations = {{"/repo", "c-lead"}}};
        QWidget window;
        window.resize(1024, 760);
        window.show();
        auto* dialog = teamDeleteConfirmation(&window, team, members, true, true);
        dialog->open();
        auto* accept = dialog->findChild<QAbstractButton*>("teamConfirmationAccept");
        QVERIFY(!accept->isEnabled());
        QTRY_VERIFY(QApplication::focusWidget() != nullptr &&
                    QApplication::focusWidget()->property("text").toString() == "Cancel");

        showTeamWorktrees(dialog, {worktreeRow("clean"), worktreeRow("dirty", 7, 2),
                                   worktreeRow("held", 0, 0, "Git has locked this worktree."),
                                   worktreeRow("own", 0, 0, {}, "lead")});
        const auto box = [dialog](const QString& name) -> faifo::Checkbox* {
            for (auto* found : dialog->findChildren<faifo::Checkbox*>("teamDeleteWorktree"))
                if (found->property("path").toString() == "/wt/" + name)
                    return found;
            return nullptr;
        };
        const auto paths = [dialog] {
            QStringList found;
            for (const QJsonValue& value : chosenTeamWorktrees(dialog).value_or(QJsonArray{}))
                found.append(value.toObject().value("path").toString());
            return found;
        };
        QVERIFY(accept->isEnabled());
        QCOMPARE(accept->text(), QStringLiteral("Delete team and 2 worktrees"));
        QCOMPARE(paths(), (QStringList{"/wt/clean", "/wt/own"}));
        QVERIFY(box("held") && !box("held")->isEnabled());
        auto* loses = dialog->findChild<faifo::Banner*>("teamDeleteWorktreeLoses");
        QVERIFY(loses->isHidden());

        // Space ticks it, and the warning says what goes.
        box("dirty")->setFocus();
        QTest::keyClick(box("dirty"), Qt::Key_Space);
        QVERIFY(!loses->isHidden());
        QCOMPARE(accept->text(), QStringLiteral("Delete team and 3 worktrees"));
        QCOMPARE(chosenTeamWorktreeRows(dialog).size(), 3);
        auto* summary = dialog->findChild<QLabel*>("teamDeleteWorktreeSummary");
        QVERIFY2(summary->text().startsWith("Delete 3, keep 1"), qPrintable(summary->text()));

        // Kept conversations keep the worktrees they work in; deleting them again restores it.
        auto* conversations = dialog->findChild<faifo::Checkbox*>("teamDeleteConversations");
        conversations->setChecked(false);
        QVERIFY(!box("own")->isEnabled());
        QCOMPARE(paths(), (QStringList{"/wt/clean", "/wt/dirty"}));
        conversations->setChecked(true);
        QCOMPARE(paths(), (QStringList{"/wt/clean", "/wt/dirty", "/wt/own"}));

        // The group's box unticks and ticks all that loses nothing.
        auto* all = dialog->findChild<faifo::Checkbox*>("teamDeleteWorktreesAll");
        QVERIFY(all->isChecked());
        all->click();
        QCOMPARE(paths(), QStringList{"/wt/dirty"});
        all->click();
        QCOMPARE(paths().size(), 3);
        dialog->reject();

        dialog = teamDeleteConfirmation(&window, team, members, true, true);
        dialog->open();
        accept = dialog->findChild<QAbstractButton*>("teamConfirmationAccept");
        showTeamWorktrees(dialog, {}, "git did not answer in time.");
        QVERIFY(accept->isEnabled());
        QCOMPARE(accept->text(), QStringLiteral("Delete team"));
        QVERIFY(!dialog->findChild<faifo::Banner*>("teamDeleteWorktreeError")->isHidden());
        QVERIFY(chosenTeamWorktrees(dialog).value().isEmpty());
        dialog->reject();

        dialog = teamDeleteConfirmation(&window, team, members, true, true);
        dialog->open();
        showTeamWorktrees(dialog, {});
        QVERIFY(dialog->findChild<QWidget*>("teamDeleteWorktreeList")->isHidden());
        QVERIFY(dialog->findChild<QAbstractButton*>("teamConfirmationAccept")->isEnabled());
        dialog->reject();

        // Many rows scroll inside the window.
        dialog = teamDeleteConfirmation(&window, team, members, true, true);
        dialog->open();
        QJsonArray many;
        for (int i = 0; i < 30; ++i)
            many.append(worktreeRow(QString::number(i)));
        showTeamWorktrees(dialog, many);
        auto* scroll = dialog->findChild<QScrollArea*>("teamDeleteWorktreeScroll");
        QTRY_VERIFY(scroll->verticalScrollBar()->maximum() > 0);
        QVERIFY(scroll->height() < window.height());
        dialog->reject();

        const QJsonObject answer{
            {"ok", true},
            {"worktrees",
             QJsonObject{{"removed", QJsonArray{"/wt/clean"}},
                         {"kept", QJsonArray{QJsonObject{
                                      {"path", "/wt/dirty"},
                                      {"reason", "It changed after you opened the dialog."}}}}}}};
        auto* kept =
            teamKeptWorktrees(&window, answer, {worktreeRow("clean"), worktreeRow("dirty")}, "Ads");
        QVERIFY(kept != nullptr);
        const QString said = kept->findChild<QLabel*>("teamKeptWorktreesText")->text();
        QVERIFY2(said.startsWith("Ads is deleted. 1 worktree was deleted, freeing 1.0 GB."),
                 qPrintable(said));
        QVERIFY(said.contains("feat/dirty\n/wt/dirty\nIt changed after you opened the dialog."));
    }

    void deletingATeamCanRemoveItsDoneWorktrees() {
        QJsonObject team{
            {"id", "7"},
            {"name", "Ads"},
            {"tasks", QJsonArray{QJsonObject{
                          {"id", "T-1"}, {"state", "in_progress"}, {"worktree", "/wt/T-1"}}}}};
        QWidget window;
        window.resize(1024, 640);
        window.show();
        auto* dialog = teamDeleteConfirmation(&window, team, {});
        QVERIFY(dialog->findChild<faifo::Checkbox*>("teamDeleteWorktrees") == nullptr);
        dialog->reject();

        team.insert(
            "tasks",
            QJsonArray{
                QJsonObject{{"id", "T-1"}, {"state", "in_progress"}, {"worktree", "/wt/T-1"}},
                QJsonObject{{"id", "T-2"}, {"state", "done"}, {"worktree", "/wt/T-2"}}});
        dialog = teamDeleteConfirmation(&window, team, {});
        auto* option = dialog->findChild<faifo::Checkbox*>("teamDeleteWorktrees");
        QVERIFY(option != nullptr);
        QVERIFY(option->isChecked());
        QVERIFY(option->text().contains("merged tasks"));
        QVERIFY(removesTeamWorktrees(dialog));
        option->setChecked(false);
        QVERIFY(!removesTeamWorktrees(dialog));
        QVERIFY(!deletesTeamConversations(dialog));
        dialog->reject();

        const QJsonObject removed{
            {"ok", true},
            {"worktrees", QJsonObject{{"removed", QJsonArray{"/wt/T-2", "/wt/T-3"}},
                                      {"kept", QJsonArray{}},
                                      {"notes", QJsonArray{}}}}};
        QCOMPARE(teamWorktreesSummary(removed), QStringLiteral("Removed 2 worktrees."));
        QVERIFY(teamKeptWorktrees(&window, removed) == nullptr);
        const QJsonObject kept{
            {"ok", true},
            {"worktrees",
             QJsonObject{{"removed", QJsonArray{"/wt/T-2"}},
                         {"kept", QJsonArray{QJsonObject{
                                      {"path", "/wt/T-4"},
                                      {"reason", "The worktree has uncommitted changes."}}}},
                         {"notes", QJsonArray{}}}}};
        QCOMPARE(teamWorktreesSummary(kept),
                 QStringLiteral("Removed 1 worktree. Kept 1 worktree."));
        auto* report = teamKeptWorktrees(&window, kept);
        QVERIFY(report != nullptr);
        auto* text = report->findChild<QLabel*>("teamKeptWorktreesText");
        QVERIFY(text != nullptr);
        QVERIFY(text->text().contains("/wt/T-4"));
        QVERIFY(text->text().contains("uncommitted changes"));
        report->reject();
        // An older daemon answers without the worktrees: they stay, and the line says so.
        QVERIFY(teamWorktreesSummary({{"ok", true}}).contains("stay"));
        QVERIFY(teamKeptWorktrees(&window, {{"ok", true}}) == nullptr);
    }
};

QTEST_MAIN(TeamDialogsTest)
#include "TeamDialogsTest.moc"
