// Split panes in FaifoTerm's window: the menus act on the focused pane, and tabs follow it.
#include "terminal/TerminalProfileStore.h"
#include "terminal/TerminalSession.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"
#include "terminal_app/TerminalWindow.h"
#include "terminal_app/panes/TerminalPaneArea.h"

#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoProfile.h"
#include "FaifoStyle.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QScrollBar>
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

// Asks before it is pasted, whatever the shell: it holds a control character.
const QString riskyText = QStringLiteral("asked\x1b-text");

QByteArray received(const QSignalSpy& input) {
    QByteArray bytes;
    for (const QList<QVariant>& arguments : input)
        bytes += arguments.constFirst().toByteArray();
    return bytes;
}

// The open question; an answered one only waits for its deferred deletion.
faifo::Dialog* pasteQuestion(const TerminalWindow& window) {
    for (auto* dialog : window.findChildren<faifo::Dialog*>(QStringLiteral("pasteQuestion")))
        if (dialog->isVisible())
            return dialog;
    return nullptr;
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

    void aPasteQuestionAnswersForItsOwnPane() {
        TerminalWindow window(folder_.path());
        QVERIFY(show(window));
        TerminalTab* left = window.currentTab();
        TerminalTab* right = split(window, QStringLiteral("Split Right"));
        QVERIFY(right != nullptr);
        trigger(window, QStringLiteral("Left"));
        QSignalSpy leftInput(sessionOf(left), &TerminalSession::inputGenerated);
        QSignalSpy rightInput(sessionOf(right), &TerminalSession::inputGenerated);

        QApplication::clipboard()->setText(riskyText);
        trigger(window, QStringLiteral("Paste"));
        QVERIFY(pasteQuestion(window) != nullptr);
        QCOMPARE(window.currentTab(), left);
        // The menus still work under the question; moving on does not move the paste.
        trigger(window, QStringLiteral("Right"));
        QCOMPARE(window.currentTab(), right);
        leftInput.clear();
        rightInput.clear();
        pasteQuestion(window)->findChild<QAbstractButton*>(QStringLiteral("pasteAccept"))->click();
        QVERIFY(pasteQuestion(window) == nullptr);
        QVERIFY(received(leftInput).contains("asked"));
        QVERIFY(!received(rightInput).contains("asked"));
        QCOMPARE(window.currentTab(), left);
        QVERIFY(left->view()->hasFocus());
    }

    void aPasteQuestionClosesWithItsPaneOnly() {
        auto& store = TerminalProfileStore::shared();
        TerminalProfile once = store.profile(store.add());
        once.exitBehavior = TerminalExitBehavior::Close;
        store.update(once);
        TerminalWindow window(folder_.path(), {}, once.id);
        QVERIFY(show(window));
        TerminalTab* left = window.currentTab();
        const QPointer<TerminalTab> middle = split(window, QStringLiteral("Split Right"));
        QVERIFY(middle != nullptr);
        const QPointer<TerminalTab> last = split(window, QStringLiteral("Split Down"));
        QVERIFY(last != nullptr);

        window.currentPanes()->focusPane(middle);
        QApplication::clipboard()->setText(riskyText);
        trigger(window, QStringLiteral("Paste"));
        const QPointer<faifo::Dialog> question = pasteQuestion(window);
        QVERIFY(question != nullptr);

        // Another pane's shell ends: the question stays open and keeps the focus.
        sessionOf(last)->sendBytes("exit\r");
        QTRY_VERIFY_WITH_TIMEOUT(last.isNull(), 10000);
        QVERIFY(!question.isNull() && question->isVisible());
        QVERIFY(question->isAncestorOf(QApplication::focusWidget()));

        QSignalSpy leftInput(sessionOf(left), &TerminalSession::inputGenerated);
        trigger(window, QStringLiteral("Close Pane"));
        QVERIFY(middle.isNull());
        QVERIFY(question.isNull());
        QCOMPARE(window.currentTab(), left);
        QVERIFY(left->view()->hasFocus());
        QVERIFY(!received(leftInput).contains("asked"));
    }

    void pasteSettingsReturnToTheFocusedPane() {
        TerminalWindow window(folder_.path());
        QVERIFY(show(window));
        TerminalTab* left = window.currentTab();
        TerminalTab* right = split(window, QStringLiteral("Split Right"));
        QVERIFY(right != nullptr);
        trigger(window, QStringLiteral("Left"));
        trigger(window, QStringLiteral("Paste Settings…"));
        auto* settings = window.findChild<faifo::Dialog*>(QStringLiteral("pasteSettings"));
        QVERIFY(settings != nullptr);
        auto* ask = settings->findChild<QAbstractButton*>(QStringLiteral("askBeforeRiskyPaste"));
        QVERIFY(ask != nullptr && ask->isChecked());
        ask->click();
        settings->accept();
        QCOMPARE(window.currentTab(), left);
        QVERIFY(left->view()->hasFocus());

        QSignalSpy leftInput(sessionOf(left), &TerminalSession::inputGenerated);
        QSignalSpy rightInput(sessionOf(right), &TerminalSession::inputGenerated);
        QApplication::clipboard()->setText(riskyText);
        trigger(window, QStringLiteral("Paste"));
        QVERIFY(pasteQuestion(window) == nullptr);
        QVERIFY(received(leftInput).contains("asked"));
        QVERIFY(!received(rightInput).contains("asked"));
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

    void marksBelongToTheFocusedPane() {
        TerminalWindow window(folder_.path());
        QVERIFY(show(window));
        TerminalTab* left = window.currentTab();
        TerminalTab* right = split(window, QStringLiteral("Split Right"));
        QVERIFY(right != nullptr);
        auto* menu = window.findChild<QMenu*>(QStringLiteral("terminalBookmarksMenu"));
        QVERIFY(menu != nullptr);
        const auto listed = [menu] {
            emit menu->aboutToShow();
            QStringList names;
            for (const QAction* action : menu->actions())
                if (action->property("terminalBookmark").isValid())
                    names.append(action->text());
            return names;
        };

        trigger(window, QStringLiteral("Insert Bookmark"));
        QCOMPARE(right->view()->bookmarks().size(), 1);
        QVERIFY(left->view()->bookmarks().isEmpty());
        trigger(window, QStringLiteral("Left"));
        QCOMPARE(window.currentTab(), left);
        QCOMPARE(listed(), QStringList{QStringLiteral("No Bookmarks")});
        left->view()->insertBookmark(QStringLiteral("left run"));
        QCOMPARE(listed(), QStringList{QStringLiteral("left run")});
        QCOMPARE(right->view()->bookmarks().size(), 1);

        // Both panes have scrolled past their bookmark; the jump moves the focused one only.
        for (const TerminalTab* pane : {left, right})
            sessionOf(pane)->feedOutput(QByteArray("line\r\n").repeated(200));
        const auto* leftBar = left->view()->verticalScrollBar();
        const auto* rightBar = right->view()->verticalScrollBar();
        QTRY_VERIFY(leftBar->maximum() > 100 && rightBar->maximum() > 100);
        trigger(window, QStringLiteral("Jump to Previous Bookmark"));
        QVERIFY(leftBar->value() < leftBar->maximum());
        QCOMPARE(rightBar->value(), rightBar->maximum());

        trigger(window, QStringLiteral("Right"));
        QCOMPARE(window.currentTab(), right);
        QVERIFY(!listed().contains(QStringLiteral("left run")));
        trigger(window, QStringLiteral("Jump to Previous Bookmark"));
        QVERIFY(rightBar->value() < rightBar->maximum());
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
