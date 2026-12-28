// T-40, T-53: a team's Max review passes per PR (one to five), review place (the board or the
// pull request) and whether developers close minor findings, chosen in New team and changed in the
// team's Review settings, against a fake daemon. Run with QT_QPA_PLATFORM=offscreen.
#include "teams/TeamReviewSettings.h"
#include "FaifoAppearance.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoProfile.h"
#include "FaifoSegmentedControl.h"
#include "FaifoSelect.h"
#include "FaifoStyle.h"
#include "FaifoTextField.h"
#include "FaifoToggle.h"
#include "teams/TeamDialogs.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPage.h"

#include <QApplication>
#include <QDir>
#include <QJsonArray>
#include <QLabel>
#include <QMainWindow>
#include <QPointer>
#include <QScopeGuard>
#include <QScrollArea>
#include <QStandardPaths>
#include <QtTest>

using namespace faifocode;

namespace {

QVariantMap model(const QString& provider, const QString& id) {
    return {
        {"provider", provider},
        {"model", id},
        {"displayName", id},
        {"isDefault", true},
        {"defaultReasoningEffort", "medium"},
        {"supportedReasoningEfforts", QVariantList{QVariantMap{{"reasoningEffort", "medium"}}}}};
}

const QVariantList models{model("codex", "gpt-5"), model("claude", "opus")};

QJsonObject team(const int rounds = 2, const QString& place = QStringLiteral("board"),
                 const bool developerFixesMinor = true) {
    return {
        {"id", "7"},
        {"name", "Shop"},
        {"goal", "Checkout"},
        {"repository", "/work/shop"},
        {"integration_branch", "team/shop"},
        {"merge_policy", "leader"},
        {"turn_budget", 60},
        {"automatic_turns", 0},
        {"max_rounds", rounds},
        {"review_place", place},
        {"developer_fixes_minor", developerFixesMinor},
        {"members",
         QJsonArray{QJsonObject{{"session_id", "lead"}, {"role", "leader"}, {"name", "Lead"}},
                    QJsonObject{{"session_id", "rev"}, {"role", "reviewer"}, {"name", "Review"}}}},
        {"tasks", QJsonArray{}},
        {"decisions", QJsonArray{}},
        {"revision", 1}};
}

// Chooses Pull request in Review on.
void reviewOnPullRequest(QWidget* root) {
    auto* place = root->findChild<faifo::SegmentedControl*>(QStringLiteral("teamReviewPlace"));
    QVERIFY(place);
    QCOMPARE(place->options(), (QStringList{"Board", "Pull request"}));
    place->setCurrentIndex(1);
}

// Chooses `rounds` in the Review passes per PR select, as a click on its item does.
void choosePasses(QWidget* root, const int rounds) {
    auto* select = root->findChild<faifo::Select*>(QStringLiteral("teamReviewRounds"));
    QVERIFY(select);
    const int index = select->findData(rounds);
    QVERIFY(index >= 0);
    select->setCurrentIndex(index);
    emit select->activated(index);
}

// What the row says: its label, its help and what its info button tells.
QString help(QWidget* root, const char* row) {
    const auto* field = root->findChild<QWidget*>(QLatin1String(row));
    if (!field)
        return {};
    QStringList texts;
    for (const QLabel* label : field->findChildren<QLabel*>())
        texts.append(label->text());
    for (const QAbstractButton* button : field->findChildren<QAbstractButton*>())
        texts.append(button->accessibleDescription());
    return texts.join(QLatin1Char('\n'));
}

} // namespace

class TeamReviewSettingsTest final : public QObject {
    Q_OBJECT

  private:
    QList<QPair<QString, QJsonObject>> sent_;
    QHash<QString, QJsonObject> answers_;
    std::unique_ptr<TeamDirectory> teams_;

    QJsonObject lastOf(const QString& type) const {
        for (auto it = sent_.crbegin(); it != sent_.crend(); ++it)
            if (it->first == type)
                return it->second;
        return {};
    }

  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        faifo::Style::install(*qApp);
        faifo::Profile::setCurrent(faifo::Profile::ketPlus());
    }

    void init() {
        sent_.clear();
        answers_.clear();
        answers_.insert("team.list", {{"ok", true}, {"teams", QJsonArray{team()}}});
        answers_.insert("team.get", {{"ok", true}, {"team", team()}});
        teams_ = std::make_unique<TeamDirectory>();
        teams_->setTransport([this](const QString& type, const QJsonObject& payload,
                                    TeamDirectory::Reply reply) {
            sent_.append({type, payload});
            const QJsonObject answer =
                answers_.value(type, {{"ok", true}, {"team", QJsonObject{{"id", "9"}}}});
            reply(answer, answer.value("ok").toBool() ? QString{}
                                                      : answer.value("error_message").toString());
        });
        teams_->setAvailable(true);
    }

    void theSummaryReadsTheTeam() {
        QCOMPARE(team_review::summary(QJsonObject{}),
                 QStringLiteral("2 review passes on the board"));
        QCOMPARE(team_review::summary(team(1, "pull_request")),
                 QStringLiteral("1 review pass on the pull request"));
        QCOMPARE(team_review::rounds(QJsonObject{{"max_rounds", 5}}), 5);
        // Zero is Unlimited; another value outside one to five reads as the standard two.
        QCOMPARE(team_review::rounds(QJsonObject{{"max_rounds", 6}}), 2);
        QCOMPARE(team_review::rounds(QJsonObject{{"max_rounds", 0}}), 0);
        QCOMPARE(team_review::summary(team(0, "board")),
                 QStringLiteral("Unlimited review passes on the board"));
    }

    void theHelpFollowsTheChoice() {
        TeamReviewFields fields(2, "board");
        QVERIFY(help(&fields, "teamReviewRoundsRow").contains("Review passes per PR"));
        QVERIFY(help(&fields, "teamReviewRoundsRow").contains("After pass 2, the leader decides."));
        choosePasses(&fields, 4);
        QCOMPARE(fields.rounds(), 4);
        QVERIFY(help(&fields, "teamReviewRoundsRow").contains("until pass 4"));
        choosePasses(&fields, 1);
        QCOMPARE(fields.rounds(), 1);
        QVERIFY(help(&fields, "teamReviewRoundsRow").contains("only pass go to the leader"));
        reviewOnPullRequest(&fields);
        QCOMPARE(fields.place(), QStringLiteral("pull_request"));
        QVERIFY(
            help(&fields, "teamReviewPlaceRow").contains("Without a PR, they stay on the board"));
    }

    // The third row is one component with one wording in New team and in the settings; an older
    // engine's team, without the value, reads as on.
    void minorFindingsReadTheSameInBothPlaces() {
        QVERIFY(team_review::developerFixesMinor(QJsonObject{}));
        QVERIFY(!team_review::developerFixesMinor(team(2, "board", false)));
        QMainWindow window;
        window.resize(1024, 900);
        window.show();
        QPointer<faifo::Dialog> create =
            NewTeamForm::present(&window, teams_.get(), "/repo", models);
        QPointer<faifo::Dialog> settings = teamReviewSettings(&window, teams_.get(), team());
        QCOMPARE(create->findChildren<TeamReviewFields*>().size(), 1);
        QCOMPARE(settings->findChildren<TeamReviewFields*>().size(), 1);
        auto* offered = create->findChild<faifo::Checkbox*>("teamReviewDeveloperFixesMinor");
        auto* kept = settings->findChild<faifo::Checkbox*>("teamReviewDeveloperFixesMinor");
        QVERIFY(offered && kept);
        QVERIFY(offered->isChecked());
        QVERIFY(kept->isChecked());
        QCOMPARE(offered->text(), kept->text());
        QCOMPARE(offered->accessibleName(), offered->text());
        QCOMPARE(offered->accessibleDescription(), kept->accessibleDescription());
        QVERIFY(help(create, "teamReviewMinorRow").contains("Any p0 or p1 finding still goes"));
        create->reject();
        settings->reject();
    }

    void newTeamSendsWhoClosesMinorFindings_data() {
        QTest::addColumn<int>("clicks");
        QTest::addColumn<bool>("expected");
        QTest::newRow("untouched") << 0 << true;
        QTest::newRow("off") << 1 << false;
        QTest::newRow("off and on again") << 2 << true;
    }
    // What Create sends, and what Review… then shows for the team the daemon made of it.
    void newTeamSendsWhoClosesMinorFindings() {
        QFETCH(int, clicks);
        QFETCH(bool, expected);
        QMainWindow window;
        window.resize(1024, 900);
        window.show();
        QPointer<faifo::Dialog> dialog =
            NewTeamForm::present(&window, teams_.get(), "/repo", models);
        dialog->findChild<NewTeamForm*>()->nameField()->setText("Shop");
        auto* minor = dialog->findChild<faifo::Checkbox*>("teamReviewDeveloperFixesMinor");
        for (int click = 0; click < clicks; ++click)
            minor->click();
        dialog->findChild<faifo::Button*>("teamCreateButton")->click();
        const QJsonObject sent = lastOf("team.create");
        QCOMPARE(sent.value("developer_fixes_minor"), QJsonValue(expected));
        QTRY_VERIFY(dialog->isHidden());

        QJsonObject made = team();
        made.insert("developer_fixes_minor", sent.value("developer_fixes_minor"));
        dialog = teamReviewSettings(&window, teams_.get(), made);
        QCOMPARE(dialog->findChild<faifo::Checkbox*>("teamReviewDeveloperFixesMinor")->isChecked(),
                 expected);
        dialog->reject();
    }

    // The settings dialog is narrow, so the checkbox wraps when zoomed:
    // it gets every line, and its help starts below it.
    void theSettingsShowTheWholeMinorLabelAtEveryZoom() {
        const auto restore = qScopeGuard([] { faifo::Appearance::instance().setZoom(1.0); });
        QMainWindow window;
        window.resize(1280, 900);
        window.show();
        for (const qreal zoom : {1.0, 1.25, 1.5}) {
            faifo::Appearance::instance().setZoom(zoom);
            QPointer<faifo::Dialog> dialog = teamReviewSettings(&window, teams_.get(), team());
            auto* minor = dialog->findChild<faifo::Checkbox*>("teamReviewDeveloperFixesMinor");
            QTRY_VERIFY(minor->isVisible());
            QTRY_VERIFY2(minor->height() >= minor->heightForWidth(minor->width()),
                         qPrintable(QStringLiteral("cut off at %1").arg(zoom)));
            dialog->reject();
        }
    }

    // Only this value changed: Save sends it, and the rounds and the place as they were.
    void theSettingsSendWhoClosesMinorFindings_data() {
        QTest::addColumn<bool>("before");
        QTest::newRow("turned off") << true;
        QTest::newRow("turned on") << false;
    }
    void theSettingsSendWhoClosesMinorFindings() {
        QFETCH(bool, before);
        QMainWindow window;
        window.resize(1024, 900);
        window.show();
        QPointer<faifo::Dialog> dialog =
            teamReviewSettings(&window, teams_.get(), team(3, "pull_request", before));
        auto* minor = dialog->findChild<faifo::Checkbox*>("teamReviewDeveloperFixesMinor");
        QCOMPARE(minor->isChecked(), before);
        minor->click();
        dialog->findChild<faifo::Button*>("teamReviewSave")->click();
        const QJsonObject update = lastOf("team.update");
        QCOMPARE(update.value("developer_fixes_minor"), QJsonValue(!before));
        QCOMPARE(update.value("max_rounds").toInt(), 3);
        QCOMPARE(update.value("review_place").toString(), QStringLiteral("pull_request"));
        QTRY_VERIFY(!dialog);
    }

    void newTeamSendsTwoRoundsOnTheBoardUnlessChosen_data() {
        QTest::addColumn<bool>("choose");
        QTest::addColumn<int>("rounds");
        QTest::addColumn<QString>("place");
        QTest::newRow("standard") << false << 2 << "board";
        QTest::newRow("one") << true << 1 << "pull_request";
        QTest::newRow("five") << true << 5 << "pull_request";
    }
    void newTeamSendsTwoRoundsOnTheBoardUnlessChosen() {
        QFETCH(bool, choose);
        QFETCH(int, rounds);
        QFETCH(QString, place);
        QMainWindow window;
        window.resize(1024, 900);
        window.show();
        QPointer<faifo::Dialog> dialog =
            NewTeamForm::present(&window, teams_.get(), "/repo", models);
        auto* form = dialog->findChild<NewTeamForm*>();
        form->nameField()->setText("Shop");
        if (choose) {
            choosePasses(form, rounds);
            reviewOnPullRequest(form);
        }
        const QJsonObject payload = form->payload();
        QCOMPARE(payload.value("max_rounds").toInt(), rounds);
        QCOMPARE(payload.value("review_place").toString(), place);
        dialog->reject();
    }

    // Offered only by an engine that takes it, in New team and in the settings alike.
    void unlimitedIsOfferedOnlyByAnEngineThatTakesIt() {
        QMainWindow window;
        window.resize(1024, 900);
        window.show();
        const auto select = [](QWidget* root) {
            return root->findChild<faifo::Select*>(QStringLiteral("teamReviewRounds"));
        };
        QPointer<faifo::Dialog> create =
            NewTeamForm::present(&window, teams_.get(), "/repo", models);
        QPointer<faifo::Dialog> settings = teamReviewSettings(&window, teams_.get(), team());
        QCOMPARE(select(create)->count(), 5);
        QCOMPARE(select(settings)->count(), 5);
        teams_->setReviewUnlimitedSupported(true);
        QCOMPARE(select(create)->count(), 6);
        QCOMPARE(select(settings)->itemText(5), QStringLiteral("Unlimited"));
        choosePasses(create, 0);
        const QString row = help(create, "teamReviewRoundsRow");
        QVERIFY(row.contains("Reviews until no finding blocks."));
        QVERIFY(row.contains("The automatic turn limit still applies."));
        QVERIFY(row.contains("limit of automatic turns still applies"));
        // An engine that does not take it is not sent it.
        teams_->setReviewUnlimitedSupported(false);
        QCOMPARE(select(create)->count(), 5);
        QCOMPARE(create->findChild<NewTeamForm*>()->payload().value("max_rounds").toInt(), 2);
        create->reject();
        settings->reject();
    }

    void unlimitedIsSavedAndShownAgain() {
        teams_->setReviewUnlimitedSupported(true);
        QMainWindow window;
        window.resize(1024, 900);
        window.show();
        QPointer<faifo::Dialog> dialog = teamReviewSettings(&window, teams_.get(), team());
        choosePasses(dialog, 0);
        dialog->findChild<faifo::Button*>("teamReviewSave")->click();
        const QJsonObject update = lastOf("team.update");
        QCOMPARE(update.value("max_rounds"), QJsonValue(0));
        QTRY_VERIFY(!dialog);
        dialog = teamReviewSettings(&window, teams_.get(), team(0));
        auto* select = dialog->findChild<faifo::Select*>("teamReviewRounds");
        QCOMPARE(select->currentText(), QStringLiteral("Unlimited"));
        dialog->reject();
    }

    // The select is as wide as its longest item, at every zoom.
    void unlimitedIsNotCutAtAnyZoom() {
        const auto restore = qScopeGuard([] { faifo::Appearance::instance().setZoom(1.0); });
        teams_->setReviewUnlimitedSupported(true);
        QMainWindow window;
        window.resize(1280, 900);
        window.show();
        for (const qreal zoom : {0.8, 1.0, 1.25, 1.5, 2.0}) {
            faifo::Appearance::instance().setZoom(zoom);
            QPointer<faifo::Dialog> dialog = teamReviewSettings(&window, teams_.get(), team(0));
            auto* select = dialog->findChild<faifo::Select*>("teamReviewRounds");
            QTRY_VERIFY(select->isVisible());
            QTRY_VERIFY2(select->width() >= select->sizeHint().width(),
                         qPrintable(QStringLiteral("cut off at %1").arg(zoom)));
            dialog->reject();
        }
    }

    void theSettingsOpenOnThePassesNotOnTheInfoButton() {
        QMainWindow window;
        window.resize(1024, 900);
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        QPointer<faifo::Dialog> dialog = teamReviewSettings(&window, teams_.get(), team());
        auto* select = dialog->findChild<faifo::Select*>("teamReviewRounds");
        QTRY_VERIFY(select->hasFocus());
        // Shift+Tab still reaches the info button.
        QTest::keyClick(select, Qt::Key_Backtab, Qt::ShiftModifier);
        auto* info = qobject_cast<QAbstractButton*>(QApplication::focusWidget());
        QVERIFY(info);
        QCOMPARE(info->accessibleName(), QStringLiteral("About review passes"));
        QVERIFY(!info->toolTip().isEmpty());
        dialog->reject();
    }

    void theTeamPageNamesTheReviewAndItsSettingsSendAnUpdate() {
        answers_.insert("team.get", {{"ok", true}, {"team", team(2, "board")}});
        TeamPage page(teams_.get(), "7", "/work/shop");
        page.resize(1280, 900);
        page.show();
        QTRY_VERIFY(page.findChild<QLabel*>("teamPageReview"));
        QCOMPARE(page.findChild<QLabel*>("teamPageReview")->text(),
                 QStringLiteral("2 review passes on the board"));
        QPointer<faifo::Dialog> dialog = teamReviewSettings(&page, teams_.get(), team(2, "board"));
        auto* fields = dialog->findChild<TeamReviewFields*>();
        QCOMPARE(fields->rounds(), 2);
        QCOMPARE(fields->place(), QStringLiteral("board"));
        QVERIFY(dialog->findChild<QLabel*>("teamReviewNote")
                    ->text()
                    .contains("Applies from the next review request"));
        // Nothing changed: Save closes without a request.
        dialog->findChild<faifo::Button*>("teamReviewSave")->click();
        QTRY_VERIFY(!dialog);
        QVERIFY(lastOf("team.update").isEmpty());

        // The daemon's refusal stays in the dialog, in its words.
        answers_.insert("team.update",
                        {{"ok", false},
                         {"error_code", "invalid_payload"},
                         {"error_message", "A team reviews a task in one to five passes before "
                                           "the leader decides."}});
        dialog = teamReviewSettings(&page, teams_.get(), team(2, "board"));
        fields = dialog->findChild<TeamReviewFields*>();
        choosePasses(fields, 3);
        reviewOnPullRequest(fields);
        dialog->findChild<faifo::Button*>("teamReviewSave")->click();
        const QJsonObject update = lastOf("team.update");
        QCOMPARE(update.value("team_id").toString(), QStringLiteral("7"));
        QCOMPARE(update.value("max_rounds").toInt(), 3);
        QCOMPARE(update.value("review_place").toString(), QStringLiteral("pull_request"));
        auto* refusal = dialog->findChild<faifo::Banner*>("teamReviewRefusal");
        QTRY_VERIFY(!refusal->isHidden());
        QVERIFY(refusal->message().contains("one to five passes"));
        QVERIFY(dialog->isVisible());

        // Taken, the dialog closes.
        answers_.remove("team.update");
        dialog->findChild<faifo::Button*>("teamReviewSave")->click();
        QTRY_VERIFY(!dialog);
    }

    // With FAIFOCODE_TEAM_REVIEW_CAPTURE set to a folder, saves New team at its top and at its
    // review rows, and the team's Review settings as they open and with Unlimited chosen, in light
    // and dark at 100 % and 150 %, beside
    // the mock's `--open=new-team` and `--open=team-review`.
    void captureForReview() {
        const QString folder = qEnvironmentVariable("FAIFOCODE_TEAM_REVIEW_CAPTURE");
        if (folder.isEmpty())
            QSKIP("FAIFOCODE_TEAM_REVIEW_CAPTURE is not set.");
        teams_->setReviewUnlimitedSupported(true);
        auto& appearance = faifo::Appearance::instance();
        const auto restore = qScopeGuard([&appearance] {
            appearance.setMode(faifo::Appearance::Mode::Light);
            appearance.setZoom(1.0);
        });
        for (const qreal zoom : {1.0, 1.5}) {
            for (const auto& [mode, theme] : {std::pair(faifo::Appearance::Mode::Light, "light"),
                                              std::pair(faifo::Appearance::Mode::Dark, "dark")}) {
                appearance.setMode(mode);
                appearance.setZoom(zoom);
                TeamPage page(teams_.get(), "7", "/work/shop");
                page.resize(1280, 900);
                page.show();
                page.activateWindow();
                QTRY_VERIFY(page.findChild<QLabel*>("teamPageReview"));
                const auto save = [&, theme = theme](const char* what) {
                    QTest::qWait(250);
                    return page.grab().save(
                        QDir(folder).filePath(QStringLiteral("app-%1-%2-%3.png")
                                                  .arg(QLatin1String(what), QLatin1String(theme))
                                                  .arg(qRound(zoom * 100))));
                };
                QPointer<faifo::Dialog> create =
                    NewTeamForm::present(&page, teams_.get(), "/work/shop", models);
                QVERIFY(save("new-team"));
                auto* scroll = create->findChild<QScrollArea*>("teamDialogScroll");
                scroll->ensureWidgetVisible(create->findChild<QWidget*>("teamReviewMinorRow"), 0,
                                            40);
                QVERIFY(save("new-team-review"));
                create->reject();
                delete create.data();
                QPointer<faifo::Dialog> review = teamReviewSettings(&page, teams_.get(), team());
                QVERIFY(save("team-review"));
                choosePasses(review, 0);
                QVERIFY(save("team-review-unlimited"));
                review->reject();
                delete review.data();
            }
        }
    }
};

QTEST_MAIN(TeamReviewSettingsTest)
#include "TeamReviewSettingsTest.moc"
