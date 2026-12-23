#include "FaifoCommandPalette.h"
#include "SidebarDestinations.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/CodexAppServer.h"
#include "app/MainWindow.h"
#include "app/SpotlightDialog.h"
#include "terminal/TerminalCommandMenu.h"
#include "terminal/TerminalPanel.h"
#include "terminal/TerminalSession.h"
#include "terminal/TerminalView.h"
#include "ui/Theme.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QLineEdit>
#include <QMenu>
#include <QQuickItem>
#include <QQuickView>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

using namespace faifocode;

// Send to Agent… in the window (#606): the menu, the list and the composer. Nothing here starts a
// provider.
class TerminalSendTest final : public QObject {
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> folder_;
    std::unique_ptr<ThemeManager> theme_;
    std::unique_ptr<MainWindow> window_;
    QString first_;
    QString second_;

    void discover(const QString& id, const QString& path, const QString& number,
                  const QString& title) {
        emit window_->findChild<CodexAppServer*>()->daemonSessionDiscovered(
            {{"session_id", id},
             {"session_generation", 1},
             {"conversation_path", path},
             {"worktree_path", path},
             {"number", number},
             {"title", title},
             {"state", "idle"}});
    }
    [[nodiscard]] AgentWorkspaceView* view() const {
        return window_->findChild<AgentWorkspaceView*>();
    }
    [[nodiscard]] SpotlightDialog* picker() const {
        return window_->findChild<SpotlightDialog*>(QStringLiteral("sendToAgentPicker"));
    }
    // A finished command in the terminal beside the conversation, and its menu item.
    void send() {
        auto* terminal = window_->findChild<TerminalPanel*>();
        QVERIFY(terminal);
        auto* session = terminal->findChild<TerminalSession*>();
        auto* pane = terminal->findChild<TerminalView*>();
        QVERIFY(session && pane);
        session->feedOutput("\x1b]133;A\x07$ \x1b]133;B\x07make\r\n\x1b]133;C;cmdline_url=make\x07"
                            "broken\r\n\x1b]133;D;2\x07\x1b]133;A\x07$ \x1b]133;B\x07");
        QMenu menu;
        addTerminalCommandActions(&menu, *pane, session->commands().constLast());
        QCOMPARE(menu.actions().constLast()->text(), QStringLiteral("Send to Agent…"));
        menu.actions().constLast()->trigger();
        QVERIFY(picker());
    }
    void openTerminal() {
        emit view() -> terminalRequested();
        auto* terminal = window_->findChild<TerminalPanel*>();
        QVERIFY(terminal);
        // Only what the test feeds is on the screen.
        for (auto* session : terminal->findChildren<TerminalSession*>())
            session->stop();
    }

  private slots:
    void init() {
        QStandardPaths::setTestModeEnabled(true);
        folder_ = std::make_unique<QTemporaryDir>();
        const QString root = QFileInfo(folder_->path()).canonicalFilePath();
        first_ = root + QStringLiteral("/first");
        second_ = root + QStringLiteral("/second");
        QVERIFY(QDir().mkpath(first_) && QDir().mkpath(second_));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                           root + QStringLiteral("/settings"));
        QSettings().clear();
        theme_ = std::make_unique<ThemeManager>(*qApp);
        window_ = std::make_unique<MainWindow>(*theme_);
        window_->openFolder(first_);
        window_->resize(1280, 840);
        window_->show();
        QVERIFY(sidebar_destinations::openAgentWorkspace(*window_));
    }
    void cleanup() {
        window_.reset();
        theme_.reset();
        folder_.reset();
    }

    void attachesToTheChosenConversationAndSendsNothing() {
        discover("one", first_, "4821", "Fix the filter");
        discover("two", second_, "5302", "Write the docs");
        openTerminal();
        if (QTest::currentTestFailed())
            return;
        QSignalSpy submitted(view(), &AgentWorkspaceView::configuredPromptSubmitted);
        QSignalSpy steered(view(), &AgentWorkspaceView::steeringPromptSubmitted);
        send();
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(view()->attachments().size(), 0);
        picker()->setQuery(QStringLiteral("5302"));
        emit picker() -> entryActivated(QStringLiteral("5302"));
        auto* manager = window_->findChild<AgentSessionManager*>();
        QTRY_COMPARE(view()->activePath(), second_);
        QTRY_COMPARE(view()->attachments().size(), 1);
        const QVariantMap attached = view()->attachments().constFirst().toMap();
        QCOMPARE(attached.value(QStringLiteral("title")).toString(), QStringLiteral("make"));
        QVERIFY(view()
                    ->terminalAttachmentText(attached.value(QStringLiteral("path")).toString())
                    .contains(QStringLiteral("| broken")));
        QTest::qWait(100);
        QCOMPARE(submitted.size(), 0);
        QCOMPARE(steered.size(), 0);
        QVERIFY(!manager->isRunning(second_));

        // The user can read all of it first.
        auto* quick = view()->findChild<QQuickView*>();
        if (quick == nullptr)
            for (QWindow* window : QGuiApplication::allWindows())
                if (auto* found = qobject_cast<QQuickView*>(window);
                    found && found->rootObject() &&
                    found->rootObject()->findChild<QObject*>("terminalAttachmentPreview"))
                    quick = found;
        QVERIFY(quick);
        auto* preview = quick->rootObject()->findChild<QObject*>("terminalAttachmentPreview");
        QVERIFY(preview);
        QVERIFY(QMetaObject::invokeMethod(preview, "show",
                                          Q_ARG(QVariant, attached.value(QStringLiteral("path")))));
        QTRY_VERIFY(preview->property("opened").toBool());
        QVERIFY(preview->property("shownText").toString().contains(QStringLiteral("| broken")));
    }

    void aDeletedConversationLosesItsText() {
        discover("one", first_, "4821", "Fix the filter");
        discover("two", second_, "5302", "Write the docs");
        openTerminal();
        send();
        if (QTest::currentTestFailed())
            return;
        emit picker() -> entryActivated(QStringLiteral("5302"));
        QTRY_COMPARE(view()->attachments().size(), 1);
        const QString file =
            view()->attachments().constFirst().toMap().value(QStringLiteral("path")).toString();
        QVERIFY(QFileInfo::exists(file));
        emit window_->findChild<CodexAppServer*>()->daemonSessionDeleted(QStringLiteral("two"), 1);
        QTRY_VERIFY(!QFileInfo::exists(file));
        QCOMPARE(view()->attachments().size(), 0);
    }

    void aConversationThatClosedGetsNothing() {
        discover("one", first_, "4821", "Fix the filter");
        openTerminal();
        send();
        if (QTest::currentTestFailed())
            return;
        emit picker() -> entryActivated(QStringLiteral("9999"));
        QVERIFY(window_->statusBar()->currentMessage().contains(QStringLiteral("9999")));
        QCOMPARE(view()->attachments().size(), 0);
    }

    void saysWhenThereIsNoConversation() {
        openTerminal();
        send();
        if (QTest::currentTestFailed())
            return;
        const bool restoring = window_->findChild<AgentSessionManager*>()->isRestoring();
        QCOMPARE(picker()->emptyTitle(), restoring ? QStringLiteral("Loading conversations…")
                                                   : QStringLiteral("No conversations yet"));
        // One that arrives while the list is empty appears in it.
        discover("one", first_, "4821", "Fix the filter");
        QTRY_COMPARE(picker()->emptyTitle(), QStringLiteral("No matching conversations"));
        QCOMPARE(picker()->commandPalette()->groups().size(), 1);
        QCOMPARE(picker()->commandPalette()->groups().constFirst().items.size(), 1);
    }

    void bothTerminalsOfferBoth() {
        openTerminal();
        QVERIFY(sidebar_destinations::openExplorer(*window_));
        QAction* toggle = nullptr;
        for (auto* action : window_->findChildren<QAction*>())
            if (action->isCheckable() && action->text().contains(QStringLiteral("Terminal")))
                toggle = action;
        QVERIFY(toggle);
        toggle->setChecked(true);
        QCOMPARE(window_->findChildren<TerminalPanel*>().size(), 2);
        for (auto* terminal : window_->findChildren<TerminalPanel*>()) {
            auto* pane = terminal->findChild<TerminalView*>();
            QCOMPARE(pane->commandActions().size(), 1);
            QCOMPARE(pane->selectionActions().size(), 1);
            QCOMPARE(pane->selectionActions().constFirst().text,
                     QStringLiteral("Send Selection to Agent…"));
        }
    }
};

QTEST_MAIN(TerminalSendTest)
#include "TerminalSendTest.moc"
