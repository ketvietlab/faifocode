// Check again on a provider setup guide (#170, ADR 0110): the real ProviderRuntimeStatus over
// a fake daemon, wired to the workspace as MainWindow wires it. No provider is ever started.
#include "FakeSshLink.h"
#include "RetiredProviders.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/CodexAppServer.h"
#include "agent/DaemonTranscriptProjection.h"
#include "agent/ProviderRuntimeStatus.h"
#include "ssh/SshMachineBackend.h"
#include "ssh/SshMachineStore.h"
#include "ui/Theme.h"

#include "FaifoAppearance.h"

#include <QFile>
#include <QJsonArray>
#include <QQuickItem>
#include <QQuickView>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

using namespace faifocode;
using remote::ssh::SshMachineBackend;
using remote::ssh::SshMachineStore;
using remote::ssh::SshTarget;
using remote::ssh::testing::FakeDaemon;
using remote::ssh::testing::FakeLink;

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

QJsonObject entry(const char* provider, const char* state) {
    const QString id = QString::fromLatin1(provider);
    return {{"provider", provider},
            {"name", id == "claude"  ? "Claude Code"
                     : id == "codex" ? "Codex CLI"
                                     : "Cursor CLI"},
            {"status", QString::fromLatin1(state) == "missing" ? "missing" : "supported"},
            {"capabilities", QJsonArray{}},
            {"readiness", QJsonObject{{"state", state}, {"login_command", "claude"}}}};
}

QString text(QQuickItem* card, const QString& name) {
    auto* item = shownItem(card, name);
    return item == nullptr ? QString() : item->property("text").toString();
}

bool enabled(QQuickItem* card, const QString& name) {
    auto* item = shownItem(card, name);
    return item != nullptr && item->isEnabled();
}

void click(QQuickItem* card, const QString& name) {
    auto* item = shownItem(card, name);
    QVERIFY(item);
    QVERIFY(QMetaObject::invokeMethod(item, "clicked"));
}

const QString primary = QStringLiteral("agentProviderSetupPrimary");
const QString title = QStringLiteral("agentProviderSetupTitle");
const QString reason = QStringLiteral("agentProviderSetupReason");
const QString still = QStringLiteral("agentProviderSetupStill");
const QString failure = QStringLiteral("agentProviderSetupFailure");

struct Window {
    QTemporaryDir directory;
    QString name{QStringLiteral("faifocode-recheck-%1").arg(QCoreApplication::applicationPid())};
    FakeDaemon daemon{name};
    std::unique_ptr<SshMachineStore> store;
    std::unique_ptr<SshMachineBackend> backend;
    std::unique_ptr<CodexAppServer> server;
    std::unique_ptr<ProviderRuntimeStatus> status;
    AgentWorkspaceView view;
    QSignalSpy sent{&view, &AgentWorkspaceView::configuredPromptSubmitted};
    FakeLink* link{nullptr};
    QQuickItem* root{nullptr};

    void answer(const QJsonObject& provider) { answerAll({provider}); }
    void answerAll(const QJsonArray& providers) {
        daemon.answers["provider.runtime_status"] = {{"ok", true}, {"providers", providers}};
    }

    bool start(const QString& selected, const QJsonObject& provider) {
        daemon.features.append("provider.runtime_status");
        answer(provider);
        const SshTarget target{"devbox", "dev", 2222};
        store = std::make_unique<SshMachineStore>(directory.filePath("machines.json"));
        if (!store->add(target))
            return false;
        auto owned = std::make_unique<FakeLink>(name);
        link = owned.get();
        backend = std::make_unique<SshMachineBackend>(target, store.get(), std::move(owned));
        backend->connectToHost();
        if (!QTest::qWaitFor([this] {
                return backend->connectionState() ==
                       remote::MachineBackend::ConnectionState::Connected;
            }))
            return false;
        server = std::make_unique<CodexAppServer>(backend->daemonClient());
        status = std::make_unique<ProviderRuntimeStatus>(server.get());

        // As MainWindowAgent does.
        auto* const runtime = status.get();
        QObject::connect(runtime, &ProviderRuntimeStatus::changed, &view,
                         &AgentWorkspaceView::setProviderRuntime);
        view.setProviderRuntime(runtime->state());
        view.setTurnGuide([runtime](const QString& id, const QString& code, const QString& message,
                                    const QString& model) {
            return runtime->turnGuide(id, code, message, model);
        });
        QObject::connect(&view, &AgentWorkspaceView::providerRecheckRequested, runtime,
                         [runtime] { runtime->refresh(true); });
        QObject::connect(runtime, &ProviderRuntimeStatus::checked, &view,
                         &AgentWorkspaceView::providerChecked);
        QObject::connect(&view, &AgentWorkspaceView::installCommandTyped, runtime,
                         &ProviderRuntimeStatus::noteTyped);
        QObject::connect(&view, &AgentWorkspaceView::installCheckRequested, runtime,
                         &ProviderRuntimeStatus::checkInstall);
        QObject::connect(&view, &AgentWorkspaceView::installDismissRequested, runtime,
                         &ProviderRuntimeStatus::dismissInstall);

        view.applyTheme(currentThemePalette());
        view.setAgentAvailable(true);
        view.resize(1200, 900);
        view.show();
        if (!QTest::qWaitForWindowExposed(view.quickView()))
            return false;
        root = view.quickView()->rootObject();
        root->setProperty("selectedProvider", selected);
        runtime->refresh();
        return QTest::qWaitFor([runtime] { return runtime->state().contains("providers"); });
    }

    // `turns` turns, each ended by the provider with no sign-in.
    void failTurn(const int turns = 1, const QString& provider = QStringLiteral("claude")) {
        QJsonArray events;
        int cursor = 0;
        for (int turn = 1; turn <= turns; ++turn) {
            const auto event = [&](const char* type, const QJsonObject& payload) {
                events.append(QJsonObject{{"cursor", ++cursor},
                                          {"turn_sequence", turn},
                                          {"event_type", type},
                                          {"payload", payload}});
            };
            event("user.message", {{"text", "Profile it"}});
            event("runtime.error", {{"code", "auth_required"},
                                    {"provider", provider},
                                    {"message", "Not logged in · Please run /login"}});
            event("turn.completed", {{"status", "failed"}});
        }
        view.resetMessages(agent_message::daemonWindowMessages({{"events", events}}), "signed-out");
    }

    QQuickItem* turnCard() const { return shownItem(root, "transcriptProviderSetup"); }
    QQuickItem* composerCard() const { return shownItem(root, "composerProviderSetup"); }
    QObject* guideDialog() const { return root->findChild<QObject*>("providerSetupDialog"); }
    QQuickItem* dialogCard() const {
        return shownItem(guideDialog()->property("contentItem").value<QQuickItem*>(),
                         "agentProviderSetupCard");
    }

    bool hold() {
        daemon.heldOperation = "provider.runtime_status";
        return true;
    }
    bool waitForHeld(const qsizetype count) {
        return QTest::qWaitFor([this, count] { return daemon.held.size() >= count; });
    }
    void answerHeld(const qsizetype index, const QJsonObject& provider) {
        const auto& [socket, request] = daemon.held.at(index);
        QVERIFY(socket);
        FakeDaemon::answer(socket, request, {{"ok", true}, {"providers", QJsonArray{provider}}});
    }
    void timeOut(QQuickItem* card) {
        auto* timer = card->findChild<QObject*>("agentProviderSetupTimeout");
        QVERIFY(timer);
        QVERIFY(QMetaObject::invokeMethod(timer, "triggered"));
    }
    void capture(const QString& step) const {
        const QString directoryName = qEnvironmentVariable("FAIFOCODE_SETUP_CAPTURE_DIR");
        if (directoryName.isEmpty())
            return;
        QTest::qWait(150);
        const bool dark = faifo::Appearance::instance().mode() == faifo::Appearance::Mode::Dark;
        QVERIFY(view.quickView()->grabWindow().save(
            QStringLiteral("%1/recheck-%2-%3.png")
                .arg(directoryName, step, dark ? "dark" : "light")));
    }
};
} // namespace

class ProviderRecheckTest final : public QObject {
    Q_OBJECT

  private slots:
    // T-41: Node.js has no command to type, and Check again still answers.
    void checkAgainAnswersWithoutATypedCommand() {
        const QJsonObject codex{
            {"provider", "codex"},
            {"name", "Codex CLI"},
            {"status", "missing"},
            {"capabilities", QJsonArray{}},
            {"readiness", QJsonObject{{"state", "missing"},
                                      {"node_missing", true},
                                      {"install_command", "npm install -g sent"}}}};
        Window window;
        QVERIFY(window.start("codex", codex));
        window.answerAll({codex, entry("claude", "ready")});
        window.status->refresh();
        const auto card = [&window] { return shownItem(window.root, "agentInstallCard"); };
        QTRY_COMPARE(text(card(), "agentInstallTitle"), QStringLiteral("Install Node.js first"));
        click(card(), "agentInstallCheck");
        QTRY_COMPARE(text(card(), "agentInstallNote"),
                     QStringLiteral("Node.js is still not found."));
    }

    // T-41: after Type in Terminal the app notices the agent by itself, without a restart or
    // a click, and moves to sign in and then to ready.
    void aTypedInstallIsNoticed() {
        const auto codex = [](const char* state, const char* status) {
            return QJsonObject{{"provider", "codex"},
                               {"name", "Codex CLI"},
                               {"status", status},
                               {"capabilities", QJsonArray{}},
                               {"readiness", QJsonObject{{"state", state},
                                                         {"install_command", "npm install -g sent"},
                                                         {"login_command", "codex login"}}}};
        };
        const QJsonObject other = entry("claude", "ready");
        Window window;
        QVERIFY(window.start("codex", codex("missing", "missing")));
        window.answerAll({codex("missing", "missing"), other});
        window.status->refresh();
        const auto card = [&window] { return shownItem(window.root, "agentInstallCard"); };
        const auto heading = [&card] { return text(card(), "agentInstallTitle"); };
        QTRY_COMPARE(heading(), QStringLiteral("Install Codex"));
        QSignalSpy terminal(&window.view, &AgentWorkspaceView::typeInTerminalRequested);
        click(card(), "agentInstallType");
        QCOMPARE(terminal.count(), 1);
        QCOMPARE(terminal.last().first().toString(), QStringLiteral("npm install -g sent"));
        QTRY_COMPARE(heading(), QStringLiteral("Now press Return in the Terminal"));

        window.answerAll({codex("signed_out", "supported"), other});
        QTRY_COMPARE_WITH_TIMEOUT(heading(), QStringLiteral("Codex is installed. Sign in next"),
                                  15000);
        click(card(), "agentInstallType");
        QCOMPARE(terminal.last().first().toString(), QStringLiteral("codex login"));

        window.answerAll({codex("ready", "supported"), other});
        QTRY_COMPARE_WITH_TIMEOUT(heading(), QStringLiteral("Codex is ready"), 15000);
        click(card(), "agentInstallHide");
        QTRY_VERIFY(!card());
    }

    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        // Cursor is retired; its fixtures drive the recheck code that stays.
        faifocode::retired_providers::list().clear();
    }

    // The reported bug: the daemon answers exactly what it said before, so the published state
    // does not change, and the button stayed at Checking.
    void anUnchangedStateStillEndsTheCheck() {
        Window window;
        QVERIFY(window.start("claude", entry("claude", "unknown")));
        window.failTurn();
        QTRY_VERIFY(window.turnCard());
        QCOMPARE(text(window.turnCard(), title), QStringLiteral("Claude needs a sign-in"));
        QSignalSpy changes(window.status.get(), &ProviderRuntimeStatus::changed);

        click(window.turnCard(), primary);
        QTRY_COMPARE(text(window.turnCard(), title), QStringLiteral("Ready to try again"));
        QCOMPARE(changes.count(), 0);
        QCOMPARE(window.daemon.payloads.last().value("recheck").toBool(), true);
        QCOMPARE(text(window.turnCard(), primary), QStringLiteral("Retry"));
        QCOMPARE(window.sent.count(), 0);
    }

    void theSameProblemIsSaidAgain() {
        Window window;
        QVERIFY(window.start("cursor", entry("cursor", "missing")));
        QTRY_VERIFY(window.composerCard());
        for (int attempt = 0; attempt < 2; ++attempt) {
            QVERIFY(window.hold());
            click(window.composerCard(), primary);
            QCOMPARE(text(window.composerCard(), primary), QStringLiteral("Checking…"));
            QVERIFY(!shownItem(window.composerCard(), still));
            QVERIFY(window.waitForHeld(1));
            window.daemon.release();
            window.daemon.held.clear();
            QTRY_VERIFY(text(window.composerCard(), still).startsWith("Still not found."));
            QCOMPARE(text(window.composerCard(), primary), QStringLiteral("Check again"));
            QVERIFY(enabled(window.composerCard(), primary));
        }
    }

    void signInThenRetry_data() {
        QTest::addColumn<bool>("dark");
        QTest::newRow("light") << false;
        QTest::newRow("dark") << true;
    }

    // Both cards show after a Claude turn fails signed out; a check from the composer's also
    // reaches the turn's, which sends the old message only when asked.
    void signInThenRetry() {
        QFETCH(bool, dark);
        auto& appearance = faifo::Appearance::instance();
        const auto mode = appearance.mode();
        const auto restore = qScopeGuard([&] { appearance.setMode(mode); });
        appearance.setMode(dark ? faifo::Appearance::Mode::Dark : faifo::Appearance::Mode::Light);

        Window window;
        QVERIFY(window.start("claude", entry("claude", "signed_out")));
        window.failTurn();
        QTRY_VERIFY(window.turnCard());
        QTRY_VERIFY(window.composerCard());
        window.capture("before");

        window.answer(entry("claude", "unknown"));
        click(window.composerCard(), primary);
        QTRY_VERIFY(!window.composerCard());
        QTRY_COMPARE(text(window.turnCard(), title), QStringLiteral("Ready to try again"));
        QCOMPARE(text(window.turnCard(), reason),
                 QStringLiteral("Checked: no sign-in problem is reported now. Claude confirms "
                                "the sign-in only when it runs a turn."));
        QVERIFY(!shownItem(window.turnCard(), "agentProviderSetupError"));
        QVERIFY(!shownItem(window.turnCard(), "agentProviderSetupSecondary"));
        auto* toast = window.root->findChild<QObject*>("workspaceToast");
        QVERIFY(toast);
        QCOMPARE(toast->property("text").toString(),
                 QStringLiteral("Checked. Claude confirms the sign-in when it runs your next "
                                "message."));
        window.capture("after");
        QCOMPARE(window.sent.count(), 0);

        click(window.turnCard(), primary);
        QTRY_COMPARE(window.sent.count(), 1);
        QCOMPARE(window.sent.first().first().toString(), QStringLiteral("Profile it"));

        // Still signed out: the new turn ends with its own guide.
        window.answer(entry("claude", "signed_out"));
        window.status->refresh();
        window.failTurn(2);
        QTRY_VERIFY(window.composerCard());
        QTRY_VERIFY(window.turnCard());
        QTRY_COMPARE(text(window.turnCard(), title), QStringLiteral("Claude needs a sign-in"));
        QCOMPARE(text(window.turnCard(), primary), QStringLiteral("Check again"));
        QCOMPARE(window.sent.count(), 1);
    }

    void aTurnThatCannotBeResentSaysWhereToSendIt() {
        Window window;
        QVERIFY(window.start("claude", entry("claude", "unknown")));
        window.failTurn();
        QTRY_VERIFY(window.turnCard());
        QFile file(window.directory.filePath("notes.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("notes");
        file.close();
        window.view.addAttachments({file.fileName()});

        click(window.turnCard(), primary);
        QTRY_COMPARE(text(window.turnCard(), title), QStringLiteral("Ready to try again"));
        QVERIFY(
            text(window.turnCard(), reason).endsWith("Send your message again from the composer."));
        QVERIFY(!shownItem(window.turnCard(), primary));
    }

    void aFailedCheckSaysSoAndCanBeRepeated() {
        Window window;
        QVERIFY(window.start("claude", entry("claude", "unknown")));
        window.failTurn();
        QTRY_VERIFY(window.turnCard());

        window.daemon.answers["provider.runtime_status"] = {
            {"ok", false}, {"error_code", "internal"}, {"error_message", "token=abc123"}};
        click(window.turnCard(), primary);
        QTRY_COMPARE(text(window.turnCard(), failure),
                     QStringLiteral("Couldn't check: FaifoEngine couldn't complete the check."));
        QCOMPARE(text(window.turnCard(), primary), QStringLiteral("Check again"));
        QVERIFY(enabled(window.turnCard(), primary));
        window.capture("failed");

        window.answer(entry("claude", "unknown"));
        click(window.turnCard(), primary);
        QTRY_COMPARE(text(window.turnCard(), title), QStringLiteral("Ready to try again"));
        QVERIFY(!shownItem(window.turnCard(), failure));
    }

    void aLostConnectionEndsTheCheck() {
        Window window;
        QVERIFY(window.start("claude", entry("claude", "unknown")));
        window.failTurn();
        QTRY_VERIFY(window.turnCard());

        window.link->autoConnect = false;
        QVERIFY(window.hold());
        click(window.turnCard(), primary);
        QVERIFY(window.waitForHeld(1));
        window.link->dropConnection();
        QTRY_COMPARE(text(window.turnCard(), failure),
                     QStringLiteral("Couldn't check: FaifoEngine disconnected."));
        QVERIFY(enabled(window.turnCard(), primary));
    }

    void aLateAnswerStillCounts() {
        Window window;
        QVERIFY(window.start("claude", entry("claude", "unknown")));
        window.failTurn();
        QTRY_VERIFY(window.turnCard());

        QVERIFY(window.hold());
        click(window.turnCard(), primary);
        QVERIFY(window.waitForHeld(1));
        window.timeOut(window.turnCard());
        QCOMPARE(text(window.turnCard(), failure),
                 QStringLiteral("Couldn't check yet: FaifoEngine hasn't answered."));
        QVERIFY(enabled(window.turnCard(), primary));
        window.daemon.release();
        QTRY_COMPARE(text(window.turnCard(), title), QStringLiteral("Ready to try again"));
    }

    // A check can find another problem than the one the turn reported: the card follows it,
    // so it never asks for the steps of a problem that is gone.
    void anotherProblemShowsItsOwnSteps_data() {
        QTest::addColumn<QString>("provider");
        QTest::addColumn<QString>("state");
        QTest::addColumn<QString>("newTitle");
        QTest::addColumn<QString>("firstStep");
        QTest::addColumn<QString>("button");
        QTest::newRow("cli missing") << "cursor" << "missing" << "Cursor CLI isn't installed"
                                     << "Install the Cursor CLI in a terminal." << "Check again";
        QTest::newRow("runtime missing")
            << "claude" << "runtime_missing" << "FaifoCode can't find its Claude runtime"
            << "Install the latest FaifoCode over this copy from Settings › Updates, or "
               "download it again."
            << "Check for updates";
    }

    void anotherProblemShowsItsOwnSteps() {
        QFETCH(QString, provider);
        QFETCH(QString, state);
        QFETCH(QString, newTitle);
        QFETCH(QString, firstStep);
        QFETCH(QString, button);
        const QByteArray id = provider.toLatin1();
        Window window;
        QVERIFY(window.start(provider, entry(id, "unknown")));
        window.failTurn(1, provider);
        QTRY_VERIFY(window.turnCard());
        const QString oldTitle = text(window.turnCard(), title);
        const QString oldStep = text(window.turnCard(), "agentProviderSetupStep");
        QVERIFY(oldStep != firstStep);

        window.answer(entry(id, state.toLatin1()));
        click(window.turnCard(), primary);
        QTRY_COMPARE(text(window.turnCard(), title), newTitle);
        QCOMPARE(text(window.turnCard(), "agentProviderSetupStep"), firstStep);
        QCOMPARE(text(window.turnCard(), primary), button);
        const QString next = button == "Check again" ? ", then check again." : ".";
        QCOMPARE(text(window.turnCard(), still),
                 "Checked just now. This turn ended with: " + oldTitle +
                     ". Follow the steps above for what is reported now" + next);
        window.capture("changed-" + provider);

        // A later check that waits or fails keeps the answer the card already had.
        if (button == "Check again") {
            QVERIFY(window.hold());
            click(window.turnCard(), primary);
            QCOMPARE(text(window.turnCard(), "agentProviderSetupStep"), firstStep);
            window.timeOut(window.turnCard());
            QCOMPARE(text(window.turnCard(), "agentProviderSetupStep"), firstStep);
            window.daemon.heldOperation.clear();
        }
        window.answer(entry(id, "unknown"));
        window.status->refresh(true);
        QTRY_COMPARE(text(window.turnCard(), title), QStringLiteral("Ready to try again"));
    }

    // The dialog and the composer keep one card while the agent changes under it: neither the
    // failure nor the wait of one agent's check belongs to the next.
    void anotherAgentStartsFresh_data() {
        QTest::addColumn<bool>("dialog");
        QTest::addColumn<bool>("waiting");
        QTest::newRow("dialog after a failure") << true << false;
        QTest::newRow("dialog while checking") << true << true;
        QTest::newRow("composer after a failure") << false << false;
        QTest::newRow("composer while checking") << false << true;
    }

    void anotherAgentStartsFresh() {
        QFETCH(bool, dialog);
        QFETCH(bool, waiting);
        Window window;
        QVERIFY(window.start("cursor", entry("cursor", "missing")));
        window.answerAll({entry("cursor", "missing"), entry("codex", "missing")});
        window.status->refresh();
        QTRY_VERIFY(window.status->hasSetup("codex"));
        const auto show = [&](const char* provider) {
            if (dialog) {
                window.guideDialog()->setProperty("provider", provider);
                QVERIFY(QMetaObject::invokeMethod(window.guideDialog(), "open"));
            } else {
                window.root->setProperty("selectedProvider", provider);
            }
        };
        const auto card = [&] { return dialog ? window.dialogCard() : window.composerCard(); };
        show("cursor");
        QTRY_VERIFY(card());

        if (waiting) {
            QVERIFY(window.hold());
            click(card(), primary);
            QCOMPARE(text(card(), primary), QStringLiteral("Checking…"));
        } else {
            window.daemon.answers["provider.runtime_status"] = {
                {"ok", false}, {"error_code", "internal"}, {"error_message", "no"}};
            click(card(), primary);
            QTRY_VERIFY(!text(card(), failure).isEmpty());
        }

        show("codex");
        QTRY_VERIFY(card());
        QCOMPARE(text(card(), primary), QStringLiteral("Check again"));
        QVERIFY(enabled(card(), primary));
        QVERIFY(!shownItem(card(), failure));
        QVERIFY(!shownItem(card(), still));
        auto* timer = card()->findChild<QObject*>("agentProviderSetupTimeout");
        QVERIFY(timer);
        QVERIFY(!timer->property("running").toBool());
    }

    // The newest request answers for the check, whether it is a second click or the refresh an
    // activated app makes; what an older one says afterwards is dropped.
    void theNewestRequestAnswersTheCheck_data() {
        QTest::addColumn<bool>("secondClick");
        QTest::newRow("background refresh") << false;
        QTest::newRow("second click") << true;
    }

    void theNewestRequestAnswersTheCheck() {
        QFETCH(bool, secondClick);
        Window window;
        QVERIFY(window.start("claude", entry("claude", "unknown")));
        window.failTurn();
        QTRY_VERIFY(window.turnCard());

        QVERIFY(window.hold());
        click(window.turnCard(), primary);
        QVERIFY(window.waitForHeld(1));
        if (secondClick) {
            window.timeOut(window.turnCard());
            click(window.turnCard(), primary);
        } else {
            window.status->refresh();
        }
        QVERIFY(window.waitForHeld(2));
        QCOMPARE(text(window.turnCard(), primary), QStringLiteral("Checking…"));
        window.answerHeld(1, entry("claude", "unknown"));
        QTRY_COMPARE(text(window.turnCard(), title), QStringLiteral("Ready to try again"));
        window.answerHeld(0, entry("claude", "signed_out"));
        QTest::qWait(100);
        QCOMPARE(text(window.turnCard(), title), QStringLiteral("Ready to try again"));
        QVERIFY(!window.status->hasSetup("claude"));
    }
};

QTEST_MAIN(ProviderRecheckTest)

#include "ProviderRecheckTest.moc"
