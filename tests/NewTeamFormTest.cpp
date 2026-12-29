// New team's form as a whole: its columns and what drops when the window narrows, the order the
// keyboard follows, and the context limits it sends. Run with QT_QPA_PLATFORM=offscreen.
#include "teams/NewTeamForm.h"
#include "FaifoAppearance.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoProfile.h"
#include "FaifoSegmentedControl.h"
#include "FaifoSelect.h"
#include "FaifoStyle.h"
#include "FaifoTextArea.h"
#include "FaifoTextField.h"
#include "FaifoToggle.h"
#include "TeamLanguage.h"
#include "teams/TeamContextLimitField.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamFieldGrid.h"
#include "teams/TeamMembersFields.h"
#include "teams/TeamPlanningWorkflow.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QPointer>
#include <QScrollArea>
#include <QScrollBar>
#include <QStandardPaths>
#include <QTextEdit>
#include <QToolTip>
#include <QtTest>

using namespace faifocode;

namespace {

const QVariantList models{
    QVariantMap{{"provider", "claude"},
                {"model", "claude-opus-5"},
                {"displayName", "Claude Opus 5"},
                {"isDefault", true}},
    QVariantMap{
        {"provider", "codex"}, {"model", "gpt-5"}, {"displayName", "GPT-5"}, {"isDefault", true}}};

QRect in(const QWidget* widget, const QWidget* root) {
    return {widget->mapTo(root, QPoint{}), widget->size()};
}

// The labelled cell a control sits in.
const QWidget* cell(const QWidget* form, const char* control) {
    for (const TeamField* field : form->findChildren<TeamField*>())
        if (field->control()->objectName() == QLatin1String(control))
            return field;
    return nullptr;
}

void choose(TeamContextLimitField* limit, const QString& label) {
    const int index = limit->choice()->findText(label);
    QVERIFY2(index >= 0, qPrintable(label));
    limit->choice()->setCurrentIndex(index);
}

void type(TeamContextLimitField* limit, const QString& tokens) {
    limit->choice()->setCurrentIndex(limit->choice()->count() - 1);
    limit->field()->setText(tokens);
}

// What the form shows wrong, or nothing: a control outside it, or text without all its lines.
QString misfit(const faifo::Dialog* dialog) {
    const auto* form = dialog->findChild<NewTeamForm*>();
    const auto* scroll = dialog->findChild<QScrollArea*>("teamDialogScroll");
    if (form->width() > scroll->viewport()->width() || scroll->horizontalScrollBar()->maximum() > 0)
        return QStringLiteral("form %1 > viewport %2")
            .arg(form->width())
            .arg(scroll->viewport()->width());
    if (!dialog->parentWidget()->rect().contains(dialog->card()->geometry()))
        return QStringLiteral("the card leaves the window");
    for (const QWidget* child : form->findChildren<QWidget*>()) {
        if (!child->isVisible())
            continue;
        const QRect place = in(child, form);
        if (place.left() < 0 || place.right() >= form->width())
            return QStringLiteral("%1 %2 ends at %3 of %4")
                .arg(QString::fromLatin1(child->metaObject()->className()), child->objectName())
                .arg(place.right())
                .arg(form->width());
        const auto* label = qobject_cast<const QLabel*>(child);
        if (label && label->wordWrap() && label->height() < label->heightForWidth(label->width()))
            return QStringLiteral("cut off (%1 of %2 high, %3 wide, form %4 of %5): %6")
                .arg(label->height())
                .arg(label->heightForWidth(label->width()))
                .arg(label->width())
                .arg(form->height())
                .arg(form->heightForWidth(form->width()))
                .arg(label->text());
        if (label && !label->wordWrap() && !label->text().isEmpty() &&
            label->width() < label->sizeHint().width())
            return QStringLiteral("cut short: %1").arg(label->text());
    }
    for (const char* name : {"teamLanguage", "teamPermissions"}) {
        const auto* select = form->findChild<faifo::Select*>(QLatin1String(name));
        QStringList labels;
        for (int index = 0; index < select->count(); ++index)
            labels.append(select->itemText(index));
        if (select->width() < teamSelectWidth(labels, select->font()))
            return QStringLiteral("a choice of %1 is cut").arg(select->objectName());
    }
    return {};
}

} // namespace

class NewTeamFormTest final : public QObject {
    Q_OBJECT

  private:
    QList<QJsonObject> sent_;
    QString refusal_;
    bool waits_{false};
    std::function<void()> answer_;
    std::unique_ptr<TeamDirectory> teams_;

  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        faifo::Style::install(*qApp);
        faifo::Profile::setCurrent(faifo::Profile::ketPlus());
    }

    void init() {
        sent_.clear();
        refusal_.clear();
        waits_ = false;
        answer_ = {};
        teams_ = std::make_unique<TeamDirectory>();
        teams_->setTransport([this](const QString& request, const QJsonObject& payload,
                                    TeamDirectory::Reply reply) {
            if (request == QStringLiteral("team.create"))
                sent_.append(payload);
            const auto answer = [this, reply] {
                reply({{"ok", refusal_.isEmpty()}, {"team", QJsonObject{{"id", "9"}}}}, refusal_);
            };
            if (waits_)
                answer_ = answer;
            else
                answer();
        });
        teams_->setAvailable(true);
        teams_->setContextLimitsSupported(true);
    }

    void cleanup() {
        faifo::Appearance::instance().setZoom(1.0);
        faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
    }

    // Untouched, the leader starts at 150,000 and the others on Native, which is sent as 0.
    void createSendsTheDefaultLimits() {
        NewTeamForm form(teams_.get(), "/repo", models);
        form.nameField()->setText("Shop");
        form.submit({});
        QCOMPARE(sent_.size(), 1);
        QCOMPARE(sent_.first().value("leader_compact_tokens"), QJsonValue(150'000));
        QCOMPARE(sent_.first().value("context_reset_tokens"), QJsonValue(0));
        QCOMPARE(sent_.first().value("reviewer_compact_tokens"), QJsonValue(0));
        // The developers' turns and rest are not in this form: the engine's defaults stand.
        QVERIFY(!sent_.first().contains("context_reset_turns"));
        QVERIFY(!sent_.first().contains("context_reset_idle_minutes"));
    }

    // Claude set up while the form is open: untouched roles take the new defaults, a chosen
    // agent stays, and the one-provider advice goes.
    void aNewerListMovesOnlyUntouchedRoles() {
        QVariantList codexOnly;
        for (const QVariant& value : models)
            if (value.toMap().value("provider").toString() == QStringLiteral("codex"))
                codexOnly.append(value);
        QVERIFY(!codexOnly.isEmpty());
        NewTeamForm form(teams_.get(), "/repo", codexOnly);
        QCOMPARE(form.agent("leader").provider, QStringLiteral("codex"));
        TeamAgent chosen = form.agent("developer");
        chosen.effort = QStringLiteral("low");
        form.setAgent("developer", chosen);
        const QString advice = form.hint();
        form.setModels(models);
        QCOMPARE(form.agent("leader").provider, QStringLiteral("claude"));
        QCOMPARE(form.agent("reviewer").provider, QStringLiteral("claude"));
        QCOMPARE(form.agent("developer"), chosen);
        QVERIFY(form.hint() != advice);
    }

    // T-67: Full access decides who reviews without Claude; a chosen agent stays through it.
    void permissionsMoveOnlyUntouchedRoles() {
        const QVariantList codexOnly{models.at(1)};
        NewTeamForm form(teams_.get(), "/repo", codexOnly);
        auto* permissions = form.findChild<faifo::Select*>("teamPermissions");
        QVERIFY(permissions);
        QVERIFY(form.agent("reviewer").isEmpty());
        TeamAgent chosen = form.agent("developer");
        chosen.effort = QStringLiteral("low");
        form.setAgent("developer", chosen);
        permissions->setCurrentIndex(permissions->findData("full"));
        QCOMPARE(form.agent("reviewer").provider, QStringLiteral("codex"));
        QVERIFY(form.agentButton("reviewer")->text().contains("GPT-5"));
        QCOMPARE(form.agent("developer"), chosen);
        permissions->setCurrentIndex(permissions->findData("ask"));
        QVERIFY(form.agent("reviewer").isEmpty());
        QCOMPARE(form.agent("developer"), chosen);
        // A reviewer the user chose stays too, and Create says why it cannot review.
        permissions->setCurrentIndex(permissions->findData("full"));
        const TeamAgent reviewing = form.agent("reviewer");
        form.setAgent("reviewer", reviewing);
        permissions->setCurrentIndex(permissions->findData("ask"));
        QCOMPARE(form.agent("reviewer"), reviewing);
    }

    // T-67 review: an open chooser follows the role's new default, not a choice made in it.
    void anOpenChooserFollowsTheModelList() {
        QVariantMap claude = models.at(0).toMap();
        claude.insert("supportedReasoningEfforts",
                      QVariantList{QVariantMap{{"reasoningEffort", "medium"}},
                                   QVariantMap{{"reasoningEffort", "high"}}});
        const QVariantList claudeOnly{claude};
        const QVariantList both{claude, models.at(1)};
        NewTeamForm form(teams_.get(), "/repo", claudeOnly);
        const auto open = [&form] {
            form.agentButton("developer")->click();
            auto* dialog = form.findChildren<faifo::Dialog*>("teamAgentDialog").last();
            return std::pair{dialog, dialog->findChild<TeamAgentChooser*>()};
        };
        auto [untouched, following] = open();
        QCOMPARE(following->agent().provider, QStringLiteral("claude"));
        form.setModels(both);
        QCOMPARE(form.agent("developer").provider, QStringLiteral("codex"));
        QCOMPARE(following->agent(), form.agent("developer"));
        untouched->reject();

        form.setModels(claudeOnly);
        auto [touched, keeping] = open();
        auto* effort = keeping->findChild<faifo::Select*>("teamAgentEffort");
        effort->setCurrentIndex(effort->findData("high"));
        const TeamAgent pending = keeping->agent();
        form.setModels(both);
        QCOMPARE(keeping->agent(), pending);
        touched->reject();

        // A role chosen before the chooser opened stays through the new list too.
        form.setAgent("developer", pending);
        auto [chosen, staying] = open();
        form.setModels(claudeOnly);
        form.setModels(both);
        QCOMPARE(staying->agent(), pending);
        chosen->reject();
    }

    void planningWorkflowRequiresBothCapabilitiesAndPlanning() {
        NewTeamForm form(teams_.get(), "/repo", models);
        form.nameField()->setText("Shop");
        auto* planning = form.findChild<faifo::Checkbox*>("teamPlanningFirst");
        auto* workflow = form.findChild<team_planning::WorkflowCards*>("teamPlanningWorkflow");
        QVERIFY(planning);
        QVERIFY(workflow);
        planning->setChecked(true);
        teams_->setPlanningSddSupported(true);
        QVERIFY(workflow->parentWidget()->isHidden());
        form.submit({});
        QVERIFY(!sent_.last().contains("planning_workflow"));
        teams_->setPlanPullRequestSupported(true);
        QVERIFY(!workflow->parentWidget()->isHidden());
        QCOMPARE(workflow->workflow(), "standard");
        workflow->setWorkflow("spec_driven");
        teams_->setPlanningSddSupported(false);
        form.submit({});
        QVERIFY(!sent_.last().contains("planning_workflow"));
        teams_->setPlanningSddSupported(true);
        form.submit({});
        QCOMPARE(sent_.last().value("planning_workflow"), QJsonValue("spec_driven"));
        QVERIFY(!sent_.last().contains("planning_sdd_version"));
        teams_->setPlanningSddV2Supported(true);
        form.submit({});
        QCOMPARE(sent_.last().value("planning_sdd_version"), QJsonValue(2));
        workflow->setWorkflow("standard");
        form.submit({});
        QCOMPARE(sent_.last().value("planning_workflow"), QJsonValue("standard"));
        QVERIFY(!sent_.last().contains("planning_sdd_version"));
        planning->setChecked(false);
        form.submit({});
        QVERIFY(!sent_.last().contains("planning_workflow"));
    }

    void createSendsTheChosenLimits() {
        NewTeamForm form(teams_.get(), "/repo", models);
        form.nameField()->setText("Shop");
        auto* members = form.findChild<TeamMembersFields*>();
        choose(members->limit("leader"), "Native");
        type(members->limit("developer"), "175,000");
        choose(members->limit("reviewer"), "200,000 tokens");
        form.submit({});
        QCOMPARE(sent_.size(), 1);
        QCOMPARE(sent_.first().value("leader_compact_tokens"), QJsonValue(0));
        QCOMPARE(sent_.first().value("context_reset_tokens"), QJsonValue(175'000));
        QCOMPARE(sent_.first().value("reviewer_compact_tokens"), QJsonValue(200'000));
    }

    // A number out of range sends nothing and says so under its row; what was typed stays.
    void aWrongLimitIsRefusedInPlace() {
        NewTeamForm form(teams_.get(), "/repo", models);
        form.nameField()->setText("Shop");
        auto* leader = form.findChild<TeamMembersFields*>()->limit("leader");
        type(leader, "5000");
        QVERIFY(!form.validate());
        form.submit({});
        QVERIFY(sent_.isEmpty());
        QVERIFY(!leader->error().isEmpty());
        QCOMPARE(form.findChild<QLabel*>("teamMemberNote_leader")->text(), leader->error());
        QCOMPARE(leader->field()->text(), QStringLiteral("5000"));
        leader->field()->setText("160000");
        form.submit({});
        QCOMPARE(sent_.size(), 1);
        QCOMPARE(sent_.first().value("leader_compact_tokens"), QJsonValue(160'000));
    }

    // A finished dialog goes away, form and all, and a team made after it was closed is still
    // reported.
    void theDialogIsGoneOnceItEnds() {
        QWidget window;
        window.resize(1280, 900);
        window.show();
        QStringList created;
        const auto open = [&] {
            auto* dialog = NewTeamForm::present(
                &window, teams_.get(), "/repo", models,
                [&](const QJsonObject& team) { created.append(team.value("id").toString()); });
            dialog->findChild<NewTeamForm*>()->nameField()->setText("Shop");
            return QPointer(dialog);
        };
        QPointer<faifo::Dialog> dialog = open();
        dialog->reject();
        QTRY_VERIFY(!dialog);
        QVERIFY(sent_.isEmpty());

        dialog = open();
        dialog->findChild<faifo::Button*>("teamCreateButton")->click();
        QTRY_VERIFY(!dialog);
        QCOMPARE(created, QStringList{"9"});

        waits_ = true;
        dialog = open();
        dialog->findChild<faifo::Button*>("teamCreateButton")->click();
        QVERIFY(dialog && dialog->isOpen());
        dialog->reject();
        QTRY_VERIFY(!dialog);
        answer_();
        QCOMPARE(created, (QStringList{"9", "9"}));

        // Refused after it was closed: there is no form left to say it on.
        dialog = open();
        dialog->findChild<faifo::Button*>("teamCreateButton")->click();
        dialog->reject();
        QTRY_VERIFY(!dialog);
        refusal_ = "refused";
        answer_();
        QCOMPARE(created.size(), 2);
    }

    // A refused create keeps the form as it was filled in.
    void aRefusedCreateKeepsTheDraft() {
        refusal_ = QStringLiteral("The leader's limit is out of range.");
        NewTeamForm form(teams_.get(), "/repo", models);
        form.nameField()->setText("Shop");
        auto* leader = form.findChild<TeamMembersFields*>()->limit("leader");
        type(leader, "175000");
        form.submit({});
        QCOMPARE(form.findChild<QLabel*>("teamDialogError")->text(), refusal_);
        QCOMPARE(leader->value(), 175'000);
        QCOMPARE(form.nameField()->text(), QStringLiteral("Shop"));
    }

    // An engine without the limits still makes a team; the form says they are unavailable and
    // sends none, so nothing reads as saved.
    void anOlderEngineMakesATeamWithoutLimits() {
        teams_->setContextLimitsSupported(false);
        NewTeamForm form(teams_.get(), "/repo", models);
        form.nameField()->setText("Shop");
        auto* members = form.findChild<TeamMembersFields*>();
        for (const QString& role : {"leader", "developer", "reviewer"})
            QVERIFY(!members->limit(role)->isEnabled());
        const auto* note = form.findChild<QLabel*>("teamContextNote");
        QVERIFY(!note->isHidden());
        QVERIFY2(note->text().contains("engine", Qt::CaseInsensitive), qPrintable(note->text()));
        form.submit({});
        QCOMPARE(sent_.size(), 1);
        for (const char* key :
             {"leader_compact_tokens", "context_reset_tokens", "reviewer_compact_tokens"})
            QVERIFY2(!sent_.first().contains(QLatin1String(key)), key);
        // Updated while the form is open: the limits can be chosen.
        teams_->setContextLimitsSupported(true);
        QVERIFY(members->limit("leader")->isEnabled());
        QCOMPARE(form.payload().value("leader_compact_tokens"), QJsonValue(150'000));
    }

    // Sent only to an engine that keeps it, 75,000 for a new team, and below the context limit.
    void theLeadersHandover() {
        {
            NewTeamForm form(teams_.get(), "/repo", models);
            QVERIFY(!form.payload().contains("leader_handover_tokens"));
        }
        teams_->setHandoverLimitSupported(true);
        NewTeamForm form(teams_.get(), "/repo", models);
        form.nameField()->setText("Shop");
        auto* members = form.findChild<TeamMembersFields*>();
        QCOMPARE(form.payload().value("leader_handover_tokens"), QJsonValue(75'000));
        type(members->handover(), "150000");
        form.submit({});
        QVERIFY(sent_.isEmpty());
        QCOMPARE(form.findChild<QLabel*>("teamHandoverNote")->text(),
                 QStringLiteral("Must be below the context limit (150,000)."));
        choose(members->limit("leader"), "Native");
        form.submit({});
        QCOMPARE(sent_.size(), 1);
        QCOMPARE(sent_.first().value("leader_handover_tokens"), QJsonValue(150'000));
        choose(members->handover(), "Off");
        QCOMPARE(form.payload().value("leader_handover_tokens"), QJsonValue(0));
        teams_->setHandoverLimitSupported(false);
    }

    void columnsFollowTheWindow_data() {
        QTest::addColumn<QSize>("size");
        QTest::addColumn<QString>("language");
        QTest::addColumn<int>("columns");
        for (const QString& language : {QStringLiteral("en"), QStringLiteral("vi")}) {
            QTest::newRow(qPrintable("desktop-" + language)) << QSize(1280, 900) << language << 4;
            QTest::newRow(qPrintable("short-" + language)) << QSize(1024, 420) << language << 4;
            QTest::newRow(qPrintable("medium-" + language)) << QSize(700, 640) << language << 2;
            QTest::newRow(qPrintable("narrow-" + language)) << QSize(360, 640) << language << 1;
        }
    }
    void columnsFollowTheWindow() {
        QFETCH(QSize, size);
        QFETCH(QString, language);
        QFETCH(int, columns);
        remote::team_language::Scope scope(language);
        QWidget window;
        window.resize(size);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* dialog = NewTeamForm::present(&window, teams_.get(), "/repo", models);
        auto* form = dialog->findChild<NewTeamForm*>();
        form->goalField()->setText(
            QStringLiteral("Hoàn tất trang thanh toán, giữ nội dung tiếng Việt và kiểm tra bố "
                           "cục khi mục tiêu dài. ")
                .repeated(8));
        QTRY_COMPARE(misfit(dialog), QString{});
        const QRect branch = in(cell(form, "teamIntegrationBranchField"), form);
        const QRect content = in(cell(form, "teamLanguage"), form);
        const QRect permissions = in(cell(form, "teamPermissions"), form);
        QCOMPARE(content.top() == branch.top(), columns > 1);
        QCOMPARE(permissions.top() == branch.top(), columns == 4);
        // Their controls line up, whether or not the label has an info button.
        const auto top = [form](const char* name) {
            return in(form->findChild<QWidget*>(QLatin1String(name)), form).top();
        };
        QCOMPARE(top("teamIntegrationBranchField") - branch.top(),
                 top("teamLanguage") - content.top());
        // Goal has the whole width whatever the columns are.
        QCOMPARE(in(form->goalField(), form).width(), form->width());
        // The buttons stay under the scrolled body, in the window.
        auto* create = dialog->findChild<faifo::Button*>("teamCreateButton");
        QVERIFY(window.rect().contains(in(create, &window)));
        QVERIFY(!dialog->findChild<QScrollArea*>("teamDialogScroll")->isAncestorOf(create));
        dialog->reject();
    }

    // Every width and zoom, each reached by changing an open form, as a user does.
    void nothingIsCutAtAnyZoom() {
#if defined(Q_OS_WIN)
        QSKIP("Text metrics with Windows fonts differ from the layout this test was written for; "
              "check on a real Windows desktop");
#endif
        QWidget window;
        window.resize(1440, 900);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* dialog = NewTeamForm::present(&window, teams_.get(), "/repo", models);
        type(dialog->findChild<TeamMembersFields*>()->limit("developer"), "175000");
        for (const qreal zoom : {1.0, 1.25, 1.5}) {
            faifo::Appearance::instance().setZoom(zoom);
            for (const int width : {1440, 1024, 640, 480}) {
                window.resize(width, 900);
                QString problem;
                const bool settled = QTest::qWaitFor(
                    [&] {
                        problem = misfit(dialog);
                        return problem.isEmpty();
                    },
                    1000);
                QVERIFY2(settled,
                         qPrintable(
                             QStringLiteral("%1 px at %2: %3").arg(width).arg(zoom).arg(problem)));
            }
        }
        dialog->reject();
    }

    // With the app's stylesheet too, which goes over a form's text again when it gets its dialog.
    void theNoticeKeepsItsTextStyle() {
        ThemeManager theme(*qApp);
        QWidget window;
        window.resize(1024, 900);
        window.show();
        for (const qreal zoom : {1.0, 1.5}) {
            auto& appearance = faifo::Appearance::instance();
            appearance.setZoom(zoom);
            auto* dialog = NewTeamForm::present(&window, teams_.get(), "/repo", models);
            const auto* notice = dialog->findChild<faifo::Banner*>("teamEnterpriseNotice");
            const faifo::BannerRecipe recipe = notice->recipe();
            int seen = 0;
            for (const QLabel* label : notice->findChildren<QLabel*>()) {
                if (label->text() != notice->title() && label->text() != notice->message())
                    continue;
                ++seen;
                const qreal pixels =
                    label->text() == notice->title() ? recipe.titlePixels : recipe.messagePixels;
                QCOMPARE(label->font().pixelSize(), qRound(appearance.scaled(pixels)));
                QCOMPARE(label->palette().color(QPalette::WindowText), recipe.text);
            }
            QCOMPARE(seen, 2);
            dialog->reject();
            delete dialog;
        }
    }

    // A row that says more right after opening, or later, is given the room for it: nothing
    // scrolls while the window has more to give.
    void theCardGrowsWithItsContent() {
        QWidget window;
        window.resize(1440, 1400);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        for (const int wait : {0, 100}) {
            auto* dialog = NewTeamForm::present(&window, teams_.get(), "/repo", models);
            auto* bar = dialog->findChild<QScrollArea*>("teamDialogScroll")->verticalScrollBar();
            QTest::qWait(wait);
            dialog->findChild<faifo::Select*>("teamReviewerCount")->setCurrentIndex(0);
            QTest::qWait(50);
            QTRY_COMPARE(bar->maximum(), 0);
            type(dialog->findChild<TeamMembersFields*>()->limit("leader"), "5000");
            dialog->findChild<faifo::Button*>("teamCreateButton")->click();
            QTest::qWait(50);
            QTRY_COMPARE(bar->maximum(), 0);
            const int tall = dialog->card()->height();
            choose(dialog->findChild<TeamMembersFields*>()->limit("leader"), "Native");
            QTRY_VERIFY(dialog->card()->height() < tall);
            dialog->reject();
        }
    }

    // Tab goes where the eye does, with four columns and with one, and scrolls along.
    void tabFollowsTheReadingOrder_data() {
        QTest::addColumn<int>("width");
        QTest::newRow("wide") << 1280;
        QTest::newRow("narrow") << 360;
    }
    void tabFollowsTheReadingOrder() {
        QFETCH(int, width);
        QWidget window;
        window.resize(width, 640);
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto* dialog = NewTeamForm::present(&window, teams_.get(), "/repo", models);
        auto* form = dialog->findChild<NewTeamForm*>();
        auto* scroll = dialog->findChild<QScrollArea*>("teamDialogScroll");
        QTRY_COMPARE(misfit(dialog), QString{});
        form->nameField()->setFocus();
        const QStringList landmarks{"teamIntegrationBranchField",
                                    "teamLanguage",
                                    "teamPermissions",
                                    "teamReviewRounds",
                                    "teamReviewPlace",
                                    "teamReviewDeveloperFixesMinor",
                                    "teamMerges",
                                    "teamTurnBudgetField",
                                    "teamPlanningFirst",
                                    "teamLeaderWritesRequirements",
                                    "teamAgent_leader",
                                    "teamDeveloperCount",
                                    "teamAgent_developer",
                                    "teamReviewerCount",
                                    "teamAgent_reviewer"};
        QStringList visited;
        bool goal = false;
        for (int stop = 0; stop < 60; ++stop) {
            QTest::keyClick(QApplication::focusWidget(), Qt::Key_Tab);
            QWidget* focus = QApplication::focusWidget();
            QVERIFY(focus);
            if (!form->isAncestorOf(focus))
                break;
            if (focus == form->goalField()->editor()) {
                QVERIFY(visited.isEmpty());
                goal = true;
            }
            if (landmarks.contains(focus->objectName()))
                visited.append(focus->objectName());
            const QRect seen = in(focus, scroll->viewport());
            QVERIFY2(scroll->viewport()->rect().intersects(seen), qPrintable(focus->objectName()));
        }
        QVERIFY(goal);
        QCOMPARE(visited, landmarks);
        dialog->reject();
    }

    // A model name too long for its button is read whole by keyboard, both ways; one that fits
    // has nothing more to say.
    void aCutModelNameIsReadByKeyboard() {
        const QString whole = "GPT-6.1-Super-Long-Context for repository work (recommended)";
        const QVariantList longNames{models.first(), QVariantMap{{"provider", "codex"},
                                                                 {"model", "gpt-6.1-super"},
                                                                 {"displayName", whole},
                                                                 {"isDefault", true}}};
        QWidget window;
        window.resize(1024, 640);
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto* dialog = NewTeamForm::present(&window, teams_.get(), "/repo", longNames);
        auto* form = dialog->findChild<NewTeamForm*>();
        QTRY_COMPARE(misfit(dialog), QString{});
        auto* cut = form->agentButton("developer");
        QTRY_VERIFY(!cut->text().contains(whole));
        QVERIFY(cut->toolTip().contains(whole));
        auto* fits = form->agentButton("reviewer");
        QVERIFY(fits->text().contains(fits->toolTip()));

        const auto reach = [](QWidget* target, const Qt::Key key) {
            for (int stop = 0; stop < 10 && !target->hasFocus(); ++stop)
                QTest::keyClick(QApplication::focusWidget(), key);
            return target->hasFocus();
        };
        dialog->findChild<faifo::Select*>("teamDeveloperCount")->setFocus();
        QVERIFY(reach(cut, Qt::Key_Tab));
        QTRY_VERIFY(QToolTip::isVisible());
        QCOMPARE(QToolTip::text(), cut->toolTip());
        QVERIFY(reach(fits, Qt::Key_Tab));
        QTest::qWait(50);
        QVERIFY(QToolTip::text() != cut->toolTip());
        QVERIFY(QToolTip::text() != fits->toolTip());
        QVERIFY(reach(cut, Qt::Key_Backtab));
        QTRY_VERIFY(QToolTip::isVisible());
        QTRY_COMPARE(QToolTip::text(), cut->toolTip());
        dialog->reject();
    }

    // Create with something wrong brings the first problem into view, with its words.
    void aRefusedSubmitShowsTheFirstProblem() {
        QWidget window;
        window.resize(1024, 420);
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto* dialog = NewTeamForm::present(&window, teams_.get(), "/repo", models);
        auto* form = dialog->findChild<NewTeamForm*>();
        auto* scroll = dialog->findChild<QScrollArea*>("teamDialogScroll");
        form->nameField()->setText("Shop");
        type(form->findChild<TeamMembersFields*>()->limit("reviewer"), "5000");
        QTRY_VERIFY(scroll->verticalScrollBar()->maximum() > 0);
        scroll->verticalScrollBar()->setValue(0);
        dialog->findChild<faifo::Button*>("teamCreateButton")->click();
        QVERIFY(sent_.isEmpty());
        const auto* note = form->findChild<QLabel*>("teamMemberNote_reviewer");
        QTRY_VERIFY(!note->isHidden() &&
                    scroll->viewport()->rect().contains(in(note, scroll->viewport())));
        dialog->reject();
    }

    // With FAIFOCODE_TEAM_CONTEXT_CAPTURE set to a folder, saves the form's states beside the
    // mock's `new-team-*` captures (mockups/qt/evidence/team-context).
    // The roles' agents with several providers and with one, from the shared fixture.
    void captureRoleAgentsForReview() {
        const QString folder = qEnvironmentVariable("FAIFOCODE_TEAM_AGENTS_CAPTURE");
        if (folder.isEmpty())
            QSKIP("FAIFOCODE_TEAM_AGENTS_CAPTURE is not set.");
        QFile file(QStringLiteral(FAIFOCODE_SOURCE_DIR "/tests/fixtures/team-role-agents-v1.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonArray cases =
            QJsonDocument::fromJson(file.readAll()).object().value("cases").toArray();
        ThemeManager theme(*qApp);
        QWidget window;
        window.resize(1440, 1160);
        window.show();
        int shots = 0;
        for (const QJsonValue& value : cases) {
            const QString name = value.toObject().value("name").toString();
            const QString kind = name == "claude and codex" ? QStringLiteral("providers")
                                 : name == "claude alone"   ? QStringLiteral("one-provider")
                                                            : QString{};
            if (kind.isEmpty())
                continue;
            for (const bool dark : {false, true}) {
                theme.setMode(dark ? ThemeManager::Mode::Dark : ThemeManager::Mode::Light);
                faifo::Appearance::instance().setMode(dark ? faifo::Appearance::Mode::Dark
                                                           : faifo::Appearance::Mode::Light);
                auto* dialog = NewTeamForm::present(
                    &window, teams_.get(), "/work/shop",
                    value.toObject().value("models").toArray().toVariantList());
                QTest::qWait(300);
                QVERIFY(window.grab().save(QDir(folder).filePath(
                    QStringLiteral("t67-%1-%2.png").arg(kind, dark ? "dark" : "light"))));
                ++shots;
                dialog->reject();
                delete dialog;
            }
        }
        theme.setMode(ThemeManager::Mode::Light);
        QCOMPARE(shots, 4);
    }

    void captureForReview() {
        const QString folder = qEnvironmentVariable("FAIFOCODE_TEAM_CONTEXT_CAPTURE");
        if (folder.isEmpty())
            QSKIP("FAIFOCODE_TEAM_CONTEXT_CAPTURE is not set.");
        teams_->setLeaderAfterPlanningSupported(true);
        auto& appearance = faifo::Appearance::instance();
        // The app's own theme, which also draws the scroll bar.
        ThemeManager theme(*qApp);
        QWidget window;
        const auto shoot = [&](const QString& name, const QSize& size, const qreal zoom,
                               const std::function<void(faifo::Dialog*)>& arrange = {}) {
            window.resize(size);
            appearance.setZoom(zoom);
            window.show();
            auto* dialog = NewTeamForm::present(&window, teams_.get(), "/work/shop", models);
            if (arrange)
                arrange(dialog);
            QTest::qWait(300);
            QVERIFY(window.grab().save(
                QDir(folder).filePath(QStringLiteral("app-new-team-%1.png").arg(name))));
            dialog->reject();
            delete dialog;
        };
        const auto custom = [](faifo::Dialog* dialog) {
            type(dialog->findChild<TeamMembersFields*>()->limit("developer"), "175000");
        };
        const auto invalid = [](faifo::Dialog* dialog) {
            auto* form = dialog->findChild<NewTeamForm*>();
            form->budgetField()->setText("2");
            type(form->findChild<TeamMembersFields*>()->limit("leader"), "5000");
            dialog->findChild<faifo::Button*>("teamCreateButton")->click();
        };
        const auto native = [](faifo::Dialog* dialog) {
            choose(dialog->findChild<TeamMembersFields*>()->limit("leader"), "Native");
        };
        const auto alone = [](faifo::Dialog* dialog) {
            dialog->findChild<faifo::Select*>("teamReviewerCount")->setCurrentIndex(0);
        };
        const auto end = [](faifo::Dialog* dialog) {
            QTest::qWait(200);
            auto* bar = dialog->findChild<QScrollArea*>("teamDialogScroll")->verticalScrollBar();
            bar->setValue(bar->maximum());
        };
        const QSize tall(1440, 1160);
        teams_->setHandoverLimitSupported(true);
        for (const auto& [mode, suffix] :
             {std::pair(faifo::Appearance::Mode::Light, QStringLiteral("light")),
              std::pair(faifo::Appearance::Mode::Dark, QStringLiteral("dark"))}) {
            theme.setMode(suffix == QStringLiteral("dark") ? ThemeManager::Mode::Dark
                                                           : ThemeManager::Mode::Light);
            appearance.setMode(mode);
            shoot(suffix, {1440, 900}, 1.0);
            shoot("full-" + suffix, tall, 1.0);
            shoot("custom-" + suffix, tall, 1.0, custom);
            shoot("invalid-" + suffix, tall, 1.0, invalid);
            shoot("native-" + suffix, tall, 1.0, native);
            shoot("no-reviewer-" + suffix, tall, 1.0, alone);
            teams_->setContextLimitsSupported(false);
            shoot("older-engine-" + suffix, tall, 1.0);
            teams_->setContextLimitsSupported(true);
        }
        shoot("invalid-narrow", {1024, 1980}, 1.25, invalid);
        theme.setMode(ThemeManager::Mode::Light);
        appearance.setMode(faifo::Appearance::Mode::Light);
        shoot("narrow", {1024, 1980}, 1.25);
        shoot("small", {1024, 640}, 1.25, end);
        shoot("small-zoom150", {1024, 640}, 1.5);
        shoot("zoom150", {1024, 2400}, 1.5, custom);
        shoot("one-column", {420, 1980}, 1.0);
    }
};

QTEST_MAIN(NewTeamFormTest)
#include "NewTeamFormTest.moc"
