// ADR 0114: a team's context limits (leader, reviewers, developers, their turns and rest) in the
// team's Context… settings, against a fake engine. Run with QT_QPA_PLATFORM=offscreen.
#include "teams/TeamContextSettings.h"
#include "FaifoAppearance.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoFieldRow.h"
#include "FaifoProfile.h"
#include "FaifoSelect.h"
#include "FaifoStyle.h"
#include "FaifoTextField.h"
#include "FaifoToast.h"
#include "agent/AgentWorkspaceView.h"
#include "teams/TeamContextLimitField.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPageParts.h"
#include "teams/TeamSettingsMenu.h"
#include "teams/TeamSharedRules.h"
#include "ui/Theme.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLayout>
#include <QMenu>
#include <QPointer>
#include <QQuickItem>
#include <QQuickView>
#include <QScrollArea>
#include <QScrollBar>
#include <QStandardPaths>
#include <QTextEdit>
#include <QtTest>

using namespace faifocode;
using team_context::Kind;

namespace {

QJsonObject member(const char* id, const char* role) {
    return {{"session_id", id}, {"role", role}, {"name", id}};
}

// A team as an engine with every limit keeps it: the 150,000 tokens it had before they were
// settings, unless a test says otherwise.
QJsonObject team(const QJsonObject& limits = {}, const bool reviewed = true) {
    QJsonArray members{member("lead", "leader"), member("dev", "developer")};
    if (reviewed)
        members.append(member("rev", "reviewer"));
    QJsonObject result{{"id", "7"},
                       {"name", "Shop"},
                       {"goal", "Checkout"},
                       {"repository", "/work/shop"},
                       {"integration_branch", "team/shop"},
                       {"merge_policy", "leader"},
                       {"turn_budget", 60},
                       {"automatic_turns", 0},
                       {"leader_compact_tokens", 150000},
                       {"leader_handover_tokens", 75000},
                       {"reviewer_compact_tokens", 150000},
                       {"context_reset_tokens", 150000},
                       {"context_reset_turns", 12},
                       {"context_reset_idle_minutes", 60},
                       {"members", members},
                       {"tasks", QJsonArray{}},
                       {"decisions", QJsonArray{}},
                       {"revision", 1}};
    for (auto it = limits.begin(); it != limits.end(); ++it)
        result.insert(it.key(), it.value());
    return result;
}

QJsonObject without(QJsonObject team, const QStringList& keys) {
    for (const QString& key : keys)
        team.remove(key);
    return team;
}

// The text under a limit: its help, or what is wrong with it.
QString note(QWidget* root, const Kind kind) {
    auto* field = root->findChild<TeamContextForm*>()->limit(kind);
    auto* row = qobject_cast<faifo::FieldRow*>(field->parentWidget());
    return row ? row->findChildren<QLabel*>(Qt::FindDirectChildrenOnly).last()->text() : QString{};
}

} // namespace

// Counts the times a dialog's card is painted lower than what it holds, which cuts it.
class CutPaints final : public QObject {
  public:
    explicit CutPaints(QWidget* card) : QObject(card), card_(card) {
        card->installEventFilter(this);
    }
    int painted{0};
    int cut{0};

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == card_ && event->type() == QEvent::Paint) {
            ++painted;
            cut += card_->height() < card_->layout()->totalHeightForWidth(card_->width());
        }
        return false;
    }

  private:
    QWidget* card_;
};

class TeamContextSettingsTest final : public QObject {
    Q_OBJECT

  private:
    QList<QPair<QString, QJsonObject>> sent_;
    QJsonObject kept_;
    // The next team.update: "" is taken, "hold" waits in held_, anything else refuses with it.
    QString outcome_;
    // Fields this engine does not know: it answers ok and drops them.
    QStringList unknown_;
    std::function<void()> held_;
    std::unique_ptr<TeamDirectory> teams_;
    std::unique_ptr<QWidget> window_;

    QList<QJsonObject> updates() const {
        QList<QJsonObject> all;
        for (const auto& [type, payload] : sent_)
            if (type == QStringLiteral("team.update"))
                all.append(payload);
        return all;
    }

    void answer(const QString& type, const QJsonObject& payload,
                const TeamDirectory::Reply& reply) {
        if (type == QStringLiteral("team.list")) {
            reply({{"ok", true}, {"teams", QJsonArray{kept_}}}, {});
            return;
        }
        if (type != QStringLiteral("team.update") && type != QStringLiteral("team.rules.update")) {
            reply({{"ok", true}, {"team", kept_}}, {});
            return;
        }
        const auto take = [this, type, payload, reply] {
            if (type == QStringLiteral("team.rules.update")) {
                kept_.insert("shared_rules", payload.value("shared_rules"));
                kept_.insert("shared_rules_revision",
                             kept_.value("shared_rules_revision").toInteger() + 1);
                kept_.insert("revision", kept_.value("revision").toInt() + 1);
                reply({{"ok", true}, {"team", kept_}}, {});
                return;
            }
            for (auto it = payload.begin(); it != payload.end(); ++it)
                if (it.key() != QStringLiteral("team_id") && !unknown_.contains(it.key()))
                    kept_.insert(it.key(), it.value());
            kept_.insert("revision", kept_.value("revision").toInt() + 1);
            reply({{"ok", true}, {"team", kept_}}, {});
        };
        if (outcome_ == QStringLiteral("hold"))
            held_ = take;
        else if (!outcome_.isEmpty())
            reply({{"ok", false}, {"error_message", outcome_}}, outcome_);
        else
            take();
    }

    void start(const QJsonObject& team) {
        kept_ = team;
        teams_ = std::make_unique<TeamDirectory>();
        teams_->setTransport(
            [this](const QString& type, const QJsonObject& payload, TeamDirectory::Reply reply) {
                sent_.append({type, payload});
                answer(type, payload, reply);
            });
        teams_->setAvailable(true);
    }

    faifo::Dialog* open() { return teamContextSettings(window_.get(), teams_.get(), kept_); }
    static faifo::Button* button(QWidget* dialog, const char* name) {
        return dialog->findChild<faifo::Button*>(QLatin1String(name));
    }
    static TeamContextLimitField* limit(QWidget* dialog, const Kind kind) {
        return dialog->findChild<TeamContextForm*>()->limit(kind);
    }
    // Chooses Custom… and types, as a user does.
    static void type(TeamContextLimitField* field, const QString& text) {
        field->choice()->setCurrentIndex(field->choice()->count() - 1);
        field->field()->selectAll();
        QTest::keyClicks(field->field(), text);
    }

  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        faifo::Style::install(*qApp);
        faifo::Profile::setCurrent(faifo::Profile::ketPlus());
    }

    void init() {
        sent_.clear();
        outcome_.clear();
        unknown_.clear();
        held_ = {};
        window_ = std::make_unique<QWidget>();
        window_->resize(1280, 900);
        window_->show();
        start(team());
    }

    void cleanup() {
        window_.reset();
        teams_.reset();
        faifo::Appearance::instance().setZoom(1);
        faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
    }

    void readsTypedNumbers_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<int>("value");
        QTest::newRow("plain") << "175000" << 175000;
        QTest::newRow("comma") << "175,000" << 175000;
        QTest::newRow("dot") << " 175.000 " << 175000;
        QTest::newRow("million") << "1,000,000" << 1000000;
        QTest::newRow("empty") << "" << -1;
        QTest::newRow("zero is a choice of its own") << "0" << -1;
        QTest::newRow("bad group") << "17,50" << -1;
        QTest::newRow("decimal") << "1.5" << -1;
        QTest::newRow("negative") << "-5" << -1;
        QTest::newRow("words") << "150k" << -1;
        QTest::newRow("too long") << "9999999999" << -1;
    }
    void readsTypedNumbers() {
        QFETCH(QString, text);
        QFETCH(int, value);
        QCOMPARE(team_context::parse(text), value);
    }

    void acceptsTheEnginesRange() {
        for (const Kind kind : {Kind::Leader, Kind::Reviewer, Kind::Developer}) {
            QVERIFY(team_context::valid(kind, 0, 150000));
            QVERIFY(team_context::valid(kind, 100000, 150000));
            QVERIFY(team_context::valid(kind, 1000000, 150000));
            QVERIFY(!team_context::valid(kind, 99999, 150000));
            QVERIFY(!team_context::valid(kind, 1000001, 150000));
            // Set elsewhere, and unchanged here.
            QVERIFY(team_context::valid(kind, 5000, 5000));
        }
        QVERIFY(!team_context::valid(Kind::Turns, 3, 12));
        QVERIFY(team_context::valid(Kind::Turns, 4, 12));
        QVERIFY(team_context::valid(Kind::Turns, 100, 12));
        QVERIFY(!team_context::valid(Kind::Idle, 4, 60));
        QVERIFY(team_context::valid(Kind::Idle, 1440, 60));
        QVERIFY(!team_context::valid(Kind::Idle, 1441, 60));
    }

    // What the engine holds each role to, by its limit and the team's context_reset: the number
    // the usage card names.
    void knowsTheLimitTheEngineApplies_data() {
        QTest::addColumn<QJsonObject>("team");
        QTest::addColumn<QJsonObject>("member");
        QTest::addColumn<int>("limit");
        const QJsonObject standard{{"leader_compact_tokens", 150000},
                                   {"context_reset_tokens", 0},
                                   {"reviewer_compact_tokens", 0}};
        const QJsonObject typed{{"leader_compact_tokens", 175500},
                                {"context_reset_tokens", 200000},
                                {"reviewer_compact_tokens", 300000}};
        const QJsonObject native{{"leader_compact_tokens", 0},
                                 {"context_reset_tokens", 0},
                                 {"reviewer_compact_tokens", 0}};
        const QJsonObject old = without(
            team(), {"leader_compact_tokens", "reviewer_compact_tokens", "context_reset_tokens"});
        for (const char* rule : {"task_and_threshold", "threshold", "never", "not sent"}) {
            const bool never = qstrcmp(rule, "never") == 0;
            const auto row = [&](const char* limits, const QJsonObject& kept, const char* role,
                                 const int limit, const QString& unfinished = {}) {
                QJsonObject ruled = kept;
                if (qstrcmp(rule, "not sent") != 0)
                    ruled.insert("context_reset", QLatin1String(rule));
                QJsonObject member{{"role", QLatin1String(role)}};
                if (!unfinished.isEmpty())
                    member.insert("unfinished_review_task", unfinished);
                QTest::addRow("%s%s, %s, %s", role, unfinished.isEmpty() ? "" : " on a task",
                              limits, rule)
                    << ruled << member << limit;
            };
            row("default", team(standard), "leader", 150000);
            row("default", team(standard), "developer", 0);
            row("default", team(standard), "reviewer", 0);
            row("typed", team(typed), "leader", 175500);
            row("typed", team(typed), "developer", never ? 0 : 200000);
            row("typed", team(typed), "reviewer", never ? 0 : 300000);
            row("native", team(native), "leader", 0);
            row("native", team(native), "developer", 0);
            row("native", team(native), "reviewer", 0);
            row("older engine", old, "leader", 150000);
            row("older engine", old, "developer", 0);
            row("older engine", old, "reviewer", never ? 0 : 150000);
            // The engine still compacts the context of an unfinished task, under `never` too.
            row("default", team(standard), "reviewer", 0, "T-1");
            row("typed", team(typed), "reviewer", 300000, "T-1");
            row("native", team(native), "reviewer", 0, "T-1");
        }
    }
    void knowsTheLimitTheEngineApplies() {
        QFETCH(QJsonObject, team);
        QFETCH(QJsonObject, member);
        QFETCH(int, limit);
        QCOMPARE(team_context::applied(team, member), limit);
    }

    // The engine answers the same table in `faifocode_team_context_reset_tests`. The card takes
    // the desktop's rule, then leaves out a leader's or a reviewer's on a provider that cannot
    // compact.
    void theUsageCardAnswersTheSharedCasesAsTheEngineDoes() {
        QFile file(QStringLiteral(FAIFOCODE_TEST_FIXTURES "/team-context-limit-v1.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonArray cases =
            QJsonDocument::fromJson(file.readAll()).object().value("cases").toArray();
        QVERIFY(!cases.isEmpty());
        faifocode::AgentWorkspaceView view;
        view.setAgentAvailable(true);
        view.resize(900, 680);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
        for (const auto& value : cases) {
            const QJsonObject row = value.toObject();
            const QString provider = row.value("provider").toString();
            QJsonObject member{{"role", row.value("role")}};
            if (row.value("unfinished_review_task").toBool())
                member.insert("unfinished_review_task", "T-1");
            const int applied = team_context::applied(row, member, true);
            // An engine without the rule holds the leader to its limit while planning too.
            if (row.value("planning").toBool() && row.value("role") == "leader")
                QCOMPARE(team_context::applied(row, member), 150000);
            view.setConversations({QVariantMap{{"id", "s"},
                                               {"sessionId", "s"},
                                               {"title", "Member"},
                                               {"provider", provider},
                                               {"active", true},
                                               {"status", "Ready"}}});
            view.setConversationConfiguration({{"provider", provider}});
            view.setTeamRoles({{"s", QVariantMap{{"team_id", "7"},
                                                 {"role", row.value("role").toString()},
                                                 {"context_limit", applied}}}});
            auto* root = view.quickView()->rootObject();
            QTRY_COMPARE(root->property("usageProvider").toString(), provider);
            const int shown = root->property("teamContextLimit").toMap().value("tokens").toInt();
            QVERIFY2(shown == row.value("expected").toInt(),
                     qPrintable(row.value("name").toString() + ": " + QString::number(shown)));
        }
    }

    void summarizesTheLimitsInTheMenu_data() {
        QTest::addColumn<QJsonObject>("team");
        QTest::addColumn<QString>("summary");
        const auto limits = [](const int leader, const int developer, const int reviewer) {
            return QJsonObject{{"leader_compact_tokens", leader},
                               {"context_reset_tokens", developer},
                               {"reviewer_compact_tokens", reviewer}};
        };
        QTest::newRow("kept from before") << team() << "150,000 tokens for every role";
        QTest::newRow("new team") << team(limits(150000, 0, 0)) << "Leader 150k · Others Native";
        QTest::newRow("native") << team(limits(0, 0, 0)) << "Native for every role";
        QTest::newRow("each") << team(limits(150000, 175500, 1000000))
                              << "Leader 150k · Developers 175.5k · Reviewers 1M";
        QTest::newRow("no reviewer")
            << team(limits(150000, 0, 200000), false) << "Leader 150k · Developers Native";
        QTest::newRow("older engine")
            << without(team(), {"leader_compact_tokens", "reviewer_compact_tokens"})
            << "Developers only on this FaifoEngine";
        QTest::newRow("oldest engine")
            << without(team(),
                       {"leader_compact_tokens", "reviewer_compact_tokens", "context_reset_tokens"})
            << "Needs a newer FaifoEngine";
    }
    void summarizesTheLimitsInTheMenu() {
        QFETCH(QJsonObject, team);
        QFETCH(QString, summary);
        QMenu menu;
        TeamSettingsMenu settings(menu, teams_.get(), team);
        auto* action = menu.findChild<QAction*>("teamPageContext");
        QVERIFY(action);
        QCOMPARE(action->property(faifo::Style::kDescriptionProperty).toString(), summary);
    }

    void opensFromTheMenuWithWhatTheEngineKeeps() {
        QMenu menu;
        TeamSettingsMenu settings(menu, teams_.get(), kept_);
        // Another client changed the team after the menu was built.
        kept_.insert("leader_compact_tokens", 300000);
        kept_.insert("reviewer_compact_tokens", 0);
        kept_.insert("context_reset_tokens", 175000);
        kept_.insert("context_reset_turns", 0);
        kept_.insert("revision", 2);
        teams_->refresh();
        QVERIFY(settings.run(menu.findChild<QAction*>("teamPageContext"), window_.get(), {}));
        QPointer<faifo::Dialog> dialog;
        QTRY_VERIFY((dialog = window_->findChild<faifo::Dialog*>("teamContextDialog")));
        QCOMPARE(dialog->title(), QStringLiteral("Context for Shop"));
        const auto draft = dialog->findChild<TeamContextForm*>()->draft();
        QCOMPARE(draft[Kind::Leader], 300000);
        QCOMPARE(draft[Kind::Reviewer], 0);
        QCOMPARE(draft[Kind::Developer], 175000);
        QCOMPARE(draft[Kind::Turns], 0);
        QCOMPARE(draft[Kind::Idle], 60);
        QCOMPARE(limit(dialog, Kind::Leader)->choice()->currentText(),
                 QStringLiteral("300,000 tokens"));
        QCOMPARE(limit(dialog, Kind::Reviewer)->choice()->currentText(),
                 QStringLiteral("Native (default)"));
        // Not a listed value: typed beside the choice.
        QVERIFY(limit(dialog, Kind::Developer)->isCustom());
        QCOMPARE(limit(dialog, Kind::Developer)->field()->text(), QStringLiteral("175,000"));
        QCOMPARE(limit(dialog, Kind::Turns)->choice()->currentText(), QStringLiteral("Off"));
        // Nothing changed yet, so there is nothing to save.
        QVERIFY(!button(dialog, "teamContextSave")->isEnabled());
        QVERIFY(button(dialog, "teamContextDefaults")->isEnabled());
        QVERIFY(!dialog->findChild<faifo::Banner*>("teamContextUnsupported"));
    }

    void savesOnlyWhatChangedAndShowsItAgain() {
        QPointer<faifo::Dialog> dialog = open();
        limit(dialog, Kind::Reviewer)->choice()->setCurrentIndex(0);
        QVERIFY(note(dialog, Kind::Reviewer).startsWith("Native: no team limit."));
        type(limit(dialog, Kind::Developer), "175000");
        QCOMPARE(note(dialog, Kind::Developer), QStringLiteral("From 100,000 to 1,000,000."));
        limit(dialog, Kind::Turns)->choice()->setCurrentIndex(3);
        button(dialog, "teamContextSave")->click();
        QTRY_VERIFY(!dialog);
        QCOMPARE(updates().size(), 1);
        QCOMPARE(updates().first(), (QJsonObject{{"team_id", "7"},
                                                 {"reviewer_compact_tokens", 0},
                                                 {"context_reset_tokens", 175000},
                                                 {"context_reset_turns", 40}}));
        auto* toast = window_->findChild<faifo::Toast*>();
        QVERIFY(toast);
        dialog = open();
        const auto draft = dialog->findChild<TeamContextForm*>()->draft();
        QCOMPARE(draft[Kind::Leader], 150000);
        QCOMPARE(draft[Kind::Reviewer], 0);
        QCOMPARE(draft[Kind::Developer], 175000);
        QCOMPARE(draft[Kind::Turns], 40);
    }

    void enterSavesAndCancelSendsNothing() {
        QPointer<faifo::Dialog> dialog = open();
        type(limit(dialog, Kind::Idle), "90");
        button(dialog, "teamContextCancel")->click();
        QTRY_VERIFY(!dialog);
        QVERIFY(updates().isEmpty());
        dialog = open();
        type(limit(dialog, Kind::Idle), "90");
        QTest::keyClick(limit(dialog, Kind::Idle)->field(), Qt::Key_Return);
        QTRY_VERIFY(!dialog);
        QCOMPARE(updates().size(), 1);
        QCOMPARE(updates().first().value("context_reset_idle_minutes").toInt(), 90);
    }

    void refusesAWrongNumberUnderItsField() {
        QPointer<faifo::Dialog> dialog = open();
        auto* leader = limit(dialog, Kind::Leader);
        type(leader, "5");
        // Still typing: no error yet, and nothing to save.
        QVERIFY(leader->error().isEmpty());
        QVERIFY(!button(dialog, "teamContextSave")->isEnabled());
        QTRY_COMPARE(note(dialog, Kind::Leader),
                     QStringLiteral("Enter a whole number from 100,000 to 1,000,000."));
        QVERIFY(leader->field()->isInvalid());
        QCOMPARE(leader->field()->accessibleDescription(), note(dialog, Kind::Leader));
        // The other rows keep their own words.
        QVERIFY(!note(dialog, Kind::Turns).contains("Enter a whole number"));
        QTest::keyClick(leader->field(), Qt::Key_Return);
        QVERIFY(updates().isEmpty());
        // Corrected, the error goes at once.
        type(leader, "250000");
        QVERIFY(!leader->field()->isInvalid());
        QCOMPARE(note(dialog, Kind::Leader), QStringLiteral("From 100,000 to 1,000,000."));
        QVERIFY(button(dialog, "teamContextSave")->isEnabled());
        // A listed choice drops an unfinished number.
        type(limit(dialog, Kind::Turns), "1");
        QVERIFY(!button(dialog, "teamContextSave")->isEnabled());
        limit(dialog, Kind::Turns)->choice()->setCurrentIndex(0);
        QVERIFY(button(dialog, "teamContextSave")->isEnabled());
    }

    void setsTheLeadersHandover() {
        // An old team reads as Off.
        start(team({{"leader_handover_tokens", 0}}));
        QPointer<faifo::Dialog> dialog = open();
        QCOMPARE(limit(dialog, Kind::Handover)->choice()->currentText(), QStringLiteral("Off"));
        limit(dialog, Kind::Handover)->choice()->setCurrentIndex(2);
        button(dialog, "teamContextSave")->click();
        QTRY_VERIFY(!dialog);
        QCOMPARE(updates().first(),
                 (QJsonObject{{"team_id", "7"}, {"leader_handover_tokens", 100000}}));
        dialog = open();
        QCOMPARE(limit(dialog, Kind::Handover)->value(), 100000);
        type(limit(dialog, Kind::Handover), "60000");
        QVERIFY(button(dialog, "teamContextSave")->isEnabled());
        type(limit(dialog, Kind::Handover), "5000");
        QVERIFY(!button(dialog, "teamContextSave")->isEnabled());
        limit(dialog, Kind::Handover)->choice()->setCurrentIndex(0);
        button(dialog, "teamContextSave")->click();
        QTRY_VERIFY(!dialog);
        QCOMPARE(updates().last(), (QJsonObject{{"team_id", "7"}, {"leader_handover_tokens", 0}}));
    }

    // Said at the field whichever of the two was edited.
    void keepsTheHandoverBelowTheContextLimit() {
        QPointer<faifo::Dialog> dialog = open();
        type(limit(dialog, Kind::Handover), "150000");
        QCOMPARE(note(dialog, Kind::Handover),
                 QStringLiteral("Must be below the context limit (150,000)."));
        QVERIFY(!button(dialog, "teamContextSave")->isEnabled());
        type(limit(dialog, Kind::Leader), "200000");
        QVERIFY(button(dialog, "teamContextSave")->isEnabled());
        limit(dialog, Kind::Handover)->choice()->setCurrentIndex(3);
        type(limit(dialog, Kind::Leader), "120000");
        QVERIFY(!button(dialog, "teamContextSave")->isEnabled());
        // Native leaves the handover alone.
        limit(dialog, Kind::Leader)->choice()->setCurrentIndex(0);
        QCOMPARE(limit(dialog, Kind::Leader)->value(), 0);
        QVERIFY(button(dialog, "teamContextSave")->isEnabled());
    }

    void anEngineWithoutTheHandoverShowsNone() {
        start(without(team(), {"leader_handover_tokens"}));
        QPointer<faifo::Dialog> dialog = open();
        QVERIFY(!limit(dialog, Kind::Handover)->isVisible());
        QVERIFY(!dialog->findChild<faifo::Banner*>("teamContextUnsupported"));
        limit(dialog, Kind::Turns)->choice()->setCurrentIndex(3);
        button(dialog, "teamContextSave")->click();
        QTRY_VERIFY(!dialog);
        QCOMPARE(updates().first(), (QJsonObject{{"team_id", "7"}, {"context_reset_turns", 40}}));
    }

    void restoresTheDefaultsOfANewTeam() {
        QPointer<faifo::Dialog> dialog = open();
        limit(dialog, Kind::Turns)->choice()->setCurrentIndex(4);
        auto* restore = button(dialog, "teamContextDefaults");
        QVERIFY(restore->isEnabled());
        restore->click();
        const auto* form = dialog->findChild<TeamContextForm*>();
        QCOMPARE(form->draft(), team_context::defaults());
        QCOMPARE(form->draft()[Kind::Leader], 150000);
        QCOMPARE(form->draft()[Kind::Reviewer], 0);
        QCOMPARE(form->draft()[Kind::Developer], 0);
        QCOMPARE(form->draft()[Kind::Turns], 12);
        QCOMPARE(form->draft()[Kind::Idle], 60);
        QVERIFY(!restore->isEnabled());
        // A draft until it is saved.
        QVERIFY(updates().isEmpty());
        button(dialog, "teamContextSave")->click();
        QTRY_VERIFY(!dialog);
        QCOMPARE(updates().first(), (QJsonObject{{"team_id", "7"},
                                                 {"reviewer_compact_tokens", 0},
                                                 {"context_reset_tokens", 0}}));
    }

    void showsASaveInProgressAndCloseLeavesItRunning() {
        outcome_ = QStringLiteral("hold");
        QPointer<faifo::Dialog> dialog = open();
        limit(dialog, Kind::Leader)->choice()->setCurrentIndex(3);
        auto* save = button(dialog, "teamContextSave");
        save->click();
        QCOMPARE(save->text(), QStringLiteral("Saving…"));
        QVERIFY(!save->isEnabled());
        QVERIFY(!button(dialog, "teamContextDefaults")->isEnabled());
        QVERIFY(!dialog->findChild<TeamContextForm*>()->isEnabled());
        QCOMPARE(button(dialog, "teamContextCancel")->text(), QStringLiteral("Close"));
        // The menu does not offer the settings again meanwhile.
        {
            QMenu menu;
            TeamSettingsMenu settings(menu, teams_.get(), kept_);
            QVERIFY(!menu.findChild<QAction*>("teamPageContext")->isEnabled());
        }
        button(dialog, "teamContextCancel")->click();
        QTRY_VERIFY(!dialog);
        QVERIFY(!window_->findChild<faifo::Toast*>());
        QVERIFY(held_);
        held_();
        QVERIFY(window_->findChild<faifo::Toast*>());
        dialog = open();
        QCOMPARE(limit(dialog, Kind::Leader)->value(), 200000);
    }

    void keepsTheDraftWhenASaveFails() {
        outcome_ = QStringLiteral("FaifoEngine did not answer.");
        QPointer<faifo::Dialog> dialog = open();
        limit(dialog, Kind::Leader)->choice()->setCurrentIndex(3);
        auto* save = button(dialog, "teamContextSave");
        save->click();
        auto* failure = dialog->findChild<faifo::Banner*>("teamContextFailure");
        QVERIFY(!failure->isHidden());
        QCOMPARE(failure->title(), QStringLiteral("Not saved"));
        QCOMPARE(failure->message(), QStringLiteral("FaifoEngine did not answer. Your changes are "
                                                    "still here; save again."));
        QCOMPARE(limit(dialog, Kind::Leader)->value(), 200000);
        QCOMPARE(save->text(), QStringLiteral("Save"));
        QVERIFY(save->isEnabled());
        QCOMPARE(button(dialog, "teamContextCancel")->text(), QStringLiteral("Cancel"));
        outcome_.clear();
        save->click();
        QTRY_VERIFY(!dialog);
        QCOMPARE(kept_.value("leader_compact_tokens").toInt(), 200000);
    }

    void sharedRulesClearAndKeepRejectedDrafts_data() {
        QTest::addColumn<int>("width");
        QTest::addColumn<double>("zoom");
        QTest::addColumn<bool>("dark");
        QTest::newRow("wide_light") << 1200 << 1.0 << false;
        QTest::newRow("narrow_dark_zoom") << 480 << 1.25 << true;
    }

    void sharedRulesClearAndKeepRejectedDrafts() {
        QFETCH(int, width);
        QFETCH(double, zoom);
        QFETCH(bool, dark);
        ThemeManager theme(*qApp);
        theme.setMode(dark ? ThemeManager::Mode::Dark : ThemeManager::Mode::Light);
        faifo::Appearance::instance().setMode(dark ? faifo::Appearance::Mode::Dark
                                                   : faifo::Appearance::Mode::Light);
        faifo::Appearance::instance().setZoom(zoom);
        window_->resize(width, 680);
        start(team({{"shared_rules", "Use fixtures."},
                    {"shared_rules_revision", 3},
                    {"shared_rules_max_bytes", 2048}}));
        {
            QMenu menu;
            TeamSettingsMenu settings(menu, teams_.get(), kept_);
            QVERIFY(menu.findChild<QAction*>("teamPageSharedRules"));
        }
        QPointer<faifo::Dialog> dialog = teamSharedRules(window_.get(), teams_.get(), kept_);
        auto* editor = dialog->findChild<QTextEdit*>("teamSharedRulesText");
        auto* save = button(dialog, "teamSharedRulesSave");
        QVERIFY(editor && save);
        QVERIFY(!editor->accessibleName().isEmpty());
        QVERIFY(editor->tabChangesFocus());
        QCOMPARE(editor->toPlainText(), QStringLiteral("Use fixtures."));
        QVERIFY(!save->isEnabled());
        editor->setPlainText(QString(1025, QChar(0x00e9)));
        QVERIFY(!save->isEnabled());
        editor->selectAll();
        QTest::keyClick(editor, Qt::Key_Backspace);
        QVERIFY(editor->toPlainText().isEmpty());
        QVERIFY(save->isEnabled());
        outcome_ = QStringLiteral("The shared rules changed. Reopen the editor.");
        save->click();
        QCOMPARE(sent_.last().first, QStringLiteral("team.rules.update"));
        QCOMPARE(sent_.last().second.value("expected_rules_revision").toInteger(), 3);
        QCOMPARE(sent_.last().second.value("shared_rules").toString(), QString{});
        auto* failure = dialog->findChild<faifo::Banner*>("teamSharedRulesFailure");
        QVERIFY(failure && failure->isVisible());
        QVERIFY(editor->toPlainText().isEmpty());
        QTRY_VERIFY(dialog->card()->height() >=
                    dialog->card()->layout()->totalHeightForWidth(dialog->card()->width()));
        const auto* count = dialog->findChild<QLabel*>("teamSharedRulesCount");
        QVERIFY(count);
        QTRY_VERIFY(editor->mapToGlobal(editor->rect().bottomLeft()).y() <
                    count->mapToGlobal(count->rect().topLeft()).y());
        for (const auto* label : failure->findChildren<QLabel*>())
            QTRY_VERIFY(label->height() >= label->heightForWidth(label->width()));
        if (const QString folder = qEnvironmentVariable("FAIFOCODE_TEAM_RULES_CAPTURE");
            !folder.isEmpty())
            QVERIFY(window_->grab().save(
                QDir(folder).filePath(QStringLiteral("shared-rules-%1.png")
                                          .arg(QString::fromUtf8(QTest::currentDataTag())))));

        outcome_.clear();
        save->click();
        QTRY_VERIFY(!dialog);
        QCOMPARE(kept_.value("shared_rules").toString(), QString{});
        QCOMPARE(kept_.value("shared_rules_revision").toInteger(), 4);
        teams_->setMachine("fixture", "Fixture");
        teams_->setAvailable(false);
        dialog = teamSharedRules(window_.get(), teams_.get(), kept_);
        QVERIFY(dialog->findChild<QTextEdit*>("teamSharedRulesText")->isReadOnly());
        QVERIFY(!button(dialog, "teamSharedRulesSave"));
    }

    void saysWhichLimitsAnOlderEngineDoesNotKeep() {
        start(without(team(), {"leader_compact_tokens", "reviewer_compact_tokens"}));
        QPointer<faifo::Dialog> dialog = open();
        QVERIFY(dialog->findChild<faifo::Banner*>("teamContextUnsupported"));
        for (const Kind kind : {Kind::Leader, Kind::Reviewer}) {
            QVERIFY(!limit(dialog, kind)->isEnabled());
            QCOMPARE(limit(dialog, kind)->choice()->currentText(), QStringLiteral("Not available"));
            QCOMPARE(note(dialog, kind),
                     QStringLiteral("This FaifoEngine does not keep this limit."));
        }
        // What it does keep still saves, without the fields it does not know.
        button(dialog, "teamContextDefaults")->click();
        button(dialog, "teamContextSave")->click();
        QTRY_VERIFY(!dialog);
        QCOMPARE(updates().first(), (QJsonObject{{"team_id", "7"}, {"context_reset_tokens", 0}}));

        start(without(team(),
                      {"leader_compact_tokens", "reviewer_compact_tokens", "context_reset_tokens",
                       "context_reset_turns", "context_reset_idle_minutes"}));
        dialog = open();
        QVERIFY(!button(dialog, "teamContextSave")->isEnabled());
        QVERIFY(!button(dialog, "teamContextDefaults")->isEnabled());
    }

    void neverSaysSavedWhenTheEngineDroppedAField() {
        unknown_ = {"leader_compact_tokens"};
        QPointer<faifo::Dialog> dialog = open();
        limit(dialog, Kind::Leader)->choice()->setCurrentIndex(3);
        button(dialog, "teamContextSave")->click();
        QVERIFY(dialog && dialog->isOpen());
        QCOMPARE(dialog->findChild<faifo::Banner*>("teamContextFailure")->message(),
                 QStringLiteral("FaifoEngine answered without keeping the new limits."));
        QCOMPARE(limit(dialog, Kind::Leader)->value(), 200000);
    }

    void aTeamWithoutAReviewerSaysWhoReviews() {
        start(team({}, false));
        QPointer<faifo::Dialog> dialog = open();
        QVERIFY(!limit(dialog, Kind::Reviewer)->isEnabled());
        QVERIFY(note(dialog, Kind::Reviewer).startsWith("This team has no reviewer"));
    }

    // What a developer's limits do is the team's context_reset, which the engine applies: never
    // ignores them all, threshold leaves out only the change of task.
    void saysWhatTheTeamsResetRuleMakesOfTheLimits_data() {
        QTest::addColumn<QJsonObject>("rule");
        QTest::addColumn<bool>("counts");
        QTest::addColumn<bool>("perTask");
        QTest::newRow("default") << QJsonObject{{"context_reset", "task_and_threshold"}} << true
                                 << true;
        QTest::newRow("not sent") << QJsonObject{} << true << true;
        QTest::newRow("threshold") << QJsonObject{{"context_reset", "threshold"}} << true << false;
        QTest::newRow("never") << QJsonObject{{"context_reset", "never"}} << false << false;
    }
    void saysWhatTheTeamsResetRuleMakesOfTheLimits() {
        QFETCH(QJsonObject, rule);
        QFETCH(bool, counts);
        QFETCH(bool, perTask);
        rule.insert("context_reset_tokens", 0);
        start(team(rule));
        QPointer<faifo::Dialog> dialog = open();
        QStringList captions;
        for (const auto* text : dialog->findChildren<team_page::Text*>("teamContextCaption"))
            captions.append(text->text());
        QCOMPARE(captions.size(), 3);
        const QString& developers = captions.at(1);
        QCOMPARE(developers.contains("it starts a new context"), counts);
        QCOMPARE(developers.contains("none of these takes effect"), !counts);
        QCOMPARE(developers.contains("Work on another task always has its own context"), perTask);
        QCOMPARE(developers.contains("ork on another task goes on in the same context"), !perTask);
        QCOMPARE(captions.at(2).contains("from the next time the team wakes them"), counts);
        QCOMPARE(note(dialog, Kind::Developer).contains("Turns or Rest below still counts"),
                 counts);
        // The engine gives a reviewer a context for each task under every rule but never.
        QCOMPARE(note(dialog, Kind::Reviewer).contains("Each task keeps its own context"), counts);

        // The limits stay settings of the team, and a save leaves its rule alone.
        limit(dialog, Kind::Turns)->choice()->setCurrentIndex(0);
        QVERIFY(limit(dialog, Kind::Turns)->value() != 12);
        button(dialog, "teamContextSave")->click();
        QTRY_COMPARE(updates().size(), 1);
        QVERIFY(!updates().first().contains("context_reset"));
    }

    void customFromTheListGoesOnToTheNumber() {
        QPointer<faifo::Dialog> dialog = open();
        window_->activateWindow();
        auto* leader = limit(dialog, Kind::Leader);
        leader->choice()->setFocus();
        QTRY_VERIFY(leader->choice()->hasFocus());
        // Arrow keys on the closed control only change the value.
        for (int i = 0; i < leader->choice()->count(); ++i)
            QTest::keyClick(leader->choice(), Qt::Key_Down);
        QVERIFY(leader->isCustom());
        QTest::qWait(20);
        QVERIFY(leader->choice()->hasFocus());
        leader->choice()->setCurrentIndex(0);
        leader->choice()->showPopup();
        auto* list = leader->choice()->view();
        QTRY_VERIFY(list->isVisible());
        const QModelIndex custom = list->model()->index(leader->choice()->count() - 1, 0);
        list->setCurrentIndex(custom);
        QTest::keyClick(list, Qt::Key_Return);
        // The offscreen platform does not activate the window again after a list closes.
        QTRY_COMPARE(window_->focusWidget(), leader->field());
        QCOMPARE(leader->field()->selectedText(), leader->field()->text());
    }

    void aRowIsAsTallAsItsText() {
        start(team({{"context_reset_tokens", 0}}));
        QPointer<faifo::Dialog> dialog = open();
        auto* developer = limit(dialog, Kind::Developer);
        auto* text =
            developer->parentWidget()->findChildren<QLabel*>(Qt::FindDirectChildrenOnly).last();
        QTest::qWait(20);
        const int native = text->height();
        type(developer, "175000");
        QTRY_VERIFY(text->height() < native);
        QVERIFY(text->height() - text->heightForWidth(text->width()) < 4);
    }

    // As tall as its content from the start when the window has room, with nothing to scroll.
    void opensAsTallAsItsContent() {
        window_->resize(1440, 1000);
        start(team({{"reviewer_compact_tokens", 0}, {"context_reset_tokens", 0}}));
        QPointer<faifo::Dialog> dialog = open();
        const auto* paints = new CutPaints(dialog->card());
        auto* scroll = dialog->findChild<QScrollArea*>();
        QTRY_VERIFY(paints->painted > 0);
        QTest::qWait(100);
        QCOMPARE(paints->cut, 0);
        QCOMPARE(scroll->viewport()->height(), scroll->widget()->height());
        QCOMPARE(scroll->verticalScrollBar()->maximum(), 0);
    }

    // Why a save failed takes its room from the part that scrolls, not from the card's edge.
    void aFailureIsShownWhole() {
        window_->resize(1280, 800);
        start(team({{"reviewer_compact_tokens", 0}, {"context_reset_tokens", 0}}));
        QPointer<faifo::Dialog> dialog = open();
        limit(dialog, Kind::Leader)->choice()->setCurrentIndex(3);
        outcome_ = QStringLiteral("FaifoEngine did not answer.");
        QTest::qWait(50);
        const auto* paints = new CutPaints(dialog->card());
        button(dialog, "teamContextSave")->click();
        auto* banner = dialog->findChild<QWidget*>("teamContextFailure");
        QTRY_VERIFY(banner->isVisible());
        QTRY_VERIFY(paints->painted > 0);
        QTest::qWait(100);
        QCOMPARE(paints->cut, 0);
        const auto* scroll = dialog->findChild<QScrollArea*>();
        QVERIFY(scroll->geometry().bottom() < banner->y());
        QVERIFY(banner->height() >= banner->heightForWidth(banner->width()));
        QCOMPARE(banner->visibleRegion().boundingRect(), banner->rect());
    }

    // No control or text is cut or runs past the dialog, narrow and at a large zoom too.
    void fitsItsWindow_data() {
        QTest::addColumn<QSize>("size");
        QTest::addColumn<qreal>("zoom");
        QTest::addColumn<QString>("rule");
        QTest::newRow("usual") << QSize(1280, 900) << 1.0 << "task_and_threshold";
        QTest::newRow("narrow, large") << QSize(1024, 640) << 1.5 << "task_and_threshold";
        QTest::newRow("narrowest") << QSize(640, 640) << 1.25 << "task_and_threshold";
        QTest::newRow("never resets") << QSize(640, 640) << 1.25 << "never";
        QTest::newRow("threshold only") << QSize(640, 640) << 1.25 << "threshold";
    }
    void fitsItsWindow() {
        QFETCH(QSize, size);
        QFETCH(qreal, zoom);
        QFETCH(QString, rule);
        faifo::Appearance::instance().setZoom(zoom);
        window_->resize(size);
        start(team({{"context_reset", rule}}));
        QPointer<faifo::Dialog> dialog = open();
        for (const Kind kind : team_context::order)
            type(limit(dialog, kind), "1");
        for (const Kind kind : team_context::order)
            limit(dialog, kind)->check();
        QTest::qWait(50);
        QVERIFY(dialog->rect().contains(dialog->card()->geometry()));
        auto* scroll = dialog->findChild<QScrollArea*>();
        auto* form = dialog->findChild<TeamContextForm*>();
        QTRY_VERIFY(form->width() <= scroll->viewport()->width());
        for (const Kind kind : team_context::order) {
            auto* field = limit(dialog, kind);
            QVERIFY(field->rect().contains(field->choice()->geometry()));
            QVERIFY(field->rect().contains(field->field()->geometry()));
            QVERIFY(!field->choice()->geometry().intersects(field->field()->geometry()));
            QVERIFY(field->choice()->width() >= field->choice()->sizeHint().width());
        }
        for (const QLabel* label : form->findChildren<QLabel*>())
            if (label->isVisible() && label->wordWrap())
                QVERIFY2(label->height() >= label->heightForWidth(label->width()),
                         qPrintable(label->text()));
    }

    // Only an engine with the rule promises that the leader's limit waits for planning.
    void theLeadersLimitSaysItAppliesAfterPlanning() {
        for (const bool supported : {false, true}) {
            start(team());
            teams_->setLeaderAfterPlanningSupported(supported);
            QPointer<faifo::Dialog> dialog = open();
            bool said = false;
            for (const auto* label : dialog->findChildren<QLabel*>())
                said = said || label->text().contains(QStringLiteral("Applies after planning."));
            QCOMPARE(said, supported);
            delete dialog.data();
        }
    }

    // With FAIFOCODE_TEAM_CONTEXT_CAPTURE set to a folder, saves the dialog's states beside the
    // mock's `settings-*` captures (mockups/qt/evidence/team-context).
    void captureForReview() {
        const QString folder = qEnvironmentVariable("FAIFOCODE_TEAM_CONTEXT_CAPTURE");
        if (folder.isEmpty())
            QSKIP("FAIFOCODE_TEAM_CONTEXT_CAPTURE is not set.");
        auto& appearance = faifo::Appearance::instance();
        // The app's own theme, which also draws the scroll bar.
        ThemeManager theme(*qApp);
        const auto shoot = [&](const QString& name) {
            QTest::qWait(200);
            const auto* open = window_->findChild<faifo::Dialog*>();
            QTRY_VERIFY(open->card()->height() >=
                        open->card()->layout()->totalHeightForWidth(open->card()->width()));
            QVERIFY(window_->grab().save(
                QDir(folder).filePath(QStringLiteral("app-settings-%1.png").arg(name))));
        };
        const QJsonObject fresh =
            team({{"reviewer_compact_tokens", 0}, {"context_reset_tokens", 0}});
        for (const auto& [mode, suffix] :
             {std::pair(faifo::Appearance::Mode::Light, QStringLiteral("light")),
              std::pair(faifo::Appearance::Mode::Dark, QStringLiteral("dark"))}) {
            theme.setMode(suffix == QStringLiteral("dark") ? ThemeManager::Mode::Dark
                                                           : ThemeManager::Mode::Light);
            appearance.setMode(mode);
            window_->resize(1440, 900);
            start(fresh);
            teams_->setLeaderAfterPlanningSupported(true);
            QPointer<faifo::Dialog> dialog = open();
            shoot(suffix);
            type(limit(dialog, Kind::Developer), "175000");
            shoot(QStringLiteral("custom-") + suffix);
            type(limit(dialog, Kind::Leader), "5000");
            type(limit(dialog, Kind::Turns), "2");
            limit(dialog, Kind::Leader)->check();
            limit(dialog, Kind::Turns)->check();
            shoot(QStringLiteral("invalid-") + suffix);
            delete dialog.data();
            outcome_ = QStringLiteral("FaifoEngine did not answer.");
            dialog = open();
            limit(dialog, Kind::Leader)->choice()->setCurrentIndex(3);
            button(dialog, "teamContextSave")->click();
            shoot(QStringLiteral("error-") + suffix);
            outcome_ = QStringLiteral("hold");
            button(dialog, "teamContextSave")->click();
            shoot(QStringLiteral("saving-") + suffix);
            outcome_.clear();
            delete dialog.data();
            start(without(fresh, {"leader_compact_tokens", "reviewer_compact_tokens"}));
            dialog = open();
            shoot(QStringLiteral("older-engine-") + suffix);
            delete dialog.data();
            for (const QString& rule : {QStringLiteral("never"), QStringLiteral("threshold")}) {
                QJsonObject ruled = fresh;
                ruled.insert("context_reset", rule);
                start(ruled);
                dialog = open();
                shoot(QStringLiteral("reset-%1-%2").arg(rule, suffix));
                delete dialog.data();
            }
            start(fresh);
            window_->resize(1024, 640);
            appearance.setZoom(1.25);
            dialog = open();
            shoot(QStringLiteral("narrow-") + suffix);
            delete dialog.data();
            appearance.setZoom(1);
        }
    }
};

QTEST_MAIN(TeamContextSettingsTest)
#include "TeamContextSettingsTest.moc"
