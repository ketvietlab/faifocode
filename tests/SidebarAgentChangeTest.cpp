// T-53: Change Agent for N Conversations…: what a sidebar selection moves and when, the dialog's
// lines, requests and per-conversation results against a fake daemon, and the choice of a
// conversation off a team across a restart. Run with QT_QPA_PLATFORM=offscreen.
#include "teams/SidebarAgentChange.h"
#include "teams/SidebarAgentChangeDialog.h"

#include "FaifoBadge.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoChoice.h"
#include "FaifoDialog.h"
#include "FaifoSelect.h"
#include "agent/AgentSessionManager.h"
#include "agent/CodexAppServer.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPageParts.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QJsonArray>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using namespace faifocode;

namespace {

QVariantMap model(const QString& provider, const QString& id, const QString& name) {
    return {
        {"provider", provider},
        {"model", id},
        {"displayName", name},
        {"isDefault", true},
        {"defaultReasoningEffort", "medium"},
        {"supportedReasoningEfforts", QVariantList{QVariantMap{{"reasoningEffort", "medium"}}}}};
}

const QVariantList models{model("codex", "gpt-5", "GPT-5"), model("claude", "opus", "Opus"),
                          model("copilot", "gpt-4", "GPT-4")};
const TeamAgent claude{"claude", "opus", "medium"};
const TeamAgent codex{"codex", "gpt-5", "medium"};

QJsonObject member(const QString& session, const QString& role, const QString& provider,
                   bool idle = true) {
    return {{"session_id", session},
            {"role", role},
            {"name", session},
            {"provider", provider},
            {"model", provider == "claude" ? "opus" : "gpt-5"},
            {"effort", "medium"},
            {"idle", idle}};
}

// Developer 2 runs a turn; the reviewer is on Claude, the team's default is Codex.
QJsonObject shop() {
    return {{"id", "7"},
            {"name", "Shop"},
            {"provider", "codex"},
            {"execution_policy", "ask"},
            {"members",
             QJsonArray{member("lead", "leader", "claude"), member("dev1", "developer", "codex"),
                        member("dev2", "developer", "codex", false),
                        member("rev", "reviewer", "claude")}}};
}

QJsonObject site() {
    return {{"id", "8"},
            {"name", "Site"},
            {"provider", "codex"},
            {"execution_policy", "ask"},
            {"members", QJsonArray{member("chief", "leader", "codex"),
                                   member("maker", "developer", "codex")}}};
}

QVariantMap listed(const QString& id, const QString& title, const QString& provider,
                   bool running = false) {
    return {{"id", id},
            {"title", title},
            {"provider", provider},
            {"model", provider == "claude" ? "opus" : "gpt-5"},
            {"effort", "medium"},
            {"running", running}};
}

QVariantMap selected(const QString& id, const QString& session = {}) {
    return {{"path", "/repo"}, {"id", id}, {"sessionId", session}};
}

const QHash<QString, QVariantList> conversations{
    {"/repo",
     {listed("solo", "Refund endpoint", "codex", true), listed("kept", "Kept", "claude")}}};

AgentChangeSelection choose(const QStringList& teamIds, const QVariantList& rows) {
    return agentChangeSelection(rows, teamIds, {shop(), site()}, conversations);
}

QSet<QString> all(const AgentChangeSelection& selection) {
    QSet<QString> keys;
    for (const AgentChangeRow& row : selection.rows)
        keys.insert(row.key);
    return keys;
}

QStringList keys(const AgentChangeSelection& selection) {
    QStringList result;
    for (const AgentChangeRow& row : selection.rows)
        result.append(row.key);
    return result;
}

QJsonObject result(const QString& session, const QString& status, const QString& applies = {}) {
    return {{"session_id", session}, {"status", status}, {"applies", applies}};
}

// Holds each team.provider.set until the test answers it.
struct FakeDaemon {
    QList<QJsonObject> sent;
    QList<TeamDirectory::Reply> replies;
    TeamDirectory::Transport transport() {
        return [this](const QString& type, const QJsonObject& payload, TeamDirectory::Reply reply) {
            if (type == "team.provider.set") {
                sent.append(payload);
                replies.append(std::move(reply));
            } else {
                reply({{"ok", true}}, {});
            }
        };
    }
};

} // namespace

class SidebarAgentChangeTest final : public QObject {
    Q_OBJECT

  private:
    FakeDaemon daemon_;
    std::unique_ptr<TeamDirectory> teams_;
    QHash<QString, std::function<void(const QString&)>> applies_;

    SidebarAgentChangeForm::Services services(const QStringList& unusable = {}) {
        return {.teams = teams_.get(),
                .unusable = [unusable] { return unusable; },
                .apply =
                    [this](const AgentChangeRow& row, const TeamAgent&,
                           std::function<void(const QString&)> done) {
                        applies_.insert(row.key, std::move(done));
                    }};
    }

    static QString badge(const SidebarAgentChangeForm& form, const QString& key) {
        return form.findChild<faifo::Badge*>("agentChangeBadge_" + key)->text();
    }

    static QString line(const QWidget* form, const QString& key) {
        return form->findChild<team_page::Text*>("agentChangeResultLine_" + key)->text();
    }

    static void pick(SidebarAgentChangeForm& form, const QString& provider) {
        faifo::Select* providers = form.chooser()->providers();
        providers->setCurrentIndex(providers->findData(provider));
    }

  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("FaifoCodeTests");
        QCoreApplication::setApplicationName("SidebarAgentChangeTest");
        QSettings().clear();
    }

    void init() {
        daemon_ = {};
        applies_.clear();
        teams_ = std::make_unique<TeamDirectory>();
        teams_->setTransport(daemon_.transport());
        teams_->setAvailable(true);
    }

    // A whole team row counts all its members; a member also selected is counted once.
    void eachConversationIsCountedOnce() {
        const AgentChangeSelection selection =
            choose({"7"}, {selected("c1", "dev1"), selected("solo"), selected("solo"),
                           selected("c2", "maker"), selected("gone")});
        QCOMPARE(keys(selection), (QStringList{"lead", "dev1", "dev2", "rev", "solo", "maker"}));
        QCOMPARE(selection.teams.size(), 2);
        QCOMPARE(selection.wholeTeams, QSet<QString>{"7"});
        QVERIFY(selection.rows.at(2).running);
        QVERIFY(selection.rows.at(4).running);
    }

    void theWholeTeamMovesItsDefaultAndLoneMembersDoNot() {
        const AgentChangeSelection selection =
            choose({"7"}, {selected("c2", "chief"), selected("c3", "maker"), selected("solo"),
                           selected("kept")});
        const AgentChangePlan plan = agentChangePlan(selection, all(selection), claude);
        QCOMPARE(plan.when.value("dev1"), AgentChangeWhen::NextTurn);
        QCOMPARE(plan.when.value("dev2"), AgentChangeWhen::AfterThisTurn);
        QCOMPARE(plan.when.value("lead"), AgentChangeWhen::Unchanged);
        QCOMPARE(plan.when.value("solo"), AgentChangeWhen::NextMessage);
        QCOMPARE(plan.when.value("kept"), AgentChangeWhen::Unchanged);
        QCOMPARE(plan.conversations, QStringList{"solo"});
        QCOMPARE(plan.teams.size(), 2);
        QVERIFY(!plan.teams.first().payload.contains("members"));
        // Every member of Site, one by one: its default stays.
        QCOMPARE(plan.teams.last().payload.value("members").toArray(),
                 QJsonArray::fromStringList({"chief", "maker"}));
        QCOMPARE(plan.defaultChanges, QStringList{"Shop"});
        QVERIFY(plan.defaultKept.isEmpty());

        QSet<QString> checked = all(selection);
        checked.remove("dev1");
        const AgentChangePlan partial = agentChangePlan(selection, checked, claude);
        QCOMPARE(partial.teams.first().payload.value("members").toArray(), QJsonArray{"dev2"});
        QCOMPARE(partial.defaultKept, QStringList{"Shop"});
        QVERIFY(partial.defaultChanges.isEmpty());
    }

    // Choosing the agent a member still runs on takes back the switch that waits.
    void aPendingSwitchIsTakenBack() {
        QJsonObject team = site();
        QJsonArray members = team.value("members").toArray();
        QJsonObject waiting = member("maker", "developer", "claude");
        waiting.insert("pending_switch", QJsonObject{{"provider", "codex"}, {"model", "gpt-5"}});
        members.replace(1, waiting);
        team.insert("members", members);
        const AgentChangeSelection selection =
            agentChangeSelection({selected("c3", "maker")}, {}, {team}, conversations);
        const AgentChangePlan plan = agentChangePlan(selection, all(selection), claude);
        QCOMPARE(plan.when.value("maker"), AgentChangeWhen::NextTurn);
        QCOMPARE(plan.teams.size(), 1);
        QCOMPARE(plan.teams.first().payload.value("members").toArray(), QJsonArray{"maker"});
    }

    // Everyone is there already; the team's default is not, so the request is still sent.
    void aWholeTeamAlreadyThereStillMovesItsDefault() {
        QJsonObject team = site();
        team.insert("provider", "claude");
        team.insert("execution_policy", "full");
        const AgentChangeSelection selection =
            agentChangeSelection({}, {"8"}, {team}, conversations);
        const AgentChangePlan plan = agentChangePlan(selection, all(selection), codex);
        QCOMPARE(plan.when.value("chief"), AgentChangeWhen::Unchanged);
        QCOMPARE(plan.teams.size(), 1);
        QCOMPARE(plan.defaultChanges, QStringList{"Site"});
        QVERIFY(!plan.teams.first().payload.contains("members"));
    }

    void aReviewerThatCannotReviewIsNeverAskedToMove() {
        const AgentChangeSelection selection = choose({"7"}, {});
        const AgentChangePlan plan = agentChangePlan(selection, all(selection), codex);
        QCOMPARE(plan.when.value("rev"), AgentChangeWhen::NeedsFullAccess);
        QCOMPARE(plan.teams.first().payload.value("members").toArray(), QJsonArray{"lead"});
        QVERIFY(!plan.teams.first().payload.contains("execution_policy"));
        QVERIFY(plan.defaultKept.isEmpty());
        const AgentChangePlan never =
            agentChangePlan(selection, all(selection), {"copilot", "gpt-4", "medium"});
        QCOMPARE(never.when.value("rev"), AgentChangeWhen::CannotReview);
    }

    void theDialogSaysWhenEachSwitches() {
        const AgentChangeSelection selection = choose({"7"}, {selected("solo")});
        SidebarAgentChangeForm form(services({"copilot"}), selection, models);
        const auto* items = qobject_cast<QStandardItemModel*>(form.chooser()->providers()->model());
        const int copilot = form.chooser()->providers()->findData("copilot");
        QVERIFY(copilot < 0 || !items->item(copilot)->isEnabled());
        pick(form, "claude");
        QCOMPARE(badge(form, "solo"), QStringLiteral("Next message"));
        QCOMPARE(badge(form, "dev1"), QStringLiteral("Next turn"));
        QCOMPARE(badge(form, "dev2"), QStringLiteral("After this turn"));
        QCOMPARE(badge(form, "rev"), QStringLiteral("Unchanged"));
        QVERIFY(form.row("dev1")->description().startsWith("Shop · "));
        QVERIFY(form.row("solo")->description().startsWith("Conversation · "));
        auto* summary = form.findChild<faifo::Banner*>("agentChangeSummary");
        QVERIFY(summary->message().contains("your next message"));
        QVERIFY(summary->message().contains("a schedule, a job or another agent"));
        QVERIFY(summary->message().contains("default agent of Shop changes"));
        form.row("dev1")->setChecked(false);
        QVERIFY(summary->message().contains("Shop keeps its default agent"));
        pick(form, "codex");
        auto* blocked = form.findChild<faifo::Banner*>("agentChangeBlocked");
        QVERIFY(blocked->message().contains("Full access"));
        QCOMPARE(badge(form, "rev"), QStringLiteral("Not switched"));
        for (const QString& key : all(selection))
            form.row(key)->setChecked(false);
        QVERIFY(!form.canSubmit());
    }

    // One team is refused and the plain conversation fails; the rest still switch, and every
    // line says what happened.
    void aPartialRefusalKeepsTheDialogWithEachResult() {
        const AgentChangeSelection selection =
            choose({"7", "8"}, {selected("solo"), selected("kept")});
        SidebarAgentChangeForm form(services(), selection, models);
        pick(form, "claude");
        form.submit();
        QVERIFY(form.isSending());
        QCOMPARE(daemon_.sent.size(), 2);
        QCOMPARE(QStringList(applies_.keys()), QStringList{"solo"});
        // A second press sends nothing.
        form.submit();
        QCOMPARE(daemon_.sent.size(), 2);
        daemon_.replies.at(0)(
            {{"ok", true},
             {"results",
              QJsonArray{result("lead", "unchanged"), result("dev1", "pending", "next_turn"),
                         result("dev2", "pending", "after_current_turn"),
                         result("rev", "unchanged")}}},
            {});
        daemon_.replies.at(1)({{"ok", false}, {"error_message", "Sign in to Claude first."}},
                              "Sign in to Claude first.");
        QVERIFY(!form.showsResults());
        applies_.value("solo")("The conversation no longer exists.");
        QVERIFY(form.showsResults());
        QVERIFY(line(&form, "chief").contains("Sign in to Claude first."));
        QVERIFY(line(&form, "maker").startsWith("Site · Not switched"));
        QVERIFY(line(&form, "solo").contains("no longer exists"));
        QVERIFY(line(&form, "kept").contains("Already on"));
        QCOMPARE(form.findChild<faifo::Badge*>("agentChangeResultBadge_dev2")->text(),
                 QStringLiteral("After this turn"));
        auto* done = form.findChild<faifo::Banner*>("agentChangeDone");
        QCOMPARE(done->title(), QStringLiteral("2 conversations move to Claude"));
        QVERIFY(done->message().contains("3 conversations were not switched"));
        QVERIFY(done->message().contains("default agent of Shop is now"));
    }

    // The connection drops after the first team answered: the second says so, nothing is lost.
    void aLostConnectionIsSaidPerConversation() {
        const AgentChangeSelection selection = choose({"7", "8"}, {});
        QWidget window;
        window.resize(1024, 800);
        window.show();
        faifo::Dialog* dialog =
            SidebarAgentChangeForm::present(&window, services(), selection, models);
        auto* form = dialog->findChild<SidebarAgentChangeForm*>();
        auto* send = dialog->findChild<faifo::Button*>("agentChangeAccept");
        auto* cancel = dialog->findChild<faifo::Button*>("agentChangeCancel");
        pick(*form, "claude");
        send->click();
        QVERIFY(!send->isEnabled());
        QCOMPARE(cancel->text(), QStringLiteral("Close"));
        daemon_.replies.at(0)(
            {{"ok", true}, {"results", QJsonArray{result("dev1", "pending", "next_turn")}}}, {});
        daemon_.replies.at(1)({}, "The connection to FaifoEngine was lost.");
        QVERIFY(dialog->isOpen());
        QVERIFY(form->showsResults());
        QVERIFY(line(form, "maker").contains("connection to FaifoEngine was lost"));
        QVERIFY(!send->isVisible());
        QCOMPARE(cancel->text(), QStringLiteral("Done"));
        cancel->click();
    }

    // The chosen provider signs out while the dialog is open: nothing is sent or saved.
    void aProviderThatSignedOutIsNotSent() {
        QStringList signedOut;
        SidebarAgentChangeForm::Services changing = services();
        changing.unusable = [&signedOut] { return signedOut; };
        SidebarAgentChangeForm form(std::move(changing), choose({"7"}, {selected("solo")}), models);
        pick(form, "claude");
        signedOut = {"claude"};
        form.submit();
        QVERIFY(daemon_.sent.isEmpty());
        QVERIFY(applies_.isEmpty());
        QVERIFY(!form.isSending());
        QVERIFY(!form.showsResults());
        QVERIFY(form.chooser()->agent().provider != "claude");
        auto* blocked = form.findChild<faifo::Banner*>("agentChangeBlocked");
        QVERIFY(blocked->title().contains("Claude is no longer ready"));
    }

    // Only the team's default moves and the engine refuses: the reason is still said.
    void aRefusedDefaultChangeIsSaid() {
        QJsonObject team = site();
        team.insert("provider", "claude");
        team.insert("execution_policy", "full");
        SidebarAgentChangeForm form(services(),
                                    agentChangeSelection({}, {"8"}, {team}, conversations), models);
        pick(form, "codex");
        form.submit();
        QCOMPARE(daemon_.sent.size(), 1);
        daemon_.replies.at(0)({{"ok", false}, {"error_message", "Sign in to Codex first."}},
                              "Sign in to Codex first.");
        QVERIFY(form.showsResults());
        QVERIFY(form.findChild<faifo::Banner*>("agentChangeDone")
                    ->message()
                    .contains("default agent of Site was not changed: Sign in to Codex first."));
    }

    void theDialogAndItsResultsInBothThemes_data() {
        QTest::addColumn<bool>("dark");
        QTest::newRow("light") << false;
        QTest::newRow("dark") << true;
    }

    // Rows that cannot move are said before and after sending, and the card fits its window.
    // FAIFOCODE_SIDEBAR_AGENT_SHOTS saves both states as PNGs.
    void theDialogAndItsResultsInBothThemes() {
        QFETCH(bool, dark);
        ThemeManager theme(*qApp);
        theme.setMode(dark ? ThemeManager::Mode::Dark : ThemeManager::Mode::Light);
        QWidget window;
        window.resize(1024, 800);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        faifo::Dialog* dialog = SidebarAgentChangeForm::present(
            &window, services(), choose({"7"}, {selected("kept"), selected("c3", "maker")}),
            models);
        auto* form = dialog->findChild<SidebarAgentChangeForm*>();
        pick(*form, "codex");
        const QString shots = qEnvironmentVariable("FAIFOCODE_SIDEBAR_AGENT_SHOTS");
        const auto shoot = [&](const char* name) {
            QTest::qWait(300);
            if (!shots.isEmpty())
                QVERIFY(window.grab().save(
                    QStringLiteral("%1/%2-%3.png")
                        .arg(shots, QLatin1String(name), QLatin1String(dark ? "dark" : "light"))));
        };
        QTRY_VERIFY(dialog->card()->geometry().bottom() < window.height());
        shoot("dialog");
        auto* scroll = dialog->findChild<QScrollArea*>("teamDialogScroll");
        scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
        shoot("dialog-end");
        form->submit();
        daemon_.replies.at(0)(
            {{"ok", true}, {"results", QJsonArray{result("lead", "pending", "next_turn")}}}, {});
        applies_.value("kept")({});
        QVERIFY(form->showsResults());
        QTRY_VERIFY(dialog->card()->geometry().bottom() < window.height());
        QVERIFY(line(form, "rev").contains("Full access"));
        shoot("results");
        dialog->reject();
    }

    // The choice of a conversation off a team is still there after a restart, unless another
    // client moved the conversation while the app was closed.
    void aChoiceSurvivesARestartUnlessMovedElsewhere() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString path = QFileInfo(directory.path()).canonicalFilePath();
        CodexAppServer server("/nonexistent/fake-codex");
        const auto discover = [&](AgentSessionManager& manager, const QString& adapter) {
            emit server.daemonSessionDiscovered(QJsonObject{{"session_id", "s1"},
                                                            {"session_generation", 1},
                                                            {"worktree_path", path},
                                                            {"adapter", adapter},
                                                            {"state", "ready"}});
            QCoreApplication::processEvents();
            const QVariantList listedNow = manager.conversations(path);
            return listedNow.size() == 1 ? listedNow.first().toMap() : QVariantMap{};
        };
        QString id;
        {
            AgentSessionManager manager(&server);
            id = discover(manager, "codex").value("id").toString();
            QString error = "unanswered";
            manager.setConversationAgent(path, id, "claude", "opus", "medium",
                                         [&error](const QString& text) { error = text; });
            QCOMPARE(error, QString{});
        }
        {
            AgentSessionManager manager(&server);
            const QVariantMap kept = discover(manager, "codex");
            QCOMPARE(kept.value("provider").toString(), QStringLiteral("claude"));
            QCOMPARE(kept.value("model").toString(), QStringLiteral("opus"));
        }
        {
            AgentSessionManager manager(&server);
            QCOMPARE(discover(manager, "antigravity").value("provider").toString(),
                     QStringLiteral("antigravity"));
        }
        // Settings of an earlier release name no daemon agent.
        const QString key =
            "agent/sessions/" +
            QString::fromLatin1(
                QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha256).toHex());
        QVariantMap workspace = QSettings().value(key).toMap();
        QVariantList sessions = workspace.value("conversations").toList();
        QVERIFY(!sessions.isEmpty());
        QVariantMap old = sessions.first().toMap();
        old.remove("daemonAdapter");
        old.insert("provider", "claude");
        sessions.replace(0, old);
        workspace.insert("conversations", sessions);
        QSettings().setValue(key, workspace);
        {
            AgentSessionManager manager(&server);
            QCOMPARE(discover(manager, "codex").value("provider").toString(),
                     QStringLiteral("codex"));
        }
        QSettings().clear();
    }
};

QTEST_MAIN(SidebarAgentChangeTest)
#include "SidebarAgentChangeTest.moc"
