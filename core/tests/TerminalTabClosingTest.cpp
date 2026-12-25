// Close Other Tabs and Close Tabs to the Right in FaifoTerm.
#include "terminal/TerminalProfileStore.h"
#include "terminal/TerminalSession.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"
#include "terminal_app/PaneActivity.h"
#include "terminal_app/TerminalWindow.h"
#include "terminal_app/groups/TerminalWindowLayout.h"
#include "terminal_app/groups/TerminalWindows.h"
#include "terminal_app/groups/WindowGroupStore.h"
#include "terminal_app/inspector/TerminalProcesses.h"
#include "terminal_app/panes/TerminalPaneArea.h"
#include "terminal_app/resume/TerminalResume.h"

#include "FaifoDialog.h"
#include "FaifoProfile.h"
#include "FaifoStyle.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QSettings>
#include <QSignalSpy>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <memory>

namespace faifocode {
namespace {

using Tabs = QList<TerminalPaneArea*>;

const QString others = QStringLiteral("Close Other Tabs");
const QString toTheRight = QStringLiteral("Close Tabs to the Right");

TerminalSession* sessionOf(const TerminalTab* pane) { return pane->findChild<TerminalSession*>(); }

QMenu* fileMenu(const TerminalWindow* window) {
    return window->menuBar()->actions().constFirst()->menu();
}

QMenu* tabMenu(const TerminalWindow* window) {
    return window->findChild<QMenu*>(QStringLiteral("tabMenu"));
}

QAction* entry(const QMenu* menu, const QString& text) {
    for (QAction* action : menu->actions())
        if (action->text() == text)
            return action;
    return nullptr;
}

// As a user does: opens the menu, and the menu closes before the entry acts.
void choose(QMenu* menu, const QString& text) {
    emit menu->aboutToShow();
    emit menu->aboutToHide();
    entry(menu, text)->trigger();
    QCoreApplication::processEvents();
}

faifo::Dialog* question(const TerminalWindow* window) {
    for (auto* dialog : window->findChildren<faifo::Dialog*>(QStringLiteral("closeTabsQuestion")))
        if (dialog->isOpen())
            return dialog;
    return nullptr;
}

void confirm(const TerminalWindow* window) {
    question(window)->findChild<QAbstractButton*>(QStringLiteral("closeTabsConfirm"))->click();
}

bool becomes(const TerminalTab* pane, const PaneActivity activity) {
    return QTest::qWaitFor([&] { return paneActivity(*pane) == activity; }, 15000);
}

bool runsCommand(const TerminalTab* pane) {
    sessionOf(pane)->sendBytes("sleep 600\r");
    if (!becomes(pane, PaneActivity::Busy))
        return false;
    // The shell's copy of itself is in front for a moment first, and drops a Control-C.
    return QTest::qWaitFor(
        [&] {
            const auto processes =
                TerminalProcessSystem::instance().onTerminal(sessionOf(pane)->terminalDevice());
            return std::ranges::any_of(processes, [](const TerminalProcess& process) {
                return process.foreground && process.name == QLatin1StringView("sleep");
            });
        },
        15000);
}

bool hasKeyboard(const TerminalWindow* window) {
    return window->focusWidget() == window->currentTab()->view();
}

} // namespace

class TerminalTabClosingTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName(QStringLiteral("FaifoTermAppTest"));
        QCoreApplication::setApplicationName(QStringLiteral("TerminalTabClosingTest"));
        QApplication::setQuitOnLastWindowClosed(false);
        QSettings().clear();
        faifo::Profile::setCurrent(faifo::Profile::ketPlus());
        faifo::Style::install(*qApp);
    }

    void init() {
        folder_ = std::make_unique<QTemporaryDir>();
        QVERIFY(folder_->isValid());
        groups_ = std::make_unique<WindowGroupStore>(
            folder_->filePath(QStringLiteral("window-groups.json")));
        windows_ = std::make_unique<TerminalWindows>(*groups_, nullptr);
    }

    void cleanup() {
        for (QWidget* window : QApplication::topLevelWidgets())
            if (window->isVisible())
                window->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        windows_.reset();
        groups_.reset();
        QSettings().clear();
        TerminalProfileStore::shared().reload();
    }

    void bothMenusHaveTheEntries() {
        TerminalWindow* window = open(1);
        QVERIFY(window != nullptr);
        const auto enabled = [](QMenu* menu) {
            emit menu->aboutToShow();
            const QList<bool> states{entry(menu, others)->isEnabled(),
                                     entry(menu, toTheRight)->isEnabled()};
            emit menu->aboutToHide();
            QCoreApplication::processEvents();
            return states;
        };
        for (QMenu* menu : {fileMenu(window), tabMenu(window)}) {
            const QList<QAction*> entries = menu->actions();
            const qsizetype close = entries.indexOf(entry(menu, QStringLiteral("Close Tab")));
            QVERIFY(close >= 0);
            QCOMPARE(entries.value(close + 1), entry(menu, others));
            QCOMPARE(entries.value(close + 2), entry(menu, toTheRight));
            QVERIFY(entry(menu, others)->shortcut().isEmpty());
            QVERIFY(entry(menu, toTheRight)->shortcut().isEmpty());
            QCOMPARE(enabled(menu), (QList<bool>{false, false}));
        }
        window->addTab(folder_->path());
        window->addTab(folder_->path());
        for (QMenu* menu : {fileMenu(window), tabMenu(window)}) {
            show(window, 0);
            QCOMPARE(enabled(menu), (QList<bool>{true, true}));
            show(window, 1);
            QCOMPARE(enabled(menu), (QList<bool>{true, true}));
            show(window, 2);
            QCOMPARE(enabled(menu), (QList<bool>{true, false}));
        }
    }

    void closesTheRightTabs_data() {
        QTest::addColumn<bool>("fromFileMenu");
        QTest::addColumn<QString>("command");
        QTest::addColumn<int>("kept");
        QTest::addColumn<QList<int>>("left");
        for (const bool file : {false, true}) {
            const QByteArray menu = file ? "File: " : "tab: ";
            QTest::newRow(menu + "others, first") << file << others << 0 << QList<int>{0};
            QTest::newRow(menu + "others, middle") << file << others << 2 << QList<int>{2};
            QTest::newRow(menu + "others, last") << file << others << 3 << QList<int>{3};
            QTest::newRow(menu + "right, first") << file << toTheRight << 0 << QList<int>{0};
            QTest::newRow(menu + "right, middle") << file << toTheRight << 1 << QList<int>{0, 1};
        }
    }

    // What the kept tab runs goes on, and does not count as something that would end.
    void closesTheRightTabs() {
        QFETCH(bool, fromFileMenu);
        QFETCH(QString, command);
        QFETCH(int, kept);
        QFETCH(QList<int>, left);
        TerminalWindow* window = open(4);
        QVERIFY(window != nullptr);
        const Tabs before = window->tabs();
        Tabs expected;
        for (const int index : left)
            expected.append(before.at(index));
        show(window, kept);
        const QPointer<TerminalTab> pane = window->currentTab();
        QVERIFY(runsCommand(pane));
        QSignalSpy changed(window, &TerminalWindow::arrangementChanged);
        choose(fromFileMenu ? fileMenu(window) : tabMenu(window), command);
        QVERIFY(question(window) == nullptr);
        QCOMPARE(window->tabs(), expected);
        QCOMPARE(changed.size(), 1);
        QCOMPARE(window->currentTab(), pane.data());
        QCOMPARE(paneActivity(*pane), PaneActivity::Busy);
        QVERIFY(hasKeyboard(window));
        // The other sessions are gone with their tabs.
        QCOMPARE(window->findChildren<TerminalTab*>().size(), left.size());
    }

    void theTabMenuActsOnTheTabUnderThePointer() {
        TerminalWindow* window = open(3);
        QVERIFY(window != nullptr);
        const Tabs before = window->tabs();
        show(window, 2);
        QTabBar* bar = tabsOf(window)->tabBar();
        emit bar->customContextMenuRequested(bar->tabRect(1).center());
        QVERIFY(tabMenu(window)->isVisible());
        QAction* close = entry(tabMenu(window), toTheRight);
        QVERIFY(close->isEnabled());
        tabMenu(window)->setActiveAction(close);
        QTest::keyClick(tabMenu(window), Qt::Key_Return);
        QTRY_COMPARE(window->tabs(), (Tabs{before.at(0), before.at(1)}));
        QCOMPARE(window->currentPanes(), before.at(1));
        QVERIFY(hasKeyboard(window));
    }

    void asksOnce_data() {
        QTest::addColumn<QString>("command");
        QTest::addColumn<QList<int>>("running");
        QTest::addColumn<QString>("title");
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("button");
        QTest::addColumn<int>("left");
        QTest::newRow("one of three")
            << others << QList<int>{3} << QStringLiteral("Close other tabs?")
            << QStringLiteral("1 of the 3 tabs to close is running a command, which will end.")
            << QStringLiteral("Close 3 Tabs") << 1;
        QTest::newRow("two of three")
            << others << QList<int>{0, 3} << QStringLiteral("Close other tabs?")
            << QStringLiteral("2 of the 3 tabs to close are running commands, which will end.")
            << QStringLiteral("Close 3 Tabs") << 1;
        QTest::newRow("all") << toTheRight << QList<int>{2, 3}
                             << QStringLiteral("Close tabs to the right?")
                             << QStringLiteral(
                                    "The 2 tabs to close are running commands, which will end.")
                             << QStringLiteral("Close 2 Tabs") << 2;
    }

    void asksOnce() {
        QFETCH(QString, command);
        QFETCH(QList<int>, running);
        QFETCH(QString, title);
        QFETCH(QString, text);
        QFETCH(QString, button);
        QFETCH(int, left);
        TerminalWindow* window = open(4);
        QVERIFY(window != nullptr);
        const Tabs before = window->tabs();
        for (const int index : running)
            QVERIFY(runsCommand(before.at(index)->focusedPane()));
        show(window, 1);
        QSignalSpy changed(window, &TerminalWindow::arrangementChanged);

        // Cancel has the keyboard, and closes nothing. Neither does Escape.
        for (const Qt::Key key : {Qt::Key_Space, Qt::Key_Escape}) {
            choose(tabMenu(window), command);
            faifo::Dialog* dialog = question(window);
            QVERIFY(dialog != nullptr);
            QCOMPARE(dialog->title(), title);
            QCOMPARE(qobject_cast<QLabel*>(dialog->body())->text(), text);
            auto* cancel = qobject_cast<QAbstractButton*>(window->focusWidget());
            QVERIFY(cancel != nullptr);
            QCOMPARE(cancel->text(), QStringLiteral("Cancel"));
            QTest::keyClick(cancel, key);
            QVERIFY(question(window) == nullptr);
            QCOMPARE(window->tabs(), before);
            QCOMPARE(changed.size(), 0);
            QVERIFY(hasKeyboard(window));
        }

        choose(tabMenu(window), command);
        QVERIFY(question(window) != nullptr);
        QCOMPARE(question(window)
                     ->findChild<QAbstractButton*>(QStringLiteral("closeTabsConfirm"))
                     ->text(),
                 button);
        confirm(window);
        QCOMPARE(window->tabs().size(), left);
        QCOMPARE(window->currentPanes(), before.at(1));
        QVERIFY(question(window) == nullptr);
        QCOMPARE(changed.size(), 1);
        QVERIFY(hasKeyboard(window));
    }

    void everyPaneOfATabCounts_data() {
        QTest::addColumn<bool>("zoomed");
        QTest::newRow("beside the focused pane") << false;
        QTest::newRow("behind the zoomed pane") << true;
    }

    void everyPaneOfATabCounts() {
        QFETCH(bool, zoomed);
        TerminalWindow* window = open(2);
        QVERIFY(window != nullptr);
        TerminalPaneArea* split = window->tabs().at(1);
        show(window, 1);
        TerminalTab* first = split->focusedPane();
        TerminalTab* second = split->split(Qt::Horizontal);
        QVERIFY(second != nullptr && second != first);
        QVERIFY(becomes(second, PaneActivity::Idle));
        QCOMPARE(split->focusedPane(), second);
        QVERIFY(runsCommand(first));
        split->setZoomed(zoomed);
        show(window, 0);
        choose(tabMenu(window), others);
        QVERIFY(question(window) != nullptr);
        QCOMPARE(qobject_cast<QLabel*>(question(window)->body())->text(),
                 QStringLiteral("The tab to close is running a command, which will end."));
        question(window)->reject();

        // Both panes at their prompts: nothing would end.
        sessionOf(first)->sendBytes("\x03");
        QVERIFY(becomes(first, PaneActivity::Idle));
        choose(tabMenu(window), others);
        QVERIFY(question(window) == nullptr);
        QCOMPARE(window->tabs().size(), 1);
    }

    void asksWhenItIsNotCertain() {
        TerminalWindow* window = open(1);
        QVERIFY(window != nullptr);
        TerminalPaneArea* kept = window->currentPanes();
        // Its shell has not run yet.
        TerminalPaneArea* added = window->addTab(folder_->path());
        QVERIFY(paneActivity(*added->focusedPane()) != PaneActivity::Idle);
        show(window, 0);
        choose(tabMenu(window), others);
        QVERIFY(question(window) != nullptr);
        question(window)->reject();
        // The shell is the only process there, but it is not at its prompt.
        QVERIFY(becomes(added->focusedPane(), PaneActivity::Idle));
        sessionOf(added->focusedPane())->sendBytes("read answer\r");
        QTRY_VERIFY(paneActivity(*added->focusedPane()) != PaneActivity::Idle);
        QTest::qWait(300);
        QVERIFY(paneActivity(*added->focusedPane()) != PaneActivity::Idle);
        choose(tabMenu(window), others);
        QVERIFY(question(window) != nullptr);
        confirm(window);
        QCOMPARE(window->tabs(), Tabs{kept});
    }

    void anEndedShellClosesAtOnce() {
        TerminalWindow* window = open(2);
        QVERIFY(window != nullptr);
        TerminalTab* ended = window->tabs().at(1)->focusedPane();
        sessionOf(ended)->sendBytes("exit 3\r");
        QTRY_VERIFY_WITH_TIMEOUT(ended->hasExited(), 10000);
        show(window, 0);
        choose(tabMenu(window), others);
        QVERIFY(question(window) == nullptr);
        QCOMPARE(window->tabs().size(), 1);
    }

    // The question is about certain tabs, wherever they are when it is answered.
    void tabsMayChangeUnderTheQuestion() {
        auto& store = TerminalProfileStore::shared();
        TerminalProfile closes = store.profile(store.add());
        closes.exitBehavior = TerminalExitBehavior::Close;
        store.update(closes);
        TerminalWindow* window = open(2);
        QVERIFY(window != nullptr);
        window->addTab(folder_->path(), {}, closes.id);
        window->addTab(folder_->path());
        const Tabs before = window->tabs();
        for (const TerminalPaneArea* tab : before)
            QVERIFY(becomes(tab->focusedPane(), PaneActivity::Idle));
        QVERIFY(runsCommand(before.at(3)->focusedPane()));
        show(window, 1);
        choose(tabMenu(window), toTheRight);
        QVERIFY(question(window) != nullptr);

        const QPointer<TerminalPaneArea> exits(before.at(2));
        sessionOf(exits->focusedPane())->sendBytes("exit\r");
        QTRY_VERIFY_WITH_TIMEOUT(exits.isNull(), 10000);
        QVERIFY(question(window) != nullptr);
        TerminalPaneArea* added = window->addTab(folder_->path());
        // Now: the running tab, the new one, the first one and the kept one.
        tabsOf(window)->tabBar()->moveTab(2, 0);
        tabsOf(window)->tabBar()->moveTab(3, 1);
        QCOMPARE(window->tabs(), (Tabs{before.at(3), added, before.at(0), before.at(1)}));
        QCOMPARE(window->currentPanes(), added);

        confirm(window);
        QCOMPARE(window->tabs(), (Tabs{added, before.at(0), before.at(1)}));
        QCOMPARE(window->currentPanes(), added);
        QVERIFY(hasKeyboard(window));
        QVERIFY(question(window) == nullptr);
    }

    void theQuestionEndsWithTheKeptTab() {
        TerminalWindow* window = open(3);
        QVERIFY(window != nullptr);
        const Tabs before = window->tabs();
        QVERIFY(runsCommand(before.at(2)->focusedPane()));
        show(window, 0);
        choose(tabMenu(window), others);
        QVERIFY(question(window) != nullptr);
        window->closeTab(before.at(0));
        QVERIFY(question(window) == nullptr);
        QCOMPARE(window->tabs(), (Tabs{before.at(1), before.at(2)}));
        QVERIFY(hasKeyboard(window));
    }

    void theQuestionEndsWithTheLastTabToClose() {
        TerminalWindow* window = open(3);
        QVERIFY(window != nullptr);
        const Tabs before = window->tabs();
        QVERIFY(runsCommand(before.at(2)->focusedPane()));
        show(window, 0);
        choose(tabMenu(window), others);
        window->closeTab(before.at(2));
        QVERIFY(question(window) != nullptr);
        window->closeTab(before.at(1));
        QVERIFY(question(window) == nullptr);
        QCOMPARE(window->tabs(), Tabs{before.at(0)});
        QVERIFY(hasKeyboard(window));
    }

    void theQuestionEndsWithTheWindow() {
        const QPointer<TerminalWindow> window = open(2);
        QVERIFY(window != nullptr);
        QVERIFY(runsCommand(window->tabs().at(1)->focusedPane()));
        show(window, 0);
        choose(tabMenu(window), others);
        QVERIFY(question(window) != nullptr);
        window->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QTRY_VERIFY(window.isNull());
    }

    void aLaterChoiceReplacesTheQuestion() {
        TerminalWindow* window = open(3);
        QVERIFY(window != nullptr);
        const Tabs before = window->tabs();
        QVERIFY(runsCommand(before.at(2)->focusedPane()));
        show(window, 1);
        choose(fileMenu(window), others);
        choose(fileMenu(window), toTheRight);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCOMPARE(window->findChildren<faifo::Dialog*>().size(), 1);
        QCOMPARE(question(window)->title(), QStringLiteral("Close tabs to the right?"));
        confirm(window);
        QCOMPARE(window->tabs(), (Tabs{before.at(0), before.at(1)}));
    }

    // The next tab comes to the front then. It is not the one the menu was opened for.
    void aTabThatClosesUnderItsMenuTakesNothingAlong() {
        TerminalWindow* window = open(3);
        QVERIFY(window != nullptr);
        const Tabs before = window->tabs();
        for (QMenu* menu : {tabMenu(window), fileMenu(window)}) {
            TerminalPaneArea* closing = window->addTab(folder_->path());
            QCOMPARE(window->currentPanes(), closing);
            emit menu->aboutToShow();
            window->closeTab(closing);
            emit menu->aboutToHide();
            entry(menu, others)->trigger();
            QCoreApplication::processEvents();
            QCOMPARE(window->tabs(), before);
            QVERIFY(question(window) == nullptr);
        }
    }

    // macOS shows the terminal window's menu bar while Settings is active.
    void theFileMenuLeavesTabsBehindAnotherWindow() {
        TerminalWindow* window = open(2);
        QVERIFY(window != nullptr);
        show(window, 0);
        QWidget settings;
        settings.show();
        settings.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&settings));
        QMenu* menu = fileMenu(window);
        emit menu->aboutToShow();
        QVERIFY(!entry(menu, others)->isEnabled());
        QVERIFY(!entry(menu, toTheRight)->isEnabled());
        emit menu->aboutToHide();
        QCoreApplication::processEvents();
        entry(menu, others)->setEnabled(true);
        entry(menu, others)->trigger();
        QCOMPARE(window->tabs().size(), 2);
        QVERIFY(settings.isVisible());
        // A right click on a tab does not bring its window to the front first.
        emit tabMenu(window)->aboutToShow();
        QVERIFY(entry(tabMenu(window), others)->isEnabled());
        emit tabMenu(window)->aboutToHide();
    }

    void whatIsSavedHasTheTabsThatAreLeft() {
        const QString resumeFolder = folder_->filePath(QStringLiteral("resume"));
        TerminalResume resume(*windows_, resumeFolder);
        resume.openAtLaunch();
        TerminalWindow* window = windows_->windows().constFirst();
        window->resize(900, 600);
        QStringList folders;
        for (const QString& name :
             {QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("c")}) {
            QVERIFY(QDir(folder_->path()).mkpath(name));
            folders.append(folder_->filePath(name));
            window->addTab(folders.constLast());
        }
        const Tabs before = window->tabs();
        QCOMPARE(before.size(), 4);
        for (const TerminalPaneArea* tab : before) {
            QVERIFY(becomes(tab->focusedPane(), PaneActivity::Idle));
            sessionOf(tab->focusedPane())
                ->feedOutput("\r\ntext of " + QByteArray::number(before.indexOf(tab)) + "\r\n");
        }
        const auto savedTexts = [&] {
            QStringList found;
            const QDir folder(resumeFolder);
            for (const QString& name : folder.entryList({QStringLiteral("*.json")}, QDir::Files)) {
                QFile file(folder.filePath(name));
                const QByteArray content =
                    file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
                for (int index = 0; index < 4; ++index)
                    if (content.contains("text of " + QByteArray::number(index)))
                        found.append(QString::number(index));
            }
            found.sort();
            return found;
        };
        const auto savedFolders = [&] {
            QFile file(QDir(resumeFolder).filePath(QStringLiteral("windows.json")));
            const QByteArray content =
                file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
            QStringList found;
            for (const QString& folder : folders)
                if (content.contains(folder.toUtf8() + '"'))
                    found.append(QFileInfo(folder).fileName());
            return found;
        };
        resume.takeSnapshot();
        QTRY_COMPARE(savedTexts(), (QStringList{"0", "1", "2", "3"}));
        QTRY_COMPARE(savedFolders(), (QStringList{"a", "b", "c"}));

        const auto groupFolders = [&] {
            QStringList found;
            const TerminalArrangement arrangement = windows_->arrangement();
            for (const TerminalTabLayout& tab : arrangement.windows.constFirst().tabs)
                found.append(
                    QFileInfo(tab.panes.spec(tab.panes.panes().constFirst()).directory).fileName());
            return found;
        };
        // Resume writes what changed by itself.
        show(window, 2);
        choose(tabMenu(window), toTheRight);
        QTRY_COMPARE_WITH_TIMEOUT(savedFolders(), (QStringList{"a", "b"}), 15000);
        QCOMPARE(savedTexts(), (QStringList{"0", "1", "2"}));
        QCOMPARE(groupFolders().mid(1), (QStringList{"a", "b"}));

        // After a question too, and only once it was answered.
        QVERIFY(runsCommand(before.at(1)->focusedPane()));
        choose(tabMenu(window), others);
        QCOMPARE(groupFolders().size(), 3);
        confirm(window);
        QTRY_COMPARE_WITH_TIMEOUT(savedFolders(), QStringList{"b"}, 15000);
        QCOMPARE(savedTexts(), QStringList{"2"});
        QCOMPARE(groupFolders(), QStringList{"b"});
        QCOMPARE(windows_->arrangement().windows.constFirst().currentTab, 0);
    }

  private:
    // A window with `count` tabs, each at its prompt.
    [[nodiscard]] TerminalWindow* open(const int count) const {
        TerminalWindow* window = windows_->open(folder_->path());
        window->resize(900, 600);
        window->activateWindow();
        for (int index = 1; index < count; ++index)
            window->addTab(folder_->path());
        const Tabs tabs = window->tabs();
        const bool ready = QTest::qWaitForWindowActive(window) &&
                           std::all_of(tabs.begin(), tabs.end(), [](const TerminalPaneArea* tab) {
                               return becomes(tab->focusedPane(), PaneActivity::Idle);
                           });
        return ready ? window : nullptr;
    }

    static QTabWidget* tabsOf(const TerminalWindow* window) {
        return window->findChild<QTabWidget*>();
    }

    static void show(const TerminalWindow* window, const int index) {
        tabsOf(window)->setCurrentIndex(index);
    }

    std::unique_ptr<QTemporaryDir> folder_;
    std::unique_ptr<WindowGroupStore> groups_;
    std::unique_ptr<TerminalWindows> windows_;
};

} // namespace faifocode

QTEST_MAIN(faifocode::TerminalTabClosingTest)

#include "TerminalTabClosingTest.moc"
