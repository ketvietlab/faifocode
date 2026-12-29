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
#include "FaifoTextArea.h"
#include "FaifoToggle.h"
#include "teams/TeamCommands.h"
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
#include <QTextEdit>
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
    // The handover draft of the fake engine; empty without one.
    QJsonObject draft_;
    QString note_;
    // Requests ending in this are not answered; `held_` answers the last one once `hold_`
    // is cleared.
    QString hold_;
    std::function<void()> held_;
    // The engine refuses to store a note with this code.
    QString saveError_;
    // team.worktrees.list, or why it fails; `keeps_` is what a refresh could not remove.
    QJsonArray rows_;
    QString listError_;
    QString keeps_;

    QJsonObject drafting() const {
        QJsonObject shown = team();
        if (!draft_.isEmpty())
            shown.insert("leader_handover", draft_);
        return shown;
    }
    void draftState(const QString& state) {
        draft_.insert("state", state);
        draft_.insert("revision", draft_.value("revision").toInt() + 1);
    }
    bool answerDraft(const QString& type, const QJsonObject& payload,
                     const TeamDirectory::Reply& reply) {
        if (!type.startsWith("team.refresh_handover."))
            return false;
        if (type.endsWith("save") && !saveError_.isEmpty()) {
            reply({{"ok", false}, {"error_code", saveError_}, {"error_message", "Too long."}},
                  "Too long.");
            return true;
        }
        if (type.endsWith("prepare")) {
            draft_ = {{"source", "refresh_draft"},
                      {"state", "writing"},
                      {"draft_id", "d1"},
                      {"revision", 0},
                      {"started_at", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}};
        } else if (type.endsWith("save") &&
                   payload.value("revision").toInt() != draft_.value("revision").toInt()) {
            reply({{"ok", false}, {"error_code", "stale_draft"}, {"error_message", "Changed."}},
                  "Changed.");
            return true;
        } else if (type.endsWith("save")) {
            note_ = payload.value("note").toString();
            draftState("drafted");
        } else if (type.endsWith("discard")) {
            draft_ = {};
        }
        QJsonObject result{{"ok", true}, {"team", drafting()}};
        if (!draft_.isEmpty())
            result.insert("draft", draft_);
        if (type.endsWith(".get"))
            result = {{"ok", true},
                      {"draft", draft_},
                      {"note", note_},
                      {"written_note", "Rules\n- Merge only"},
                      {"board", QJsonObject{{"tasks", QJsonArray{QJsonObject{{"id", "T-13"},
                                                                             {"title", "Refund"}}}},
                                            {"tasks_total", 1}}},
                      {"leader_context_tokens", 84000}};
        reply(result, {});
        return true;
    }
    static QJsonObject worktree(const QString& name, const QString& task, const int uncommitted,
                                const QString& blocked, const QStringList& frees) {
        return {{"path", "/repositories/app-" + name},
                {"branch", "feat/" + name},
                {"task_id", task},
                {"task_state", blocked.isEmpty() ? "done" : "in_progress"},
                {"size_bytes", 1048576},
                {"uncommitted", uncommitted},
                {"unpushed", 0},
                {"blocked", blocked},
                {"mark", name + "-mark"},
                {"frees_task_ids", QJsonArray::fromStringList(frees)}};
    }
    static QJsonArray threeGroups() {
        return {worktree("clean", "T-13", 0, {}, {"T-13"}), worktree("dirty", "T-14", 2, {}, {}),
                worktree("open", "T-15", 0, "T-15 is not done; its worktree stays.", {})};
    }
    faifo::Dialog* openWorktreeDialog() {
        teams_->setRefreshWorktreesSupported(true);
        return teamRefreshDialog(window_.get(), teams_.get(), team());
    }
    faifo::Checkbox* worktreeBox(const QString& name) const {
        for (auto* box : window_->findChildren<faifo::Checkbox*>("teamDeleteWorktree"))
            if (box->property("path").toString() == "/repositories/app-" + name)
                return box;
        return nullptr;
    }
    faifo::Button* button(const char* name) const { return child<faifo::Button>(name); }
    faifo::Dialog* openDraftDialog() {
        teams_->setRefreshDraftSupported(true);
        return teamRefreshDialog(window_.get(), teams_.get(), team());
    }
    std::unique_ptr<TeamDirectory> teams_;
    std::unique_ptr<QWidget> window_;

    void answer(const QString& type, const QJsonObject& payload,
                const TeamDirectory::Reply& reply) {
        if (!hold_.isEmpty() && type.endsWith(hold_)) {
            held_ = [this, type, payload, reply] { answer(type, payload, reply); };
            return;
        }
        // Stands for a change of the team that the dialog hears of.
        if (type == "team.touch") {
            reply({{"ok", true}, {"team", drafting()}}, {});
            return;
        }
        if (answerDraft(type, payload, reply))
            return;
        if (type == "team.list") {
            reply({{"ok", true}, {"teams", QJsonArray{team()}}}, {});
        } else if (type == "team.get") {
            reply({{"ok", true}, {"team", drafting()}, {"refresh", refreshState(blockers_)}}, {});
        } else if (type == "team.worktrees.list") {
            if (listError_.isEmpty())
                reply({{"ok", true}, {"worktrees", rows_}}, {});
            else
                reply({{"ok", false}, {"error_message", listError_}}, listError_);
        } else if (type == "team.refresh" && !keeps_.isEmpty()) {
            const QJsonObject stays{{"path", "/repositories/app-clean"}, {"reason", keeps_}};
            QJsonObject worktrees;
            worktrees.insert("removed", QJsonArray{});
            worktrees.insert("kept", QJsonArray{stays});
            QJsonObject result{{"ok", true}, {"round", 2}};
            result.insert("team", team());
            result.insert("worktrees", worktrees);
            reply(result, {});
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
                               {"handover", QJsonObject{{"note", "Rules\n- Merge only"},
                                                        {"written_by", "leader"},
                                                        {"edited", false},
                                                        {"board", QJsonObject{}}}},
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
        draft_ = {};
        note_.clear();
        hold_.clear();
        held_ = nullptr;
        saveError_.clear();
        rows_ = {};
        listError_.clear();
        keeps_.clear();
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

    void theUserReadsAndEditsBeforeTheRefresh() {
        QPointer<faifo::Dialog> dialog = openDraftDialog();
        auto* write = button("teamDraftWrite");
        QVERIFY(write && write->isVisible() && write->isEnabled());
        QVERIFY(!button("teamRefreshConfirm")->isVisible());
        write->click();
        QCOMPARE(last("team.refresh_handover.prepare").value("expected_revision").toInt(), 4);
        QTRY_VERIFY(button("teamDraftStop")->isVisible());
        QVERIFY(shows("teamDraftElapsed", "Leader is writing, "));

        // Closing keeps the draft; opening again shows where it is.
        dialog->reject();
        QTRY_VERIFY(!dialog);
        note_ = "Rules\n- Merge only";
        draftState("drafted");
        dialog = openDraftDialog();
        QTRY_VERIFY(button("teamRefreshConfirm")->isVisible());
        QCOMPARE(dialog->title(), QStringLiteral("Read the handover"));
        QVERIFY(last("team.refresh_handover.discard").isEmpty());

        button("teamDraftEdit")->click();
        auto* editor = child<faifo::TextArea>("teamDraftText");
        QVERIFY(editor);
        editor->editor()->setPlainText("Rules\n- Show a mock");
        button("teamDraftDone")->click();
        QCOMPARE(last("team.refresh_handover.save").value("note").toString(),
                 QStringLiteral("Rules\n- Show a mock"));
        QTRY_VERIFY(button("teamRefreshConfirm")->isVisible());
        QTRY_VERIFY(button("teamRefreshConfirm")->isEnabled());
        button("teamRefreshConfirm")->click();
        const QJsonObject handover = last("team.refresh").value("handover").toObject();
        QCOMPARE(handover.value("draft_id").toString(), QStringLiteral("d1"));
        QCOMPARE(handover.value("revision").toInt(), draft_.value("revision").toInt());
    }

    void aFailedHandoverOffersThreeWaysOn() {
        draft_ = {{"source", "refresh_draft"},
                  {"state", "failed"},
                  {"draft_id", "d1"},
                  {"revision", 0},
                  {"error", "Its provider reached the usage limit."}};
        (void)openDraftDialog();
        QTRY_VERIFY(button("teamDraftRetry")->isVisible());
        QVERIFY(button("teamDraftOwn")->isVisible());
        QVERIFY(button("teamDraftBoardOnly")->isVisible());
        QVERIFY(child<faifo::Banner>("teamDraftFailure"));
        button("teamDraftOwn")->click();
        QTRY_VERIFY(button("teamDraftDone")->isVisible());
        QVERIFY(last("team.refresh_handover.save")
                    .value("note")
                    .toString()
                    .startsWith("Waiting for the owner"));
    }

    void aTextChangedElsewhereLeavesTheChoiceToTheUser() {
        draft_ = {
            {"source", "refresh_draft"}, {"state", "drafted"}, {"draft_id", "d1"}, {"revision", 1}};
        note_ = "Theirs";
        (void)openDraftDialog();
        QTRY_VERIFY(button("teamDraftEdit")->isVisible());
        button("teamDraftEdit")->click();
        auto* editor = child<faifo::TextArea>("teamDraftText");
        editor->editor()->setPlainText("Mine");
        // Saved by another device meanwhile.
        draftState("drafted");
        note_ = "Theirs, newer";
        button("teamDraftDone")->click();
        QTRY_VERIFY(button("teamDraftKeepMine")->isVisible());
        QCOMPARE(editor->text(), QStringLiteral("Mine"));
        QCOMPARE(note_, QStringLiteral("Theirs, newer"));
        button("teamDraftKeepMine")->click();
        QTRY_COMPARE(note_, QStringLiteral("Mine"));
    }

    void refreshWaitsForTheTextThatIsShown() {
        draft_ = {
            {"source", "refresh_draft"}, {"state", "drafted"}, {"draft_id", "d1"}, {"revision", 1}};
        note_ = "Read";
        (void)openDraftDialog();
        QTRY_VERIFY(button("teamRefreshConfirm")->isEnabled());
        // Saved by another device; its text is still on the way.
        draftState("drafted");
        note_ = "Unread";
        hold_ = "refresh_handover.get";
        teams_->commands()->send("touch", {}, "team.touch", {},
                                 [](const QJsonObject&, const QString&) {});
        QTRY_VERIFY(held_);
        QVERIFY(!button("teamRefreshConfirm")->isEnabled());
        QVERIFY(!button("teamDraftEdit")->isEnabled());
        hold_.clear();
        held_();
        QTRY_VERIFY(button("teamRefreshConfirm")->isEnabled());
        QVERIFY(button("teamDraftEdit")->isEnabled());
        button("teamRefreshConfirm")->click();
        QCOMPARE(last("team.refresh").value("handover").toObject().value("revision").toInt(), 2);
    }

    void aRefusedSaveKeepsTheText() {
        draft_ = {
            {"source", "refresh_draft"}, {"state", "drafted"}, {"draft_id", "d1"}, {"revision", 1}};
        note_ = "Old";
        (void)openDraftDialog();
        QTRY_VERIFY(button("teamDraftEdit")->isVisible());
        button("teamDraftEdit")->click();
        auto* editor = child<faifo::TextArea>("teamDraftText");
        editor->editor()->setPlainText("Mine");
        saveError_ = "note_too_large";
        button("teamDraftDone")->click();
        button("teamDraftDone")->click();
        // Still editing: nothing was taken for stored.
        QVERIFY(button("teamDraftDone")->isVisible());
        QCOMPARE(editor->text(), QStringLiteral("Mine"));
        saveError_.clear();
        button("teamDraftDone")->click();
        QTRY_VERIFY(button("teamRefreshConfirm")->isVisible());
        QCOMPARE(note_, QStringLiteral("Mine"));
    }

    void closingDuringASaveKeepsWhatWasTypedSince() {
        draft_ = {
            {"source", "refresh_draft"}, {"state", "drafted"}, {"draft_id", "d1"}, {"revision", 1}};
        note_ = "Old";
        QPointer<faifo::Dialog> dialog = openDraftDialog();
        QTRY_VERIFY(button("teamDraftEdit")->isVisible());
        button("teamDraftEdit")->click();
        auto* editor = child<faifo::TextArea>("teamDraftText");
        hold_ = "refresh_handover.save";
        editor->editor()->setPlainText("First");
        QTRY_VERIFY(held_);
        editor->editor()->setPlainText("Second");
        dialog->reject();
        QTRY_VERIFY(!dialog);
        hold_.clear();
        held_();
        QTRY_COMPARE(note_, QStringLiteral("Second"));
    }

    void doneStoresWhatWasTypedWhileItWaited() {
        draft_ = {
            {"source", "refresh_draft"}, {"state", "drafted"}, {"draft_id", "d1"}, {"revision", 1}};
        note_ = "Old";
        (void)openDraftDialog();
        QTRY_VERIFY(button("teamDraftEdit")->isVisible());
        button("teamDraftEdit")->click();
        auto* editor = child<faifo::TextArea>("teamDraftText");
        editor->editor()->setPlainText("First");
        hold_ = "refresh_handover.save";
        button("teamDraftDone")->click();
        QTRY_VERIFY(held_);
        editor->editor()->setPlainText("Second");
        hold_.clear();
        held_();
        QTRY_VERIFY(button("teamRefreshConfirm")->isVisible());
        QCOMPARE(note_, QStringLiteral("Second"));
    }

    void anotherHandoverDisablesWriting() {
        draft_ = {{"source", "user"}, {"state", "writing"}};
        (void)openDraftDialog();
        QTRY_VERIFY(child<faifo::Banner>("teamDraftHandingOver")->isVisible());
        QVERIFY(!button("teamDraftWrite")->isEnabled());
    }

    void stoppingDropsTheDraft() {
        (void)openDraftDialog();
        button("teamDraftWrite")->click();
        QTRY_VERIFY(button("teamDraftStop")->isVisible());
        button("teamDraftStop")->click();
        QCOMPARE(last("team.refresh_handover.discard").value("draft_id").toString(),
                 QStringLiteral("d1"));
        QTRY_VERIFY(button("teamDraftWrite")->isVisible());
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

    void tickedWorktreesGoWithTheRefreshAndTheCountsFollow() {
        rows_ = threeGroups();
        QPointer<faifo::Dialog> dialog = openWorktreeDialog();
        QCOMPARE(last("team.worktrees.list").value("purpose").toString(), "refresh");
        // Only the one with nothing to lose is ticked; the unfinished task's is locked.
        QVERIFY(worktreeBox("clean")->isChecked());
        QVERIFY(!worktreeBox("dirty")->isChecked());
        QVERIFY(!worktreeBox("open")->isEnabled());
        QVERIFY(shows("teamRefreshArchive", "13 done tasks"));
        QVERIFY(shows("teamRefreshStaying", "0 tasks and 0 decisions stay"));
        QVERIFY(!shows("teamRefreshStaying", "T-13"));
        worktreeBox("clean")->click();
        QVERIFY(shows("teamRefreshArchive", "12 done tasks"));
        QVERIFY(shows("teamRefreshStaying", "T-13 · not done"));
        worktreeBox("clean")->click();
        worktreeBox("dirty")->click();
        QVERIFY(child<QWidget>("teamDeleteWorktreeLoses")->isVisible());

        child<faifo::Button>("teamRefreshConfirm")->click();
        const QJsonArray sent = last("team.refresh").value("worktrees").toArray();
        QCOMPARE(sent.size(), 2);
        QCOMPARE(sent.first().toObject(),
                 (QJsonObject{{"path", "/repositories/app-clean"}, {"mark", "clean-mark"}}));
        QTRY_VERIFY(!dialog || !dialog->isVisible());
    }

    void theTicksStayThroughTheHandoverSteps() {
        rows_ = threeGroups();
        teams_->setRefreshWorktreesSupported(true);
        QPointer<faifo::Dialog> dialog = openDraftDialog();
        worktreeBox("dirty")->click();
        button("teamDraftWrite")->click();
        QTRY_VERIFY(button("teamDraftStop")->isVisible());
        QVERIFY(!worktreeBox("dirty")->isVisible());
        note_ = "Rules";
        draftState("drafted");
        teams_->request("team.touch", {}, {});
        dialog->reject();
        QTRY_VERIFY(!dialog);
        // Opened again on the read step the list is there to see, with the safe one ticked.
        dialog = openDraftDialog();
        QTRY_VERIFY(button("teamRefreshConfirm")->isEnabled());
        QVERIFY(worktreeBox("clean")->isVisible());
        QVERIFY(worktreeBox("clean")->isChecked());
        // The counts are there too and follow a tick made on this step.
        QVERIFY(child<QWidget>("teamRefreshArchive")->isVisible());
        QVERIFY(child<QWidget>("teamRefreshStaying")->isVisible());
        QVERIFY(shows("teamRefreshArchive", "13 done tasks"));
        // Unticked there, it stays unticked through Edit and another opening.
        worktreeBox("clean")->click();
        QVERIFY(shows("teamRefreshArchive", "12 done tasks"));
        QVERIFY(shows("teamRefreshStaying", "T-13 · not done"));
        button("teamDraftEdit")->click();
        QVERIFY(!worktreeBox("clean")->isVisible());
        button("teamDraftDone")->click();
        QTRY_VERIFY(worktreeBox("clean")->isVisible());
        dialog->reject();
        QTRY_VERIFY(!dialog);
        dialog = openDraftDialog();
        QTRY_VERIFY(button("teamRefreshConfirm")->isEnabled());
        QVERIFY(worktreeBox("clean")->isVisible());
        QVERIFY(!worktreeBox("clean")->isChecked());
        button("teamRefreshConfirm")->click();
        QVERIFY(!last("team.refresh").contains("worktrees"));
    }

    void aListReadAgainThatFailsForgetsTheOldOne() {
        rows_ = threeGroups();
        refusal_ = "The team changed; look again.";
        QPointer<faifo::Dialog> dialog = openWorktreeDialog();
        worktreeBox("dirty")->click();
        listError_ = "Git did not answer.";
        auto* confirm = child<faifo::Button>("teamRefreshConfirm");
        confirm->click();
        QCOMPARE(last("team.refresh").value("worktrees").toArray().size(), 2);
        QTRY_VERIFY(child<QWidget>("teamDeleteWorktreeError")->isVisible());
        QTRY_VERIFY(!worktreeBox("dirty"));
        QVERIFY(!child<QWidget>("teamDeleteWorktreeLoses")->isVisible());
        QTRY_VERIFY(confirm->isEnabled());
        confirm->click();
        QVERIFY(!last("team.refresh").contains("worktrees"));
    }

    void aTickDoesNotFollowAWorktreeThatChanged() {
        rows_ = threeGroups();
        refusal_ = "The team changed; look again.";
        QPointer<faifo::Dialog> dialog = openWorktreeDialog();
        worktreeBox("dirty")->click();
        QJsonObject changed = rows_.at(1).toObject();
        changed.insert("mark", "dirty-mark-2");
        changed.insert("uncommitted", 3);
        rows_.replace(1, changed);
        auto* confirm = child<faifo::Button>("teamRefreshConfirm");
        confirm->click();
        QTRY_VERIFY(worktreeBox("dirty") && !worktreeBox("dirty")->isChecked());
        QTRY_VERIFY(confirm->isEnabled());
        confirm->click();
        const QJsonArray sent = last("team.refresh").value("worktrees").toArray();
        QCOMPARE(sent.size(), 1);
        QCOMPARE(sent.first().toObject().value("mark").toString(), "clean-mark");
    }

    void aWorktreeThatStaysIsSaidAfterwards() {
        rows_ = threeGroups();
        keeps_ = "It changed since you looked.";
        QPointer<faifo::Dialog> dialog = openWorktreeDialog();
        child<faifo::Button>("teamRefreshConfirm")->click();
        QTRY_VERIFY(child<QWidget>("teamKeptWorktreesDialog"));
        QString said;
        for (const QLabel* label :
             child<QWidget>("teamKeptWorktreesDialog")->findChildren<QLabel*>())
            said += label->text() + '\n';
        QVERIFY2(said.contains("Shop is refreshed."), qPrintable(said));
        QVERIFY2(said.contains(keeps_), qPrintable(said));
    }

    void aListThatIsSlowOrFailsRemovesNothing() {
        rows_ = threeGroups();
        hold_ = "worktrees.list";
        QPointer<faifo::Dialog> dialog = openWorktreeDialog();
        auto* confirm = child<faifo::Button>("teamRefreshConfirm");
        QVERIFY(!confirm->isEnabled());
        hold_.clear();
        listError_ = "Git did not answer.";
        held_();
        QVERIFY(confirm->isEnabled());
        QVERIFY(child<QWidget>("teamDeleteWorktreeError")->isVisible());
        confirm->click();
        QVERIFY(!last("team.refresh").contains("worktrees"));
    }

    void anEngineWithoutTheChoiceAsksForNoList() {
        rows_ = threeGroups();
        QPointer<faifo::Dialog> dialog = teamRefreshDialog(window_.get(), teams_.get(), team());
        QVERIFY(!child<QWidget>("teamDeleteWorktreeList"));
        QVERIFY(last("team.worktrees.list").isEmpty());
        child<faifo::Button>("teamRefreshConfirm")->click();
        QVERIFY(!last("team.refresh").contains("worktrees"));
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
        QVERIFY(child<QWidget>("teamHandoverView"));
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
            rows_ = threeGroups();
            dialog = openWorktreeDialog();
            worktreeBox("dirty")->click();
            shoot("refresh-worktrees");
            delete dialog.data();
            teams_->setRefreshWorktreesSupported(false);
            // Every step of the handover, as the mock draws them.
            const auto step = [&](const QString& name, const QJsonObject& draft,
                                  const char* click = nullptr) {
                draft_ = draft;
                note_ = draft.value("state") == "drafted"
                            ? "Waiting for the owner\n- Coupon rounding\n\nRules\n- Merge only"
                            : QString();
                QPointer<faifo::Dialog> shown = openDraftDialog();
                if (click)
                    button(click)->click();
                shoot(name);
                delete shown.data();
                teams_->setRefreshDraftSupported(false);
            };
            const auto draft = [](const QString& state) {
                return QJsonObject{
                    {"source", "refresh_draft"},
                    {"state", state},
                    {"draft_id", "d1"},
                    {"revision", 1},
                    {"error", "Its provider reached the usage limit."},
                    {"started_at", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}};
            };
            step("start", {});
            blockers_ = {QJsonObject{{"kind", "member_running"}, {"session_id", "dev"}}};
            step("busy", {});
            blockers_ = {};
            step("writing", draft("writing"));
            step("read", draft("drafted"));
            step("edit", draft("drafted"), "teamDraftEdit");
            step("failed", draft("failed"));
            draft_ = {};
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
