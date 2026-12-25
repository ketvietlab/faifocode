// The self-install card (T-41, mockups/qt AgentInstallCard): every state it can be in, from
// what FaifoEngine reports, above the composer and in Settings → Providers. Type in Terminal
// types the command and never presses Return. No provider is started or downloaded.
#include "agent/AgentInstallGuide.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/CodexAppServer.h"
#include "agent/ProviderRuntimeStatus.h"
#include "app/AgentInstallPanel.h"
#include "app/SettingsProvidersPage.h"
#include "terminal/TerminalPanel.h"
#include "terminal/TerminalView.h"
#include "ui/Theme.h"

#include "FaifoAppearance.h"
#include "FaifoBadge.h"
#include "FaifoButton.h"

#include <QAbstractButton>
#include <QDir>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QQuickItem>
#include <QQuickView>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using namespace faifocode;

namespace {
QQuickItem* shownItem(QQuickItem* item, const QString& name) {
    if (item == nullptr || !item->isVisible())
        return nullptr;
    if (item->objectName() == name)
        return item;
    for (auto* child : item->childItems())
        if (auto* match = shownItem(child, name))
            return match;
    return nullptr;
}

const QString codexInstall = QStringLiteral("npm install -g @openai/codex@0.180.0");

// A runtime_status entry of an agent the user installs.
QJsonObject agent(const QString& provider, const QString& state, const QString& status = {},
                  QJsonObject readiness = {}) {
    readiness.insert("state", state);
    if (!readiness.contains("install_command"))
        readiness.insert("install_command",
                         provider == "codex" ? codexInstall : "npm install -g " + provider);
    if (!readiness.contains("login_command"))
        readiness.insert("login_command", provider + " login");
    return {{"provider", provider},
            {"name", provider},
            {"status", !status.isEmpty()    ? status
                       : state == "missing" ? QStringLiteral("missing")
                                            : QStringLiteral("supported")},
            {"version", state == "missing"  ? QString()
                        : status == "newer" ? QStringLiteral("0.186.0")
                                            : QStringLiteral("0.180.0")},
            {"minimum", "0.142.1"},
            {"newest_tested", "0.180.0"},
            {"executable", state == "missing" ? QString() : "/usr/local/bin/" + provider},
            {"capabilities", QJsonArray{}},
            {"readiness", readiness}};
}

// Claude as FaifoEngine reports the pair the user installs.
QJsonObject claudePair(const QString& state, const QString& signIn = "unknown",
                       const bool npm = true) {
    const bool runs = state == "ready" || state == "ready_older";
    QJsonObject entry =
        agent("claude", runs ? signIn : state,
              state == "missing"    ? "missing"
              : state == "outdated" ? "outdated"
              : runs                ? "supported"
                                    : "unknown",
              QJsonObject{{"install_command", "npm install --prefix '/home/u/.faifocode/claude'"},
                          {"repair_command", "npm ci --prefix '/home/u/.faifocode/claude'"},
                          {"login_command", "'/home/u/.faifocode/claude/claude' auth login"}});
    entry.insert("newest_tested", "0.3.354");
    entry.remove("minimum");
    entry.remove("version");
    if (runs) {
        entry.insert("version", "0.3.354");
        entry.insert("components", QJsonObject{{"claude_code", "2.1.354"}});
    }
    QJsonObject pair{{"source", "user"},
                     {"state", state},
                     {"folder", "/home/u/.faifocode/claude/0.3.354"},
                     {"claude_code_version", "2.1.354"},
                     {"npm_found", npm}};
    if (state == "node_missing") {
        pair.insert("node_minimum", "22");
        pair.insert("node_found", "18.19.1");
    }
    entry.insert("pair", pair);
    return entry;
}

QString phaseOf(const QVariantMap& state, const QString& provider) {
    return state.value("installs").toMap().value(provider).toMap().value("phase").toString();
}

QVariantMap typed(const QString& provider, const QString& from, const int checks = 0) {
    return {{provider, QVariantMap{{"from", from}, {"command", codexInstall}, {"checks", checks}}}};
}
} // namespace

class AgentInstallTest final : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void statesFollowWhatFaifoEngineReports_data();
    void statesFollowWhatFaifoEngineReports();
    void waitingFollowsTheTypedCommand();
    void claudeSignInIsOfferedAfterItsInstall();
    void claudeThatShipsWithFaifoCodeKeepsItsGuide();
    void unknownSignInStillMovesOn_data();
    void unknownSignInStillMovesOn();
    void checkAgainSaysWhatItFound();
    void aCliThatCannotStartSaysWhy_data();
    void aCliThatCannotStartSaysWhy();
    void aCliThatCannotStartOffersOnlyWhatCanRun_data();
    void aCliThatCannotStartOffersOnlyWhatCanRun();
    void closingWithNoAgentCloses();
    void settingsOfARemoteMachineTypeNothing();
    void settingsCardsFitANarrowPage();
    void cardsAboveTheComposer_data();
    void cardsAboveTheComposer();
    void theChooserOffersTheAgents();
    void typeInTerminalTypesAndNeverRuns();
    void settingsCardsTypeAndWait();
};

void AgentInstallTest::statesFollowWhatFaifoEngineReports_data() {
    QTest::addColumn<QJsonObject>("entry");
    QTest::addColumn<QString>("phase");
    QTest::addColumn<QString>("command");
    QTest::addColumn<bool>("blocks");
    QTest::newRow("install") << agent("codex", "missing") << "install" << codexInstall << true;
    QTest::newRow("node") << agent("codex", "missing", {}, {{"node_missing", true}}) << "node"
                          << codexInstall << true;
    QTest::newRow("detected") << agent("codex", "signed_out") << "detected" << "codex login"
                              << true;
    QTest::newRow("outdated") << agent("codex", "outdated", "outdated",
                                       {{"update_command", codexInstall}})
                              << "outdated" << codexInstall << true;
    QTest::newRow("newer") << agent("codex", "ready", "newer") << "newer" << codexInstall << false;
    QTest::newRow("claude missing") << claudePair("missing") << "install"
                                    << "npm install --prefix '/home/u/.faifocode/claude'" << true;
    QTest::newRow("claude damaged") << claudePair("mismatch") << "damaged"
                                    << "npm ci --prefix '/home/u/.faifocode/claude'" << true;
    QTest::newRow("claude unfinished") << claudePair("incomplete") << "damaged"
                                       << "npm ci --prefix '/home/u/.faifocode/claude'" << true;
    QTest::newRow("claude node") << claudePair("node_missing") << "node"
                                 << "npm install --prefix '/home/u/.faifocode/claude'" << true;
    QTest::newRow("claude without npm")
        << claudePair("missing", "unknown", false) << "node"
        << "npm install --prefix '/home/u/.faifocode/claude'" << true;
    QTest::newRow("claude outdated") << claudePair("outdated") << "outdated"
                                     << "npm install --prefix '/home/u/.faifocode/claude'" << true;
    QTest::newRow("claude sign in") << claudePair("ready", "signed_out") << "detected"
                                    << "'/home/u/.faifocode/claude/claude' auth login" << false;
}

void AgentInstallTest::statesFollowWhatFaifoEngineReports() {
    QFETCH(QJsonObject, entry);
    QFETCH(QString, phase);
    QFETCH(QString, command);
    QFETCH(bool, blocks);
    const QString provider = entry.value("provider").toString();
    const QVariantMap state = ProviderRuntimeStatus::stateFrom({entry});
    const QVariantMap card = state.value("installs").toMap().value(provider).toMap();
    QCOMPARE(card.value("phase").toString(), phase);
    QCOMPARE(card.value("command").toString(), command);
    // The vendor and its terms come with every card.
    QVERIFY(!card.value("vendor").toString().isEmpty());
    QVERIFY(!card.value("terms").toList().isEmpty());
    QVERIFY(!card.value("title").toString().isEmpty());
    const QVariantMap guide = state.value("setups").toMap().value(provider).toMap();
    // Claude keeps sending while signed out: only a turn finds the sign-in (ADR 0110).
    QCOMPARE(guide.value("blocking").toBool(), blocks);
    // A newer version works, so it has no guide; every other card is inside one.
    if (phase != "newer")
        QCOMPARE(guide.value("install").toMap().value("phase").toString(), phase);
    else
        QVERIFY(guide.isEmpty());
}

void AgentInstallTest::waitingFollowsTheTypedCommand() {
    const QJsonArray missing{agent("codex", "missing")};
    const auto state = [&](const QVariantMap& record) {
        return ProviderRuntimeStatus::stateFrom(missing, {}, record);
    };
    QCOMPARE(phaseOf(state(typed("codex", "install")), "codex"), QStringLiteral("waiting"));
    const QVariantMap once = state(typed("codex", "install", 1));
    QCOMPARE(phaseOf(once, "codex"), QStringLiteral("waiting"));
    QVERIFY(once.value("installs")
                .toMap()
                .value("codex")
                .toMap()
                .value("note")
                .toString()
                .contains(QStringLiteral("press Return"), Qt::CaseInsensitive));
    QCOMPARE(phaseOf(state(typed("codex", "install", 2)), "codex"), QStringLiteral("notfound"));
    // The message stays held all along.
    QVERIFY(once.value("setups").toMap().value("codex").toMap().value("blocking").toBool());

    // FaifoEngine finds it: sign in next, without a restart; then ready.
    const QVariantMap found = ProviderRuntimeStatus::stateFrom({agent("codex", "signed_out")}, {},
                                                               typed("codex", "install", 2));
    QCOMPARE(phaseOf(found, "codex"), QStringLiteral("detected"));
    const QVariantMap done =
        ProviderRuntimeStatus::stateFrom({agent("codex", "ready")}, {}, typed("codex", "detected"));
    QCOMPARE(phaseOf(done, "codex"), QStringLiteral("ready"));
    QVERIFY(!done.value("setups").toMap().contains("codex"));
    // Without a typed command a working agent has no card.
    QCOMPARE(phaseOf(ProviderRuntimeStatus::stateFrom({agent("codex", "ready")}), "codex"),
             QString());
    // A newer version the user keeps has no card.
    QCOMPARE(phaseOf(ProviderRuntimeStatus::stateFrom({agent("codex", "ready", "newer")}, {}, {},
                                                      {{"codex", "0.186.0"}}),
                     "codex"),
             QString());
}

void AgentInstallTest::claudeSignInIsOfferedAfterItsInstall() {
    // A turn is what tells whether Claude is signed in: no card until the user installed it.
    QCOMPARE(phaseOf(ProviderRuntimeStatus::stateFrom({claudePair("ready")}), "claude"), QString());
    const QVariantMap state =
        ProviderRuntimeStatus::stateFrom({claudePair("ready")}, {}, typed("claude", "install"));
    const QVariantMap card = state.value("installs").toMap().value("claude").toMap();
    QCOMPARE(card.value("phase").toString(), QStringLiteral("detected"));
    QCOMPARE(card.value("command").toString(),
             QStringLiteral("'/home/u/.faifocode/claude/claude' auth login"));
    QVERIFY(card.value("body").toString().contains(QStringLiteral("2.1.354")));
    QVERIFY(!card.value("body").toString().contains(QStringLiteral("not signed in")));
    // It never holds a message back.
    QVERIFY(!state.value("setups").toMap().contains("claude"));
}

void AgentInstallTest::claudeThatShipsWithFaifoCodeKeepsItsGuide() {
    // No pair of the user's: Claude runs from the package, so there is nothing to install.
    const QVariantMap state = ProviderRuntimeStatus::stateFrom({agent("claude", "signed_out")});
    QCOMPARE(phaseOf(state, "claude"), QString());
    QCOMPARE(state.value("setups").toMap().value("claude").toMap().value("id").toString(),
             QStringLiteral("claude-signed-out"));
}

// Copilot, Antigravity and Grok Build can't say whether they're signed in until a turn.
void AgentInstallTest::unknownSignInStillMovesOn_data() {
    QTest::addColumn<QString>("provider");
    QTest::addColumn<QString>("login");
    QTest::newRow("copilot") << "copilot" << "copilot login";
    QTest::newRow("antigravity") << "antigravity" << "antigravity login";
    QTest::newRow("grok") << "grok" << "grok login";
}

void AgentInstallTest::unknownSignInStillMovesOn() {
    QFETCH(QString, provider);
    QFETCH(QString, login);
    // FaifoEngine names no command for Copilot outside Windows.
    const QJsonObject readiness =
        provider == "copilot" ? QJsonObject{{"login_command", ""}} : QJsonObject{};
    const QJsonObject installed = agent(provider, "unknown", {}, readiness);
    const QVariantMap card =
        ProviderRuntimeStatus::stateFrom({installed}, {}, typed(provider, "install", 1))
            .value("installs")
            .toMap()
            .value(provider)
            .toMap();
    QCOMPARE(card.value("phase").toString(), QStringLiteral("detected"));
    QCOMPARE(card.value("command").toString(), login);
    for (const char* from : {"outdated", "newer"})
        QCOMPARE(phaseOf(ProviderRuntimeStatus::stateFrom({installed}, {}, typed(provider, from)),
                         provider),
                 QStringLiteral("ready"));
    const QJsonObject newer = agent(provider, "unknown", "newer", readiness);
    QCOMPARE(phaseOf(ProviderRuntimeStatus::stateFrom({newer}), provider), QStringLiteral("newer"));
    // Nothing typed and nothing to say: no card.
    QCOMPARE(phaseOf(ProviderRuntimeStatus::stateFrom({installed}), provider), QString());
}

void AgentInstallTest::checkAgainSaysWhatItFound() {
    const auto note = [](const QJsonObject& entry, const QString& from) {
        const QVariantMap record{
            {"codex", QVariantMap{{"from", from}, {"command", ""}, {"checks", 1}}}};
        return ProviderRuntimeStatus::stateFrom({entry}, {}, record)
            .value("installs")
            .toMap()
            .value("codex")
            .toMap()
            .value("note")
            .toString();
    };
    QCOMPARE(note(agent("codex", "missing", {}, {{"node_missing", true}}), "node"),
             QStringLiteral("Node.js is still not found."));
    QCOMPARE(note(agent("codex", "outdated", "outdated", {{"update_command", codexInstall}}),
                  "outdated"),
             QStringLiteral("Still too old."));
    // Node.js was what was missing; the install it unblocks has not been checked yet.
    QCOMPARE(note(agent("codex", "missing"), "node"), QString());
    QCOMPARE(note(agent("codex", "missing"), "install"), QStringLiteral("Still not found."));
}

void AgentInstallTest::aCliThatCannotStartSaysWhy_data() {
    QTest::addColumn<QString>("failure");
    QTest::addColumn<bool>("reinstall");
    QTest::newRow("broken file") << "broken_file" << true;
    QTest::newRow("launch error") << "launch" << false;
    QTest::newRow("older FaifoEngine") << QString() << false;
}

void AgentInstallTest::aCliThatCannotStartSaysWhy() {
    QFETCH(const QString, failure);
    QFETCH(const bool, reinstall);
    const QString reason = QStringLiteral("Codex could not be started: the reason.");
    QJsonObject entry = agent("codex", "missing");
    entry.insert("executable", "/usr/local/bin/codex");
    entry.insert("message", reason);
    if (!failure.isEmpty())
        entry.insert("start_failure", failure);
    const QVariantMap card =
        ProviderRuntimeStatus::stateFrom({entry}).value("installs").toMap().value("codex").toMap();
    QCOMPARE(card.value("phase").toString(), QStringLiteral("unstartable"));
    QCOMPARE(card.value("body").toString(), reason);
    QCOMPARE(card.value("reinstall").toBool(), reinstall);

    AgentInstallPanel panel(card);
    const auto variant = [&panel](const char* name) {
        const auto* button = panel.findChild<faifo::Button*>(QLatin1String(name));
        return button == nullptr ? std::optional<faifo::ButtonVariant>() : button->variant();
    };
    QCOMPARE(variant("agentInstallType"),
             reinstall ? faifo::ButtonVariant::Primary : faifo::ButtonVariant::Secondary);
    QCOMPARE(variant("agentInstallCheck"),
             reinstall ? faifo::ButtonVariant::Ghost : faifo::ButtonVariant::Primary);
    panel.ensurePolished();
    QVERIFY(panel.minimumSizeHint().width() <= 420);
}

void AgentInstallTest::aCliThatCannotStartOffersOnlyWhatCanRun_data() {
    QTest::addColumn<QString>("failure");
    QTest::addColumn<QJsonObject>("readiness");
    QTest::addColumn<QString>("remoteHost");
    QTest::addColumn<bool>("typable");
    QTest::addColumn<bool>("checkFirst");
    const QJsonObject none;
    const QJsonObject noCommand{{"install_command", QString()}};
    const QJsonObject noNpm{{"node_missing", true}};
    QTest::newRow("launch error") << "launch" << none << QString() << true << true;
    QTest::newRow("broken file") << "broken_file" << none << QString() << true << false;
    QTest::newRow("on a Linux machine") << "launch" << none << "box" << false << true;
    QTest::newRow("no command") << "launch" << noCommand << QString() << false << true;
    QTest::newRow("no npm") << "launch" << noNpm << QString() << false << true;
    QTest::newRow("broken file, no npm") << "broken_file" << noNpm << QString() << false << true;
}

// The card above the composer, which decides its buttons in QML.
void AgentInstallTest::aCliThatCannotStartOffersOnlyWhatCanRun() {
    QFETCH(const QString, failure);
    QFETCH(const QJsonObject, readiness);
    QFETCH(const QString, remoteHost);
    QFETCH(const bool, typable);
    QFETCH(const bool, checkFirst);
    const QString reason = QStringLiteral("Codex could not be started: the reason.");
    QJsonObject entry = agent("codex", "missing", {}, readiness);
    entry.insert("executable", "/usr/local/bin/codex");
    entry.insert("message", reason);
    entry.insert("start_failure", failure);

    AgentWorkspaceView view;
    view.applyTheme(currentThemePalette());
    view.setAgentAvailable(true);
    view.resize(1200, 900);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    auto* root = view.quickView()->rootObject();
    root->setProperty("selectedProvider", "codex");
    view.setProviderRuntime(
        ProviderRuntimeStatus::stateFrom({entry, agent("grok", "ready")}, remoteHost));
    QQuickItem* card = nullptr;
    QTRY_VERIFY((card = shownItem(root, "agentInstallCard")));
    QCOMPARE(shownItem(card, "agentInstallBody")->property("text").toString().left(reason.size()),
             reason);
    QQuickItem* check = shownItem(card, "agentInstallCheck");
    QVERIFY(check);
    QQuickItem* type = shownItem(card, "agentInstallType");
    QCOMPARE(type != nullptr, typable);
    const auto variant = [](const QQuickItem* button) {
        return button->property("variant").toInt();
    };
    const int primary = static_cast<int>(faifo::ButtonVariant::Primary);
    QCOMPARE(variant(check) == primary, checkFirst);
    if (type != nullptr)
        QCOMPARE(variant(type) == primary, !checkFirst);
}

void AgentInstallTest::closingWithNoAgentCloses() {
    AgentWorkspaceView view;
    view.applyTheme(currentThemePalette());
    view.setAgentAvailable(true);
    view.resize(1200, 900);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    auto* root = view.quickView()->rootObject();
    root->setProperty("selectedProvider", "codex");
    view.setProviderRuntime(
        ProviderRuntimeStatus::stateFrom({agent("codex", "missing"), agent("copilot", "missing")}));
    const auto click = [root](const char* name) {
        QQuickItem* item = nullptr;
        QTRY_VERIFY((item = shownItem(root, QLatin1String(name))));
        QVERIFY(QMetaObject::invokeMethod(item, "clicked"));
    };
    const auto gone = [root] {
        return !shownItem(root, "agentInstallCard") && !shownItem(root, "agentProviderSetupCard");
    };
    click("agentInstallHide");
    QTRY_VERIFY(gone());
    // The model button's way back, then the same on a picked agent's card.
    QVERIFY(QMetaObject::invokeMethod(root, "showProviderSetup"));
    click("agentInstallPick-copilot");
    QTRY_COMPARE(shownItem(root, "agentInstallTitle")->property("text").toString(),
                 QStringLiteral("Install GitHub Copilot"));
    click("agentInstallHide");
    QTRY_VERIFY(gone());
}

void AgentInstallTest::settingsOfARemoteMachineTypeNothing() {
    CodexAppServer server;
    ProviderRuntimeStatus status(&server);
    status.setRemoteHost(QStringLiteral("devbox"));
    QList<bool> fetched;
    SettingsProvidersPage page([&fetched](bool recheck, auto reply) {
        fetched.append(recheck);
        reply({agent("codex", "signed_out")}, {});
    });
    page.setInstallStatus(&status);
    page.refresh();
    auto* panel = page.findChild<AgentInstallPanel*>();
    QVERIFY(panel);
    QVERIFY(!panel->findChild<QAbstractButton*>(QStringLiteral("agentInstallType")));
    fetched.clear();
    panel->findChild<QAbstractButton*>(QStringLiteral("agentInstallCheck"))->click();
    // The status asks for the recheck; the page only reads the answer.
    QTRY_COMPARE(fetched, QList<bool>{false});
    QTest::qWait(50);
    QCOMPARE(fetched.size(), 1);
}

void AgentInstallTest::settingsCardsFitANarrowPage() {
    const QList<QVariantMap> states{
        ProviderRuntimeStatus::stateFrom({claudePair("missing")}),
        ProviderRuntimeStatus::stateFrom({agent("codex", "missing")}, {},
                                         typed("codex", "install")),
        ProviderRuntimeStatus::stateFrom({agent("codex", "ready", "newer")})};
    for (const QVariantMap& state : states) {
        const QVariantMap installs = state.value("installs").toMap();
        QCOMPARE(installs.size(), 1);
        AgentInstallPanel panel(installs.first().toMap());
        panel.ensurePolished();
        QVERIFY2(panel.minimumSizeHint().width() <= 420,
                 qPrintable(installs.first().toMap().value("phase").toString() + u' ' +
                            QString::number(panel.minimumSizeHint().width())));
    }
}

void AgentInstallTest::cardsAboveTheComposer_data() {
    QTest::addColumn<QJsonObject>("entry");
    QTest::addColumn<QVariantMap>("record");
    QTest::addColumn<QString>("shownTitle");
    QTest::addColumn<QStringList>("buttons");
    const QStringList install{"agentInstallType", "agentInstallTerm", "agentInstallCommand"};
    QTest::newRow("install") << agent("codex", "missing") << QVariantMap{} << "Install Codex"
                             << install;
    QTest::newRow("waiting") << agent("codex", "missing") << typed("codex", "install")
                             << "Now press Return in the Terminal"
                             << QStringList{"agentInstallTypeAgain", "agentInstallCheck"};
    QTest::newRow("notfound") << agent("codex", "missing") << typed("codex", "install", 2)
                              << "Can't find Codex yet"
                              << QStringList{"agentInstallType", "agentInstallCheck"};
    QTest::newRow("detected") << agent("codex", "signed_out") << QVariantMap{}
                              << "Codex is installed. Sign in next"
                              << QStringList{"agentInstallType", "agentInstallCommand"};
    QTest::newRow("outdated") << agent("codex", "outdated", "outdated",
                                       {{"update_command", codexInstall}})
                              << QVariantMap{} << "Codex 0.180.0 is too old"
                              << QStringList{"agentInstallType", "agentInstallCheck"};
    QTest::newRow("newer") << agent("codex", "ready", "newer") << QVariantMap{}
                           << "Codex 0.186.0 is newer than tested"
                           << QStringList{"agentInstallKeep", "agentInstallTested"};
    QTest::newRow("damaged") << claudePair("mismatch") << QVariantMap{}
                             << "Claude Code needs repair"
                             << QStringList{"agentInstallType", "agentInstallCommand"};
    QTest::newRow("node") << agent("codex", "missing", {}, {{"node_missing", true}})
                          << QVariantMap{} << "Install Node.js first"
                          << QStringList{"agentInstallGetNode", "agentInstallCheck"};
    QTest::newRow("ready") << agent("codex", "ready") << typed("codex", "detected")
                           << "Codex is ready" << QStringList{"agentInstallHide"};
}

void AgentInstallTest::cardsAboveTheComposer() {
    QFETCH(QJsonObject, entry);
    QFETCH(QVariantMap, record);
    QFETCH(QString, shownTitle);
    QFETCH(QStringList, buttons);
    const QString provider = entry.value("provider").toString();
    AgentWorkspaceView view;
    view.applyTheme(currentThemePalette());
    view.setAgentAvailable(true);
    view.resize(1200, 900);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    auto* root = view.quickView()->rootObject();
    root->setProperty("selectedProvider", provider);
    // Another agent that works, so the card is this one's and not the chooser.
    view.setProviderRuntime(
        ProviderRuntimeStatus::stateFrom({entry, agent("grok", "ready")}, {}, record));
    QQuickItem* card = nullptr;
    QTRY_VERIFY((card = shownItem(root, "agentInstallCard")));
    QVERIFY(!shownItem(root, "agentProviderSetupCard"));
    QCOMPARE(shownItem(card, "agentInstallTitle")->property("text").toString(), shownTitle);
    for (const QString& button : std::as_const(buttons))
        QVERIFY2(shownItem(card, button), qPrintable(button));
    if (const auto directory = qEnvironmentVariable("FAIFOCODE_SETUP_CAPTURE_DIR");
        !directory.isEmpty()) {
        for (const auto mode : {faifo::Appearance::Mode::Light, faifo::Appearance::Mode::Dark}) {
            faifo::Appearance::instance().setMode(mode);
            view.applyTheme(currentThemePalette());
            for (const int width : {1200, 520}) {
                view.resize(width, 900);
                QTest::qWait(150);
                QVERIFY(view.quickView()->grabWindow().save(
                    QStringLiteral("%1/install-%2-%3-%4.png")
                        .arg(directory, QString::fromLatin1(QTest::currentDataTag()),
                             mode == faifo::Appearance::Mode::Dark ? "dark" : "light",
                             width > 600 ? "wide" : "narrow")));
            }
        }
        faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
    }
}

void AgentInstallTest::theChooserOffersTheAgents() {
    AgentWorkspaceView view;
    view.applyTheme(currentThemePalette());
    view.setAgentAvailable(true);
    view.resize(1200, 900);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    auto* root = view.quickView()->rootObject();
    // Nothing installed: the card asks which agent to set up.
    view.setProviderRuntime(
        ProviderRuntimeStatus::stateFrom({agent("codex", "missing"), agent("copilot", "missing")}));
    QQuickItem* card = nullptr;
    QTRY_VERIFY((card = shownItem(root, "agentInstallCard")));
    QCOMPARE(shownItem(card, "agentInstallTitle")->property("text").toString(),
             QStringLiteral("Choose an agent to start"));
    QVERIFY(shownItem(card, "agentInstallPick-codex"));
    if (const auto directory = qEnvironmentVariable("FAIFOCODE_SETUP_CAPTURE_DIR");
        !directory.isEmpty()) {
        for (const auto mode : {faifo::Appearance::Mode::Light, faifo::Appearance::Mode::Dark}) {
            faifo::Appearance::instance().setMode(mode);
            view.applyTheme(currentThemePalette());
            QTest::qWait(150);
            QVERIFY(view.quickView()->grabWindow().save(QDir(directory).filePath(
                QStringLiteral("install-none-%1.png")
                    .arg(mode == faifo::Appearance::Mode::Dark ? "dark" : "light"))));
        }
        faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
        view.applyTheme(currentThemePalette());
    }
    // An agent FaifoEngine does not report is not offered.
    QVERIFY(!shownItem(card, "agentInstallPick-grok"));
    QVERIFY(QMetaObject::invokeMethod(shownItem(card, "agentInstallPick-copilot"), "clicked"));
    QTRY_COMPARE(shownItem(root, "agentInstallTitle")->property("text").toString(),
                 QStringLiteral("Install GitHub Copilot"));
    QVERIFY(QMetaObject::invokeMethod(shownItem(root, "agentInstallChooseAnother"), "clicked"));
    QTRY_COMPARE(shownItem(root, "agentInstallTitle")->property("text").toString(),
                 QStringLiteral("Choose an agent to start"));
}

void AgentInstallTest::typeInTerminalTypesAndNeverRuns() {
    QTemporaryDir directory;
    const QString marker = directory.filePath(QStringLiteral("ran"));
    // What would run if anything pressed Return.
    const QString command = QStringLiteral("touch ") + marker;

    AgentWorkspaceView view;
    view.applyTheme(currentThemePalette());
    view.setAgentAvailable(true);
    view.resize(1200, 900);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    auto* root = view.quickView()->rootObject();
    root->setProperty("selectedProvider", "codex");
    view.setProviderRuntime(ProviderRuntimeStatus::stateFrom(
        {agent("codex", "missing", {}, {{"install_command", command}}), agent("grok", "ready")}));
    QQuickItem* type = nullptr;
    QTRY_VERIFY((type = shownItem(root, "agentInstallType")));
    QSignalSpy terminal(&view, &AgentWorkspaceView::typeInTerminalRequested);
    QSignalSpy noted(&view, &AgentWorkspaceView::installCommandTyped);
    QVERIFY(QMetaObject::invokeMethod(type, "clicked"));
    QCOMPARE(noted.count(), 1);
    QCOMPARE(noted.first().first().toString(), QStringLiteral("codex"));
    QCOMPARE(terminal.count(), 1);
    QCOMPARE(terminal.first().first().toString(), command);

#if defined(Q_OS_UNIX)
    // As MainWindow::typeInTerminal does with it: typed at the prompt, waiting for Return.
    TerminalPanel panel;
    panel.resize(900, 300);
    panel.show();
    panel.start(directory.path());
    panel.typeText(terminal.first().first().toString());
    auto* screen = panel.findChild<TerminalView*>();
    QVERIFY(screen);
    QTRY_VERIFY2_WITH_TIMEOUT(
        screen->visibleText().remove(u'\n').contains(QStringLiteral("touch ")),
        qPrintable(screen->visibleText()), 20000);
    QTest::qWait(1000);
    QVERIFY(!QFile::exists(marker));
#endif
}

void AgentInstallTest::settingsCardsTypeAndWait() {
    QJsonArray providers{agent("codex", "missing"), agent("copilot", "signed_out")};
    SettingsProvidersPage page([&providers](bool, auto reply) { reply(providers, {}); });
    QSignalSpy refreshed(&page, &SettingsProvidersPage::refreshed);
    QTRY_COMPARE(refreshed.count(), 1);
    auto* codex = page.findChild<QWidget*>(QStringLiteral("providerRuntime-codex"));
    auto* panel = codex->findChild<AgentInstallPanel*>();
    QVERIFY(panel);
    QCOMPARE(panel->phase(), QStringLiteral("install"));
    // Setting up an agent is optional: its card opens with Set up.
    QVERIFY(!panel->isVisibleTo(codex));
    codex->findChild<QAbstractButton*>(QStringLiteral("providerRuntimeShowSetup"))->click();
    QVERIFY(panel->isVisibleTo(codex));
    // In the app the page scrolls; here it is tall enough that no row is squeezed.
    page.resize(760, 2600);
    page.show();
    QVERIFY(QTest::qWaitForWindowExposed(&page));
    auto* shown = panel->findChild<QLabel*>(QStringLiteral("providerSetupCommandText"));
    QVERIFY(shown);
    QCOMPARE(shown->text(), codexInstall);
    QTRY_VERIFY2(shown->width() > 100 && shown->height() >= shown->fontMetrics().height(),
                 qPrintable(QStringLiteral("%1x%2 in %3x%4")
                                .arg(shown->width())
                                .arg(shown->height())
                                .arg(panel->width())
                                .arg(panel->height())));
    QSignalSpy typedSpy(&page, &SettingsProvidersPage::typeInTerminalRequested);
    panel->findChild<QAbstractButton*>(QStringLiteral("agentInstallType"))->click();
    QCOMPARE(typedSpy.count(), 1);
    QCOMPARE(typedSpy.first().first().toString(), codexInstall);

    auto* copilot = page.findChild<QWidget*>(QStringLiteral("providerRuntime-copilot"));
    QCOMPARE(copilot->findChild<AgentInstallPanel*>()->phase(), QStringLiteral("detected"));
    QCOMPARE(copilot->findChild<faifo::Badge*>(QStringLiteral("providerRuntimeStatus"))->text(),
             QStringLiteral("Sign in"));

    if (const auto directory = qEnvironmentVariable("FAIFOCODE_SETTINGS_CAPTURE_DIR");
        !directory.isEmpty()) {
        auto* codexPanel = page.findChild<QWidget*>(QStringLiteral("providerRuntime-codex"))
                               ->findChild<AgentInstallPanel*>();
        codexPanel->setVisible(true);
        for (const auto mode : {faifo::Appearance::Mode::Light, faifo::Appearance::Mode::Dark}) {
            faifo::Appearance::instance().setMode(mode);
            QCoreApplication::processEvents();
            QVERIFY(page.grab().save(QDir(directory).filePath(
                QStringLiteral("settings-install-%1.png")
                    .arg(mode == faifo::Appearance::Mode::Dark ? "dark" : "light"))));
        }
        // The waiting card as this page draws it, without a live FaifoEngine behind it.
        const QVariantMap waiting = ProviderRuntimeStatus::stateFrom({agent("codex", "missing")},
                                                                     {}, typed("codex", "install"))
                                        .value("installs")
                                        .toMap()
                                        .value("codex")
                                        .toMap();
        AgentInstallPanel typedPanel(waiting);
        typedPanel.resize(720, typedPanel.sizeHint().height());
        typedPanel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&typedPanel));
        for (const auto mode : {faifo::Appearance::Mode::Light, faifo::Appearance::Mode::Dark}) {
            faifo::Appearance::instance().setMode(mode);
            QCoreApplication::processEvents();
            QVERIFY(typedPanel.grab().save(QDir(directory).filePath(
                QStringLiteral("settings-waiting-%1.png")
                    .arg(mode == faifo::Appearance::Mode::Dark ? "dark" : "light"))));
        }
        faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
    }
}

QTEST_MAIN(AgentInstallTest)
#include "AgentInstallTest.moc"
