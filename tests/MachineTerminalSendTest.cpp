#include "FaifoCommandPalette.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/CodexAppServer.h"
#include "app/MainWindow.h"
#include "app/SpotlightDialog.h"
#include "daemon/FakeSshLink.h"
#include "ssh/SshMachineBackend.h"
#include "ssh/SshMachineStore.h"
#include "terminal/TerminalCommandMenu.h"
#include "terminal/TerminalPanel.h"
#include "terminal/TerminalSession.h"
#include "terminal/TerminalView.h"
#include "ui/Theme.h"

#include <QDir>
#include <QFile>
#include <QMenu>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

using namespace faifocode;
using namespace faifocode::remote::ssh::testing;
using ConnectionState = faifocode::remote::MachineBackend::ConnectionState;

namespace {

constexpr auto app = "/home/dev/app";

QJsonObject conversation(const char* id, const char* number, const char* title) {
    return {{"session_id", id},     {"worktree_path", app},  {"conversation_path", app},
            {"number", number},     {"title", title},        {"session_generation", 1},
            {"state", "completed"}, {"last_event_cursor", 1}};
}

QJsonObject listing(const QJsonArray& conversations) {
    return {{"ok", true}, {"transcript_window_version", 1}, {"sessions", conversations}};
}

} // namespace

// Send to Agent… in the window of a Linux machine whose connection comes and goes (ADR 0144). The
// machine's daemon is a stand-in and nothing here starts a provider.
class MachineTerminalSendTest final : public QObject {
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> folder_;
    std::unique_ptr<ThemeManager> theme_;
    std::unique_ptr<FakeDaemon> daemon_;
    std::unique_ptr<remote::ssh::SshMachineStore> store_;
    std::unique_ptr<remote::ssh::SshMachineBackend> backend_;
    std::unique_ptr<MainWindow> thisMac_;
    std::unique_ptr<MainWindow> window_;
    FakeLink* link_{nullptr};
    QPointer<TerminalPanel> terminal_;

    [[nodiscard]] AgentWorkspaceView* view() const {
        return window_->findChild<AgentWorkspaceView*>("agentWorkspaceView");
    }
    [[nodiscard]] AgentSessionManager* manager() const {
        return window_->findChild<AgentSessionManager*>();
    }
    [[nodiscard]] SpotlightDialog* picker() const {
        return window_->findChild<SpotlightDialog*>("sendToAgentPicker");
    }
    [[nodiscard]] QStringList offered() const {
        QStringList ids;
        for (const auto& group : picker()->commandPalette()->groups())
            for (const auto& item : group.items)
                ids.append(item.id);
        ids.sort();
        return ids;
    }

    void openWindow() {
        window_ = std::make_unique<MainWindow>(
            *theme_, WindowMachine{"fp-devbox", "devbox", backend_->daemonClient()});
        window_->resize(1280, 840);
        window_->show();
        window_->openFolder(app);
        QVERIFY(view());
        emit view() -> terminalRequested();
        QTRY_VERIFY(terminal_ = window_->findChild<TerminalPanel*>());
        QTRY_COMPARE(daemon_->requests.count("pty.open"), 1);
        auto* session = terminal_->findChild<TerminalSession*>();
        QVERIFY(session);
        QTRY_VERIFY(session->isRunning());
        session->feedOutput("\x1b]133;A\x07$ \x1b]133;B\x07make\r\n\x1b]133;C;cmdline_url=make\x07"
                            "broken\r\n\x1b]133;D;2\x07\x1b]133;A\x07$ \x1b]133;B\x07");
        QCOMPARE(session->commands().size(), 1);
    }
    // The connection is lost and does not come back until restore().
    void drop() {
        link_->autoConnect = false;
        link_->dropConnection();
        QTRY_VERIFY(!backend_->daemonClient()->isReady());
        QCOMPARE(backend_->connectionState(), ConnectionState::Reconnecting);
    }
    void restore() {
        link_->autoConnect = true;
        link_->open();
        QTRY_VERIFY(backend_->daemonClient()->isReady());
    }
    void sendCommand() {
        auto* pane = terminal_->findChild<TerminalView*>();
        QMenu menu;
        addTerminalCommandActions(&menu, *pane,
                                  terminal_->findChild<TerminalSession*>()->commands().constLast());
        QCOMPARE(menu.actions().constLast()->text(), QStringLiteral("Send to Agent…"));
        menu.actions().constLast()->trigger();
        QVERIFY(picker());
    }
    void sendSelection() {
        const auto actions = terminal_->findChild<TerminalView*>()->selectionActions();
        QCOMPARE(actions.size(), 1);
        QCOMPARE(actions.constFirst().text, QStringLiteral("Send Selection to Agent…"));
        auto* pane = terminal_->findChild<TerminalView*>();
        pane->selectCommandOutput(
            terminal_->findChild<TerminalSession*>()->commands().constLast().id);
        pane->runSelectionAction(actions.constFirst());
        QVERIFY(picker());
    }
    void send(const bool selection) { selection ? sendSelection() : sendCommand(); }
    static void bothItems() {
        QTest::addColumn<bool>("selection");
        QTest::newRow("Send to Agent") << false;
        QTest::newRow("Send Selection to Agent") << true;
    }

  private slots:
    void init() {
        QStandardPaths::setTestModeEnabled(true);
        folder_ = std::make_unique<QTemporaryDir>();
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                           folder_->filePath("settings"));
        QSettings().clear();
        qputenv("FAIFOCODE_CONVERSATION_WORKTREES", folder_->filePath("worktrees.sqlite").toUtf8());
        // Never the engine this computer may be running.
        qputenv("FAIFOCODE_DAEMON_SOCKET", folder_->filePath("no-daemon").toUtf8());
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
        theme_ = std::make_unique<ThemeManager>(*qApp);

        const auto name = QStringLiteral("faifocode-machine-send-%1").arg(qApp->applicationPid());
        daemon_ = std::make_unique<FakeDaemon>(name);
        daemon_->features += {"pty/1", "pty.close_checked/1"};
        daemon_->answers["pty.open"] = {
            {"ok", true},  {"terminal_id", "t1"}, {"attachment_id", "a"}, {"input_offset", 0},
            {"offset", 0}, {"live_offset", 0},    {"shell", "/bin/bash"}};
        daemon_->answers["pty.attach"] = daemon_->answers["pty.open"];
        daemon_->answers["session.list"] = listing({conversation("one", "4821", "Fix the filter"),
                                                    conversation("two", "5302", "Write the docs")});
        daemon_->answers["session.transcript_window"] = {{"ok", false},
                                                         {"error_message", "The disk is busy."}};
        const remote::ssh::SshTarget target{"devbox", "dev", 2222};
        store_ = std::make_unique<remote::ssh::SshMachineStore>(folder_->filePath("machines.json"));
        QVERIFY(store_->add(target));
        auto link = std::make_unique<FakeLink>(name);
        link_ = link.get();
        backend_ =
            std::make_unique<remote::ssh::SshMachineBackend>(target, store_.get(), std::move(link));
        backend_->connectToHost();
        QTRY_COMPARE(backend_->connectionState(), ConnectionState::Connected);
    }
    void cleanup() {
        window_.reset();
        thisMac_.reset();
        backend_.reset();
        store_.reset();
        daemon_.reset();
        theme_.reset();
        folder_.reset();
    }

    void offersOnlyTheMachinesConversations_data() { bothItems(); }
    void offersOnlyTheMachinesConversations() {
        QFETCH(const bool, selection);
        // This Mac has a conversation of its own, open in another window.
        const QString local = folder_->filePath("local");
        QVERIFY(QDir().mkpath(local));
        thisMac_ = std::make_unique<MainWindow>(*theme_);
        thisMac_->openFolder(local);
        thisMac_->show();
        QTRY_VERIFY(thisMac_->findChild<CodexAppServer*>());
        emit thisMac_->findChild<CodexAppServer*>()->daemonSessionDiscovered(
            {{"session_id", "mac"},
             {"session_generation", 1},
             {"conversation_path", local},
             {"worktree_path", local},
             {"number", "1111"},
             {"title", "On this Mac"},
             {"state", "idle"}});
        QTRY_COMPARE(thisMac_->findChild<AgentSessionManager*>()->numberedConversations().size(),
                     1);

        openWindow();
        if (QTest::currentTestFailed())
            return;
        QTRY_COMPARE(manager()->numberedConversations().size(), 2);
        drop();
        send(selection);
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(offered(), (QStringList{"4821", "5302"}));
    }

    void anEmptyListSaysThatTheMachineIsNotConnected_data() { bothItems(); }
    void anEmptyListSaysThatTheMachineIsNotConnected() {
        QFETCH(const bool, selection);
        // The machine never gets to name its conversations before the connection is lost.
        daemon_->heldOperation = QStringLiteral("session.list");
        openWindow();
        if (QTest::currentTestFailed())
            return;
        send(selection);
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(picker()->emptyTitle(), QStringLiteral("Loading conversations…"));
        drop();
        QTRY_COMPARE(picker()->emptyTitle(), QStringLiteral("devbox is not connected."));
        QVERIFY(offered().isEmpty());

        // The same list, still open, fills once the machine is back.
        daemon_->held.clear();
        restore();
        QTRY_COMPARE(picker()->emptyTitle(), QStringLiteral("Loading conversations…"));
        QTRY_VERIFY(!daemon_->held.isEmpty());
        daemon_->release();
        QTRY_COMPARE(offered(), (QStringList{"4821", "5302"}));
    }

    void aListOpenedWithoutAConnectionSaysSo() {
        daemon_->answers["session.list"] = listing({});
        openWindow();
        if (QTest::currentTestFailed())
            return;
        drop();
        send(false);
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(picker()->emptyTitle(), QStringLiteral("devbox is not connected."));
        restore();
        QTRY_COMPARE(picker()->emptyTitle(), QStringLiteral("No conversations yet"));
    }

    // Chosen after the connection was lost, or before: the text stays in the message either way.
    // The conversation is read-only while the machine is away (AS-014), so the user sends it
    // once the machine is back.
    void theTextOutlivesALostConnection_data() {
        QTest::addColumn<bool>("selection");
        QTest::addColumn<bool>("chosenFirst");
        QTest::newRow("command, lost before choosing") << false << false;
        QTest::newRow("command, lost after choosing") << false << true;
        QTest::newRow("selection, lost before choosing") << true << false;
        QTest::newRow("selection, lost after choosing") << true << true;
    }
    void theTextOutlivesALostConnection() {
        QFETCH(const bool, selection);
        QFETCH(const bool, chosenFirst);
        openWindow();
        if (QTest::currentTestFailed())
            return;
        QTRY_COMPARE(manager()->numberedConversations().size(), 2);
        send(selection);
        if (QTest::currentTestFailed())
            return;
        if (!chosenFirst)
            drop();
        emit picker() -> entryActivated(QStringLiteral("5302"));
        QTRY_COMPARE(view()->attachments().size(), 1);
        if (chosenFirst)
            drop();
        else
            QCOMPARE(window_->statusBar()->currentMessage(),
                     QStringLiteral("devbox is not connected. The text is in the message to "
                                    "@agent/5302, not sent."));
        QCOMPARE(view()->attachments().size(), 1);
        const QString file =
            view()->attachments().constFirst().toMap().value(QStringLiteral("path")).toString();
        const QString text = view()->terminalAttachmentText(file);
        QVERIFY(text.contains(QStringLiteral("| broken")));
        QVERIFY(text.section(QLatin1Char('\n'), 0, 0)
                    .endsWith(QStringLiteral("a terminal on the machine \"devbox\".")));

        QVERIFY(!view()->agentAvailable());
        QVERIFY(view()->composerHint().contains(QStringLiteral("not connected")));
        view()->submitConfiguredPrompt(QStringLiteral("Why?"), {});
        QCOMPARE(view()->attachments().size(), 1);
        QCOMPARE(view()->attachments().constFirst().toMap().value(QStringLiteral("path")), file);
        QVERIFY(QFile::exists(file));
        QVERIFY(!manager()->isRunning(QString::fromLatin1(app)));
        // It is not sent by itself once the machine is back, only when the user sends it.
        restore();
        QTRY_VERIFY(view()->agentAvailable());
        QTest::qWait(100);
        QCOMPARE(daemon_->requests.count("session.start_turn"), 0);
        view()->submitConfiguredPrompt(QStringLiteral("Why?"), {});
        QTRY_COMPARE(daemon_->requests.count("session.start_turn"), 1);
    }
};

QTEST_MAIN(MachineTerminalSendTest)
#include "MachineTerminalSendTest.moc"
