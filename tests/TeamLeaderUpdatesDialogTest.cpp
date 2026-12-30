// ADR 2026-12-30: "Leader updates" in Settings → Teams and in a team's menu, against a fake
// engine: what is read, saved, refused and hidden. Run with QT_QPA_PLATFORM=offscreen.
#include "FaifoAppearance.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoChoice.h"
#include "FaifoDialog.h"
#include "FaifoProfile.h"
#include "FaifoSelect.h"
#include "FaifoStyle.h"
#include "FaifoTextField.h"
#include "FaifoToggle.h"
#include "app/SettingsLeaderUpdates.h"
#include "app/SettingsTeamsPage.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamLeaderHoldField.h"
#include "teams/TeamLeaderUpdates.h"
#include "teams/TeamSettingsMenu.h"

#include <QJsonArray>
#include <QLabel>
#include <QMenu>
#include <QPointer>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QtTest>

using namespace faifocode;

namespace {

QJsonObject holds(const int routine, const int reply, const bool info = true) {
    return {{"hold_seconds", routine}, {"reply_hold_seconds", reply}, {"info_rides", info}};
}

} // namespace

class TeamLeaderUpdatesDialogTest final : public QObject {
    Q_OBJECT

  private:
    QList<QPair<QString, QJsonObject>> sent_;
    QJsonObject settings_;
    QJsonObject team_;
    QString refusal_;
    std::unique_ptr<TeamDirectory> teams_;
    std::unique_ptr<QWidget> window_;

    void answer(const QString& type, const QJsonObject& payload,
                const TeamDirectory::Reply& reply) {
        sent_.append({type, payload});
        const bool change = type.endsWith(QStringLiteral(".update"));
        if (change && !refusal_.isEmpty()) {
            reply({{"ok", false}, {"error_message", refusal_}}, refusal_);
            return;
        }
        QJsonObject& kept = type.startsWith(QStringLiteral("team.settings")) ? settings_ : team_;
        if (change)
            for (auto it = payload.begin(); it != payload.end(); ++it)
                if (it.key() != QStringLiteral("team_id"))
                    kept.insert(it.key(), it.value());
        if (type == QStringLiteral("team.list"))
            reply({{"ok", true}, {"teams", QJsonArray{team_}}}, {});
        else
            reply({{"ok", true}, {"settings", settings_}, {"team", team_}}, {});
    }
    SettingsTeamsPage::Requester requester() {
        return [this](const QString& type, const QJsonObject& payload,
                      SettingsTeamsPage::Reply reply) { answer(type, payload, reply); };
    }
    QList<QJsonObject> changes(const QString& type) const {
        QList<QJsonObject> all;
        for (const auto& [sent, payload] : sent_)
            if (sent == type)
                all.append(payload);
        return all;
    }
    static TeamLeaderHoldField* hold(QWidget* root, const char* name) {
        return root->findChild<TeamLeaderHoldField*>(QLatin1String(name));
    }
    // Chooses the item that reads `text`, as a user does.
    static void choose(TeamLeaderHoldField* field, const QString& text) {
        const int index = field->choice()->findText(text);
        QVERIFY2(index >= 0, qPrintable(text));
        field->choice()->setCurrentIndex(index);
        emit field->choice()->activated(index);
    }
    static void type(TeamLeaderHoldField* field, const QString& text) {
        field->field()->selectAll();
        QTest::keyClicks(field->field(), text);
    }
    void startTeams() {
        teams_ = std::make_unique<TeamDirectory>();
        teams_->setTransport([this](const QString& type, const QJsonObject& payload,
                                    TeamDirectory::Reply reply) { answer(type, payload, reply); });
        teams_->setAvailable(true);
    }

  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        faifo::Style::install(*qApp);
        faifo::Profile::setCurrent(faifo::Profile::ketPlus());
    }

    void init() {
        sent_.clear();
        refusal_.clear();
        settings_ = {{"turn_budget", 40},
                     {"leader_updates", holds(120, 30)},
                     {"leader_updates_default", holds(120, 30)}};
        team_ = {{"id", "7"},
                 {"name", "Shop"},
                 {"repository", "/work/shop"},
                 {"leader_updates", QJsonValue::Null},
                 {"members", QJsonArray{}},
                 {"tasks", QJsonArray{}},
                 {"decisions", QJsonArray{}},
                 {"revision", 1}};
        window_ = std::make_unique<QWidget>();
        window_->resize(1200, 900);
        window_->show();
        startTeams();
        sent_.clear();
    }

    void cleanup() {
        window_.reset();
        teams_.reset();
        faifo::Appearance::instance().setZoom(1);
        faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
    }

    void settingsAreReadAndSavedAtOnce() {
        SettingsTeamsPage page(requester());
        page.show();
        auto* section = page.findChild<SettingsLeaderUpdates*>();
        QVERIFY(section && section->isVisible());
        auto* routine = hold(&page, "leaderUpdatesRoutine");
        auto* reply = hold(&page, "leaderUpdatesReply");
        auto* info = page.findChild<faifo::Checkbox*>("leaderUpdatesInfo");
        auto* restore = page.findChild<faifo::Button*>("leaderUpdatesDefaults");
        QCOMPARE(routine->choice()->currentText(), QStringLiteral("2 minutes"));
        QCOMPARE(reply->choice()->currentText(), QStringLiteral("30 seconds"));
        QVERIFY(info->isChecked());
        QVERIFY(!restore->isEnabled());

        choose(routine, "5 minutes");
        QCOMPARE(changes("team.settings.update").last(),
                 (QJsonObject{{"leader_updates", holds(300, 30)}}));
        choose(reply, "Off");
        info->click();
        QCOMPARE(changes("team.settings.update").last(),
                 (QJsonObject{{"leader_updates", holds(300, 0, false)}}));
        QVERIFY(restore->isEnabled());
        // The same choice again sends nothing.
        choose(reply, "Off");
        QCOMPARE(changes("team.settings.update").size(), 3);

        restore->click();
        QCOMPARE(changes("team.settings.update").last(),
                 (QJsonObject{{"leader_updates", holds(120, 30)}}));
        QCOMPARE(routine->choice()->currentText(), QStringLiteral("2 minutes"));
        QVERIFY(info->isChecked());
        QVERIFY(!restore->isEnabled());
    }

    void aTypedNumberIsCheckedInWords() {
        settings_.insert("leader_updates", holds(420, 30));
        SettingsTeamsPage page(requester());
        page.show();
        auto* routine = hold(&page, "leaderUpdatesRoutine");
        QVERIFY(routine->isCustom());
        QCOMPARE(routine->field()->text(), QStringLiteral("7"));
        QVERIFY(routine->field()->isVisible());
        for (const QString& bad : {"0", "16", "x", "1.5"}) {
            type(routine, bad);
            emit routine->field()->editingFinished();
            QCOMPARE(routine->error(), QStringLiteral("Enter a whole number from 1 to 15."));
            QVERIFY(routine->field()->isInvalid());
        }
        QVERIFY(changes("team.settings.update").isEmpty());
        // Another choice is still saved, with the number that was kept.
        choose(hold(&page, "leaderUpdatesReply"), "1 minute");
        QCOMPARE(changes("team.settings.update").last(),
                 (QJsonObject{{"leader_updates", holds(420, 60)}}));
        type(routine, "12");
        QVERIFY(routine->error().isEmpty());
        QCOMPARE(changes("team.settings.update").size(), 1);
        emit routine->field()->editingFinished();
        QCOMPARE(changes("team.settings.update").last(),
                 (QJsonObject{{"leader_updates", holds(720, 60)}}));
    }

    void aRefusalPutsTheKeptValuesBack() {
        SettingsTeamsPage page(requester());
        page.show();
        refusal_ = "The journal refused the change.";
        auto* routine = hold(&page, "leaderUpdatesRoutine");
        choose(routine, "5 minutes");
        QCOMPARE(page.findChild<SettingsLeaderUpdates*>()->error(), refusal_);
        QCOMPARE(routine->choice()->currentText(), QStringLiteral("2 minutes"));
    }

    void anEngineWithoutHoldsShowsNothing() {
        settings_ = {{"turn_budget", 40}};
        SettingsTeamsPage page(requester());
        page.show();
        QVERIFY(!page.findChild<SettingsLeaderUpdates*>()->isVisible());
        team_.remove("leader_updates");
        QMenu menu;
        TeamSettingsMenu entries(menu, teams_.get(), team_);
        QVERIFY(!menu.findChild<QAction*>("teamPageLeaderUpdates"));
    }

    void theMenuOpensTheTeamsOwnValues() {
        QMenu menu;
        TeamSettingsMenu entries(menu, teams_.get(), team_);
        auto* entry = menu.findChild<QAction*>("teamPageLeaderUpdates");
        QVERIFY(entry);
        QCOMPARE(leaderUpdatesSummary(team_), QStringLiteral("As in Settings"));
        QVERIFY(entries.run(entry, window_.get(), {}));
        QTRY_VERIFY(window_->findChild<faifo::Dialog*>("teamLeaderUpdatesDialog"));
    }

    void aTeamGetsItsOwnValuesAndGivesThemBack() {
        settings_.insert("leader_updates", holds(300, 60, false));
        QPointer<faifo::Dialog> dialog = teamLeaderUpdates(window_.get(), teams_.get(), team_);
        auto* follow = dialog->findChild<faifo::Choice*>("teamLeaderUpdatesFollow");
        auto* own = dialog->findChild<faifo::Choice*>("teamLeaderUpdatesOwn");
        auto* save = dialog->findChild<faifo::Button*>("teamLeaderUpdatesSave");
        auto* routine = hold(dialog, "teamLeaderUpdatesRoutine");
        QVERIFY(follow->isChecked());
        QCOMPARE(follow->description(), QStringLiteral("Routine 5 minutes, replies 1 minute"));
        QVERIFY(!routine->isEnabled());
        QVERIFY(!save->isEnabled());
        // Its own values start from those of Settings.
        own->click();
        QVERIFY(routine->isEnabled());
        QCOMPARE(routine->seconds(), 300);
        choose(routine, "Custom…");
        type(routine, "16");
        QVERIFY(!save->isEnabled());
        type(routine, "10");
        QVERIFY(save->isEnabled());
        save->click();
        QCOMPARE(changes("team.update").last(),
                 (QJsonObject{{"team_id", "7"}, {"leader_updates", holds(600, 60, false)}}));
        QTRY_VERIFY(!dialog || !dialog->isOpen());
        QCOMPARE(leaderUpdatesSummary(team_),
                 QStringLiteral("Routine 10 minutes, replies 1 minute"));

        teams_->refresh();
        dialog = teamLeaderUpdates(window_.get(), teams_.get(), team_);
        QVERIFY(dialog->findChild<faifo::Choice*>("teamLeaderUpdatesOwn")->isChecked());
        dialog->findChild<faifo::Choice*>("teamLeaderUpdatesFollow")->click();
        dialog->findChild<faifo::Button*>("teamLeaderUpdatesSave")->click();
        QCOMPARE(changes("team.update").last(),
                 (QJsonObject{{"team_id", "7"}, {"leader_updates", QJsonValue::Null}}));
    }

    void aRefusedSaveKeepsTheDialog() {
        refusal_ = "The journal refused the change.";
        auto* dialog = teamLeaderUpdates(window_.get(), teams_.get(), team_);
        dialog->findChild<faifo::Choice*>("teamLeaderUpdatesOwn")->click();
        auto* save = dialog->findChild<faifo::Button*>("teamLeaderUpdatesSave");
        save->click();
        auto* failure = dialog->findChild<faifo::Banner*>("teamLeaderUpdatesFailure");
        QTRY_VERIFY(failure->isVisible());
        QVERIFY(dialog->isOpen());
        QVERIFY(save->isEnabled());
    }

    // Inside the page's column in both themes and zoom steps, with an error too.
    // FAIFOCODE_LEADER_UPDATES_CAPTURE (a folder) saves the section and the dialog.
    void itFitsInBothThemes_data() {
        QTest::addColumn<bool>("dark");
        QTest::addColumn<double>("zoom");
        QTest::newRow("light") << false << 1.0;
        QTest::newRow("dark") << true << 1.0;
        QTest::newRow("large") << false << 1.5;
    }
    void itFitsInBothThemes() {
        QFETCH(bool, dark);
        QFETCH(double, zoom);
        faifo::Appearance::instance().setMode(dark ? faifo::Appearance::Mode::Dark
                                                   : faifo::Appearance::Mode::Light);
        faifo::Appearance::instance().setZoom(zoom);
        settings_.insert("leader_updates", holds(420, 30));
        SettingsTeamsPage page(requester());
        page.resize(int(680 * zoom), int(900 * zoom));
        page.show();
        // As a window of its own it must let go of the focus before it is destroyed.
        const auto hide = qScopeGuard([&page] { page.hide(); });
        auto* routine = hold(&page, "leaderUpdatesRoutine");
        type(routine, "16");
        emit routine->field()->editingFinished();
        QTest::qWait(50);
        for (QWidget* part :
             {static_cast<QWidget*>(routine->field()), static_cast<QWidget*>(routine->choice()),
              static_cast<QWidget*>(page.findChild<QWidget*>("leaderUpdatesInfo")),
              static_cast<QWidget*>(page.findChild<QWidget*>("leaderUpdatesDefaults"))}) {
            const QRect place(part->mapTo(&page, QPoint()), part->size());
            QVERIFY2(page.rect().contains(place), qPrintable(part->objectName()));
        }
        QVERIFY(!QRect(routine->field()->mapTo(&page, QPoint()), routine->field()->size())
                     .intersects(QRect(routine->choice()->mapTo(&page, QPoint()),
                                       routine->choice()->size())));
        // Its controls grow with the zoom, live too, so a choice is not cut.
        QCOMPARE(routine->width(), qRound(200 * zoom));
        faifo::Appearance::instance().setZoom(1.25);
        QCOMPARE(hold(&page, "leaderUpdatesReply")->width(), 250);
        faifo::Appearance::instance().setZoom(zoom);
        QTest::qWait(50);
        auto* dialog = teamLeaderUpdates(window_.get(), teams_.get(), team_);
        dialog->findChild<faifo::Choice*>("teamLeaderUpdatesOwn")->click();
        QTest::qWait(100);
        // The cards are as tall as their text, so what is below them is not pushed out.
        for (const char* name : {"teamLeaderUpdatesFollow", "teamLeaderUpdatesOwn"}) {
            const auto* card = dialog->findChild<faifo::Choice*>(name);
            QCOMPARE(card->height(), card->heightForWidth(card->width()));
        }
        const QString capture = qEnvironmentVariable("FAIFOCODE_LEADER_UPDATES_CAPTURE");
        if (!capture.isEmpty()) {
            const QString name = QString::fromLatin1(QTest::currentDataTag());
            QVERIFY(page.grab().save(capture + "/settings-" + name + ".png"));
            QVERIFY(window_->grab().save(capture + "/dialog-" + name + ".png"));
        }
    }
};

QTEST_MAIN(TeamLeaderUpdatesDialogTest)
#include "TeamLeaderUpdatesDialogTest.moc"
