// Split panes in FaifoTerm's window: the menus act on the focused pane, and tabs follow it.
#include "terminal/TerminalProfileStore.h"
#include "terminal/TerminalSession.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"
#include "terminal_app/TerminalWindow.h"
#include "terminal_app/panes/TerminalPaneArea.h"

#include "FaifoButton.h"
#include "FaifoProfile.h"
#include "FaifoStyle.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QLineEdit>
#include <QPointer>
#include <QSettings>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QtTest>

namespace faifocode {
namespace {

void trigger(const QWidget& window, const QString& text) {
    for (QAction* action : window.findChildren<QAction*>()) {
        if (action->text() == text) {
            action->trigger();
            return;
        }
    }
    QFAIL(qPrintable(QStringLiteral("No menu entry %1").arg(text)));
}

QKeySequence shortcut(const QWidget& window, const QString& text) {
    for (const QAction* action : window.findChildren<QAction*>())
        if (action->text() == text)
            return action->shortcut();
    return {};
}

TerminalSession* sessionOf(const TerminalTab* pane) { return pane->findChild<TerminalSession*>(); }

bool show(TerminalWindow& window) {
    window.show();
    window.activateWindow();
    return QTest::qWaitForWindowActive(&window) &&
           QTest::qWaitFor([&window] { return window.currentTab()->isRunning(); });
}

// The pane split from the focused one, running and focused.
TerminalTab* split(TerminalWindow& window, const QString& entry) {
    trigger(window, entry);
    TerminalTab* pane = window.currentTab();
    const bool ready =
        QTest::qWaitFor([pane] { return pane->isRunning() && pane->view()->hasFocus(); });
    return ready ? pane : nullptr;
}

} // namespace

class TerminalPaneWindowTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QVERIFY(folder_.isValid());
        QCoreApplication::setOrganizationName(QStringLiteral("FaifoTermAppTest"));
        QCoreApplication::setApplicationName(QStringLiteral("TerminalPaneWindowTest"));
        QSettings().clear();
        faifo::Profile::setCurrent(faifo::Profile::ketPlus());
        faifo::Style::install(*qApp);
    }

    void cleanup() {
        QSettings().clear();
        TerminalProfileStore::shared().reload();
    }

    void splittingKeepsTheFolderAndTheProfile() {
        auto& store = TerminalProfileStore::shared();
        const QString server = store.add();
        TerminalWindow window(folder_.path(), {}, server);
        QVERIFY(show(window));
        const auto* tabs = window.findChild<QTabWidget*>();
        TerminalTab* first = window.currentTab();
        TerminalTab* right = split(window, QStringLiteral("Split Right"));
        QVERIFY(right != nullptr && right != first);
        TerminalTab* below = split(window, QStringLiteral("Split Down"));
        QVERIFY(below != nullptr);
        QCOMPARE(tabs->count(), 1);
        QCOMPARE(window.currentPanes()->panes(), (QList<TerminalTab*>{first, right, below}));
        for (const TerminalTab* pane : {right, below}) {
            QCOMPARE(pane->workingDirectory(), first->workingDirectory());
            QCOMPARE(pane->profileId(), server);
            QVERIFY(sessionOf(pane) != sessionOf(first));
        }

        // A pane can change its profile alone, and hands the new one on.
        window.setTabProfile(below, store.profiles().constFirst().id);
        QCOMPARE(right->profileId(), server);
        QCOMPARE(split(window, QStringLiteral("Split Right"))->profileId(), below->profileId());
    }

    void menusActOnTheFocusedPane() {
        TerminalWindow window(folder_.path());
        QVERIFY(show(window));
        TerminalTab* left = window.currentTab();
        TerminalTab* right = split(window, QStringLiteral("Split Right"));
        QVERIFY(right != nullptr);
        QSignalSpy changed(&window, &TerminalWindow::currentTabChanged);
        trigger(window, QStringLiteral("Left"));
        QCOMPARE(window.currentTab(), left);
        QCOMPARE(changed.size(), 1);

        QApplication::clipboard()->setText(QStringLiteral("pasted-text"));
        trigger(window, QStringLiteral("Paste"));
        QTRY_VERIFY(left->view()->visibleText().contains(QStringLiteral("pasted-text")));
        QVERIFY(!right->view()->visibleText().contains(QStringLiteral("pasted-text")));

        QApplication::clipboard()->clear();
        trigger(window, QStringLiteral("Select All"));
        trigger(window, QStringLiteral("Copy"));
        QVERIFY(QApplication::clipboard()->text().contains(QStringLiteral("pasted-text")));

        for (const TerminalTab* pane : {left, right}) {
            for (int line = 0; line < 200; ++line)
                sessionOf(pane)->feedOutput("line\r\n");
            QVERIFY(sessionOf(pane)->historyLineCount() > 0);
        }
        trigger(window, QStringLiteral("Clear Scrollback"));
        QCOMPARE(sessionOf(left)->historyLineCount(), 0);
        QVERIFY(sessionOf(right)->historyLineCount() > 0);

        QSignalSpy leftStarted(sessionOf(left), &TerminalSession::started);
        QSignalSpy rightStarted(sessionOf(right), &TerminalSession::started);
        trigger(window, QStringLiteral("Restart Session"));
        QTRY_COMPARE(leftStarted.size(), 1);
        QCOMPARE(rightStarted.size(), 0);
        QCOMPARE(window.currentTab(), left);

        trigger(window, QStringLiteral("Find…"));
        const auto field = [](const TerminalTab* pane) {
            return pane->findChild<QLineEdit*>(QStringLiteral("terminalSearchEdit"));
        };
        QVERIFY(field(left) != nullptr && field(left)->isVisible());
        QVERIFY(field(right) == nullptr || !field(right)->isVisible());
    }

    void closingTheLastPaneClosesTheTab() {
        TerminalWindow window(folder_.path());
        QVERIFY(show(window));
        const auto* tabs = window.findChild<QTabWidget*>();
        window.addTab(folder_.path());
        const QPointer<TerminalTab> first = window.currentTab();
        const QPointer<TerminalTab> second = split(window, QStringLiteral("Split Right"));
        QVERIFY(second != nullptr);
        trigger(window, QStringLiteral("Close Pane"));
        QVERIFY(second.isNull());
        QCOMPARE(window.currentTab(), first.data());
        QVERIFY(first->view()->hasFocus());
        QCOMPARE(tabs->count(), 2);
        trigger(window, QStringLiteral("Close Pane"));
        QVERIFY(first.isNull());
        QCOMPARE(tabs->count(), 1);

        // Close Tab takes every pane with it.
        window.addTab(folder_.path());
        QVERIFY(split(window, QStringLiteral("Split Down")) != nullptr);
        trigger(window, QStringLiteral("Close Tab"));
        QCOMPARE(tabs->count(), 1);
        QCOMPARE(window.findChildren<TerminalTab*>().size(), 1);
    }

    void aShellsExitClosesItsPaneOnly() {
        auto& store = TerminalProfileStore::shared();
        TerminalProfile once = store.profile(store.add());
        once.exitBehavior = TerminalExitBehavior::Close;
        store.update(once);
        TerminalWindow window(folder_.path(), {}, once.id);
        QVERIFY(show(window));
        const QPointer<TerminalTab> left = window.currentTab();
        const QPointer<TerminalTab> right = split(window, QStringLiteral("Split Right"));
        QVERIFY(right != nullptr);
        sessionOf(left)->sendBytes("exit\r");
        QTRY_VERIFY_WITH_TIMEOUT(left.isNull(), 10000);
        QVERIFY(!right.isNull());
        QCOMPARE(window.currentTab(), right.data());
        QCOMPARE(window.findChild<QTabWidget*>()->count(), 1);
    }

    void theTabIsNamedAfterItsFocusedPane() {
        TerminalWindow window(folder_.path());
        QVERIFY(show(window));
        const auto* tabs = window.findChild<QTabWidget*>();
        TerminalTab* left = window.currentTab();
        TerminalTab* right = split(window, QStringLiteral("Split Right"));
        QVERIFY(right != nullptr);
        sessionOf(right)->feedOutput("\033]0;server\007");
        QCOMPARE(tabs->tabText(0), QStringLiteral("server"));
        sessionOf(left)->feedOutput("\033]0;editor\007");
        QCOMPARE(tabs->tabText(0), QStringLiteral("server"));
        trigger(window, QStringLiteral("Left"));
        QCOMPARE(tabs->tabText(0), QStringLiteral("editor"));
        QCOMPARE(window.windowTitle(), QStringLiteral("editor — FaifoTerm"));
    }

    void eachTabKeepsItsFocusedPaneAndZoom() {
        TerminalWindow window(folder_.path());
        QVERIFY(show(window));
        TerminalTab* left = window.currentTab();
        QVERIFY(split(window, QStringLiteral("Split Right")) != nullptr);
        trigger(window, QStringLiteral("Left"));
        auto* showAll = window.findChild<faifo::Button*>(QStringLiteral("showAllPanesButton"));
        QVERIFY(showAll != nullptr && !showAll->isVisible());
        trigger(window, QStringLiteral("Zoom Pane"));
        QVERIFY(window.currentPanes()->isZoomed());
        QVERIFY(showAll->isVisible());
        QCOMPARE(showAll->text(), QStringLiteral("Show all 2 panes"));

        window.addTab(folder_.path());
        QTRY_VERIFY(window.currentTab()->isRunning());
        QVERIFY(!showAll->isVisible());
        QSignalSpy changed(&window, &TerminalWindow::currentTabChanged);
        trigger(window, QStringLiteral("Previous Tab"));
        QCOMPARE(changed.size(), 1);
        QCOMPARE(window.currentTab(), left);
        QVERIFY(left->view()->hasFocus());
        QVERIFY(window.currentPanes()->isZoomed());
        showAll->click();
        QVERIFY(!window.currentPanes()->isZoomed());
        QVERIFY(!showAll->isVisible());
    }

    void shortcutsDoNotCollide() {
        TerminalWindow window(folder_.path());
        QCOMPARE(shortcut(window, QStringLiteral("Split Right")),
                 QKeySequence(QStringLiteral("Ctrl+D")));
        QCOMPARE(shortcut(window, QStringLiteral("Close Pane")), QKeySequence(QKeySequence::Close));
        QHash<QKeySequence, QString> used;
        for (const QAction* action : window.findChildren<QAction*>()) {
            for (const QKeySequence& key : action->shortcuts()) {
                if (key.isEmpty())
                    continue;
                QVERIFY2(!used.contains(key),
                         qPrintable(used.value(key) + QStringLiteral(" and ") + action->text()));
                used.insert(key, action->text());
            }
        }
    }

  private:
    QTemporaryDir folder_;
};

} // namespace faifocode

QTEST_MAIN(faifocode::TerminalPaneWindowTest)

#include "TerminalPaneWindowTest.moc"
