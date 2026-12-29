// teams.refresh/1 on the desktop: the menu entries, Refresh team… and Past rounds…, against a
// fake engine. Run with QT_QPA_PLATFORM=offscreen. With FAIFOCODE_TEAM_REFRESH_CAPTURE set to a
// folder, captureForReview saves both dialogs, light and dark.
#include "FaifoAppearance.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoProfile.h"
#include "FaifoSegmentedControl.h"
#include "FaifoStyle.h"
#include "FaifoToggle.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamRefreshDialogs.h"
#include "teams/TeamSettingsMenu.h"
#include "ui/Theme.h"

#include <QDir>
#include <QJsonArray>
#include <QLabel>
#include <QMenu>
#include <QPointer>
#include <QStandardPaths>
#include <QtTest>

using namespace faifocode;

namespace {

QJsonObject team() {
    const QJsonArray members{
        QJsonObject{{"session_id", "lead"}, {"role", "leader"}, {"title", "Lead Shop"}},
        QJsonObject{{"session_id", "dev"}, {"role", "developer"}, {"title", "Checkout"}}};
    return {{"id", "7"},     {"name", "Shop"},          {"members", members},
            {"revision", 4}, {"tasks", QJsonArray{}},   {"decisions", QJsonArray{}},
            {"goal", "Go"},  {"repository", "/w/shop"}, {"merge_policy", "leader"}};
}

QJsonObject refreshState(const QJsonArray& blockers) {
    const QJsonArray staying{QJsonObject{{"id", "T-13"}, {"reason", "open"}}};
    const QJsonObject stay{{"tasks", staying}, {"tasks_total", 1}, {"decisions", 0}};
    return {{"round", 1},
            {"available", blockers.isEmpty()},
            {"blockers", blockers},
            {"archive", QJsonObject{{"tasks", 12}, {"decisions", 4}}},
            {"stay", stay},
            {"fresh_members", QJsonObject{{"developers", 1}, {"reviewers", 0}}}};
}

const QJsonObject roundHeader{{"round", 1},
                              {"started_at", "2026-12-20T02:00:00.000Z"},
                              {"refreshed_at", "2026-12-24T09:00:00.000Z"},
                              {"tasks", 2},
                              {"decisions", 1},
                              {"history_deleted", true}};

} // namespace

class TeamRefreshDialogTest final : public QObject {
    Q_OBJECT

  private:
    QList<QPair<QString, QJsonObject>> sent_;
    QJsonArray blockers_;
    QString refusal_;
    std::unique_ptr<TeamDirectory> teams_;
    std::unique_ptr<QWidget> window_;

    void answer(const QString& type, const QJsonObject& payload,
                const TeamDirectory::Reply& reply) {
        if (type == "team.list") {
            reply({{"ok", true}, {"teams", QJsonArray{team()}}}, {});
        } else if (type == "team.get") {
            reply({{"ok", true}, {"team", team()}, {"refresh", refreshState(blockers_)}}, {});
        } else if (type == "team.refresh") {
            if (refusal_.isEmpty())
                reply({{"ok", true}, {"team", team()}, {"round", 2}}, {});
            else
                reply({{"ok", false}, {"error_message", refusal_}}, refusal_);
        } else if (type == "team.rounds.list") {
            reply({{"ok", true}, {"rounds", QJsonArray{roundHeader}}, {"has_more", false}}, {});
        } else if (type == "team.round.get") {
            const QString section = payload.value("section").toString();
            const bool first = !payload.contains("before");
            QJsonObject row{{"id", first ? "T-2" : "T-1"}, {"title", "Archived work"}};
            if (section == "decisions")
                row = {{"id", "D-1"}, {"question", "Which form?"}, {"answer", "Summary rows"}};
            else if (section == "updates")
                row = {{"id", 5}, {"text", "T-2 is done."}, {"at", "2026-12-23T09:00:00.000Z"}};
            QJsonObject result{{"ok", true},
                               {"round", roundHeader},
                               {"section", section},
                               {section, QJsonArray{row}},
                               {"has_more", section == "tasks" && first}};
            if (section == "tasks" && first)
                result.insert("next_before", 2);
            reply(result, {});
        } else if (type == "team.task.get") {
            reply(
                {{"ok", true},
                 {"task",
                  QJsonObject{
                      {"id", payload.value("task_id")},
                      {"title", "Archived work"},
                      {"description", "What it asked for."},
                      {"criteria", QJsonArray{QJsonObject{{"text", "Rows match"}, {"met", true}}}},
                      {"history", QJsonArray{QJsonObject{{"at", "2026-12-23T09:00:00.000Z"},
                                                         {"text", "Done."}}}},
                      {"history_start", 0}}}},
                {});
        }
    }

    QJsonObject last(const QString& type) const {
        for (auto it = sent_.crbegin(); it != sent_.crend(); ++it)
            if (it->first == type)
                return it->second;
        return {};
    }
    template <typename T> T* child(const char* name) const {
        return window_->findChild<T*>(QLatin1String(name));
    }
    bool shows(const char* name, const QString& part) const {
        const auto* label = child<QLabel>(name);
        return label && label->text().contains(part);
    }

  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        faifo::Style::install(*qApp);
        faifo::Profile::setCurrent(faifo::Profile::ketPlus());
    }

    void init() {
        sent_.clear();
        blockers_ = {};
        refusal_.clear();
        window_ = std::make_unique<QWidget>();
        window_->resize(1280, 900);
        window_->show();
        teams_ = std::make_unique<TeamDirectory>();
        teams_->setTransport(
            [this](const QString& type, const QJsonObject& payload, TeamDirectory::Reply reply) {
                sent_.append({type, payload});
                answer(type, payload, reply);
            });
        teams_->setAvailable(true);
    }

    void cleanup() {
        window_.reset();
        teams_.reset();
        faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
    }

    void anOlderEngineShowsNeitherEntry() {
        QMenu without;
        const TeamSettingsMenu old(without, teams_.get(), team());
        QVERIFY(!without.findChild<QAction*>("teamPageRefreshTeam"));
        QVERIFY(!without.findChild<QAction*>("teamPagePastRounds"));
        teams_->setRefreshSupported(true);
        QMenu with;
        const TeamSettingsMenu current(with, teams_.get(), team());
        QVERIFY(with.findChild<QAction*>("teamPageRefreshTeam"));
        QVERIFY(with.findChild<QAction*>("teamPagePastRounds"));
    }

    void aBusyTeamSaysWhatBlocksAndSendsNothing() {
        blockers_ = {QJsonObject{{"kind", "task_in_progress"}, {"task_id", "T-13"}},
                     QJsonObject{{"kind", "member_running"}, {"session_id", "dev"}},
                     QJsonObject{{"kind", "something_new"}}};
        QPointer<faifo::Dialog> dialog = teamRefreshDialog(window_.get(), teams_.get(), team());
        auto* confirm = child<faifo::Button>("teamRefreshConfirm");
        QVERIFY(confirm && !confirm->isEnabled());
        auto* banner = child<faifo::Banner>("teamRefreshBlockers");
        QVERIFY(banner->isVisible());
        QString said;
        for (const QLabel* label : banner->findChildren<QLabel*>())
            said += label->text() + '\n';
        QVERIFY2(said.contains("T-13 is in progress."), qPrintable(said));
        QVERIFY2(said.contains("Checkout is running a turn."), qPrintable(said));
        QVERIFY2(said.contains("The team is busy."), qPrintable(said));
        // It becomes free without a new revision: the dialog asks again.
        blockers_ = {};
        QTRY_VERIFY_WITH_TIMEOUT(confirm->isEnabled(), 6000);
        QVERIFY(!banner->isVisible());
        QVERIFY(last("team.refresh").isEmpty());
    }

    void theIntroSaysWhatThisEngineDoesToTheLeader_data() {
        QTest::addColumn<bool>("hands");
        QTest::addColumn<QString>("said");
        QTest::addColumn<QString>("unsaid");
        QTest::newRow("hands over")
            << true << "The leader writes a handover note" << "keeps its context";
        QTest::newRow("older engine")
            << false << "The leader keeps its context and chat." << "handover";
    }
    void theIntroSaysWhatThisEngineDoesToTheLeader() {
        QFETCH(bool, hands);
        QFETCH(QString, said);
        QFETCH(QString, unsaid);
        teams_->setLeaderHandoverSupported(hands);
        QPointer<faifo::Dialog> dialog = teamRefreshDialog(window_.get(), teams_.get(), team());
        QVERIFY(shows("teamRefreshIntro", said));
        QVERIFY(!shows("teamRefreshIntro", unsaid));
        delete dialog;
    }

    void refreshKeepsHistoryUnlessTicked_data() {
        QTest::addColumn<bool>("tick");
        QTest::newRow("kept") << false;
        QTest::newRow("deleted") << true;
    }
    void refreshKeepsHistoryUnlessTicked() {
        QFETCH(bool, tick);
        QPointer<faifo::Dialog> dialog = teamRefreshDialog(window_.get(), teams_.get(), team());
        QVERIFY(shows("teamRefreshArchive", "12 done tasks, 4 closed decisions"));
        QVERIFY(shows("teamRefreshStaying", "1 task and 0 decisions stay"));
        QVERIFY(shows("teamRefreshStaying", "T-13 · not done"));
        auto* box = child<faifo::Checkbox>("teamRefreshDeleteHistory");
        QVERIFY(!box->isChecked());
        QVERIFY(!child<QLabel>("teamRefreshDeleteWarning")->isVisible());
        if (tick) {
            box->click();
            QVERIFY(child<QLabel>("teamRefreshDeleteWarning")->isVisible());
        }
        child<faifo::Button>("teamRefreshConfirm")->click();
        const QJsonObject payload = last("team.refresh");
        QCOMPARE(payload.value("team_id").toString(), "7");
        QCOMPARE(payload.value("expected_revision").toInt(), 4);
        QCOMPARE(payload.value("delete_history"), QJsonValue(tick));
        QTRY_VERIFY(!dialog || !dialog->isVisible());
    }

    void aRefusalStaysOpenAndSaysWhy() {
        refusal_ = "The team changed; look again.";
        QPointer<faifo::Dialog> dialog = teamRefreshDialog(window_.get(), teams_.get(), team());
        child<faifo::Button>("teamRefreshConfirm")->click();
        auto* banner = child<faifo::Banner>("teamRefreshRefusal");
        QVERIFY(dialog && dialog->isVisible());
        QVERIFY(banner->isVisible());
    }

    void pastRoundsAreReadThrough() {
        teamPastRoundsDialog(window_.get(), teams_.get(), team());
        QTRY_VERIFY(child<faifo::Button>("teamRoundOpen1"));
        child<faifo::Button>("teamRoundOpen1")->click();
        QTRY_VERIFY(child<faifo::Button>("teamRoundTaskT-2"));
        QVERIFY(shows("teamRoundSummary", "chat history deleted"));
        child<faifo::Button>("teamRoundMore")->click();
        QTRY_VERIFY(child<faifo::Button>("teamRoundTaskT-1"));
        QCOMPARE(last("team.round.get").value("before").toInt(), 2);
        child<faifo::Button>("teamRoundTaskT-1")->click();
        QTRY_VERIFY(shows("teamRoundTaskDescription", "What it asked for."));
        QCOMPARE(last("team.task.get").value("round").toInt(), 1);
        child<faifo::Button>("teamRoundTaskBack")->click();
        QTRY_VERIFY(child<faifo::SegmentedControl>("teamRoundSections"));
        emit child<faifo::SegmentedControl>("teamRoundSections")->activated(1);
        QCOMPARE(last("team.round.get").value("section").toString(), "decisions");
        QTest::qWait(20);
        emit child<faifo::SegmentedControl>("teamRoundSections")->activated(2);
        QCOMPARE(last("team.round.get").value("section").toString(), "updates");
        QTest::qWait(20);
        child<faifo::Button>("teamRoundsBack")->click();
        QTRY_VERIFY(child<faifo::Button>("teamRoundOpen1"));
        // Nothing here writes.
        for (const auto& [type, payload] : std::as_const(sent_))
            QVERIFY2(type == "team.list" || type == "team.rounds.list" ||
                         type == "team.round.get" || type == "team.task.get",
                     qPrintable(type));
    }

    void bothDialogsFitEveryZoom() {
        for (const qreal zoom : {0.8, 1.0, 1.25, 1.5, 2.0}) {
            faifo::Appearance::instance().setZoom(zoom);
            for (const bool rounds : {false, true}) {
                QPointer<faifo::Dialog> dialog =
                    rounds ? teamPastRoundsDialog(window_.get(), teams_.get(), team())
                           : teamRefreshDialog(window_.get(), teams_.get(), team());
                QTest::qWait(60);
                QVERIFY2(dialog->rect().contains(dialog->card()->geometry()),
                         qPrintable(QString::number(zoom)));
                delete dialog.data();
            }
        }
        faifo::Appearance::instance().setZoom(1);
    }

    void captureForReview() {
        const QString folder = qEnvironmentVariable("FAIFOCODE_TEAM_REFRESH_CAPTURE");
        if (folder.isEmpty())
            QSKIP("FAIFOCODE_TEAM_REFRESH_CAPTURE is not set.");
        ThemeManager theme(*qApp);
        for (const bool dark : {false, true}) {
            theme.setMode(dark ? ThemeManager::Mode::Dark : ThemeManager::Mode::Light);
            faifo::Appearance::instance().setMode(dark ? faifo::Appearance::Mode::Dark
                                                       : faifo::Appearance::Mode::Light);
            const QString suffix = dark ? "dark" : "light";
            const auto shoot = [&](const QString& name) {
                QTest::qWait(250);
                QVERIFY(window_->grab().save(QDir(folder).filePath(name + '-' + suffix + ".png")));
            };
            QPointer<faifo::Dialog> dialog = teamRefreshDialog(window_.get(), teams_.get(), team());
            child<faifo::Checkbox>("teamRefreshDeleteHistory")->click();
            shoot("refresh");
            delete dialog.data();
            blockers_ = {QJsonObject{{"kind", "member_running"}, {"session_id", "dev"}}};
            dialog = teamRefreshDialog(window_.get(), teams_.get(), team());
            shoot("refresh-busy");
            delete dialog.data();
            blockers_ = {};
            dialog = teamPastRoundsDialog(window_.get(), teams_.get(), team());
            shoot("rounds");
            child<faifo::Button>("teamRoundOpen1")->click();
            shoot("round");
            delete dialog.data();
        }
    }
};

QTEST_MAIN(TeamRefreshDialogTest)
#include "TeamRefreshDialogTest.moc"
