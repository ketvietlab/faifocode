#include "app/DesktopWindow.h"
#include "app/MainWindow.h"
#include "app/SidebarSelection.h"
#include "app/WorkbenchHost.h"
#include "daemon/FakeSshLink.h"
#include "editor/EditorWidget.h"
#include "ssh/SshMachineBackend.h"
#include "ssh/SshMachineStore.h"
#include "ui/AppMenu.h"
#include "ui/OneBandHeader.h"
#include "ui/Theme.h"
#include "ui/TitleBand.h"
#include "workspace/ActivityBar.h"
#include "workspace/SidebarRepositoryList.h"
#include "workspace/SidebarSections.h"
#ifdef Q_OS_MACOS
#include "NativeMenuProbe.h"
#endif

#include <QAbstractButton>
#include <QAction>
#include <QDirIterator>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

#include <memory>

using namespace faifocode;

namespace {
QAction* action(const MainWindow* workbench, const QString& text) {
    for (QAction* each : workbench->findChildren<QAction*>())
        if (each->text() == text)
            return each;
    return nullptr;
}

QList<QAction*> shortcutActions(const MainWindow* workbench) {
    QList<QAction*> all;
    for (QAction* each : workbench->findChildren<QAction*>())
        if (!each->shortcut().isEmpty())
            all.append(each);
    return all;
}

bool belongsTo(const QObject* object, const QObject* workbench) {
    while (object != nullptr && object != workbench)
        object = object->parent();
    return object != nullptr;
}

// Every action of a menu bar, submenus included.
QList<QAction*> menuTree(const QList<QAction*>& actions) {
    QList<QAction*> all;
    for (QAction* each : actions) {
        all.append(each);
        if (const QMenu* menu = each->menu())
            all += menuTree(menu->actions());
    }
    return all;
}

// The rows of a sidebar shown as open: its repository headers and conversations.
QStringList openRows(const QWidget* bar) {
    QStringList open;
    for (const QWidget* widget : bar->findChildren<QWidget*>()) {
        if (widget->property("activeRepository").toBool())
            open.append(QStringLiteral("repository"));
        if (widget->property("selectedConversation").toBool())
            open.append(QStringLiteral("conversation"));
    }
    open.sort();
    return open;
}

// The first menu action whose shortcut is Command and one letter.
QAction* commandLetterAction(const MainWindow* workbench) {
    for (QAction* each : shortcutActions(workbench)) {
        const QKeySequence keys = each->shortcut();
        if (each->isEnabled() && each->isVisible() && keys.count() == 1 &&
            keys[0].keyboardModifiers() == Qt::ControlModifier && keys[0].key() >= Qt::Key_A &&
            keys[0].key() <= Qt::Key_Z)
            return each;
    }
    return nullptr;
}

// A new document with unsaved text in `workbench`.
// A workbench of another machine opens no file of this disk, so the text goes into a new tab.
EditorWidget* unsaved(MainWindow* workbench) {
    QAction* newTab = action(workbench, QStringLiteral("&New Tab"));
    if (newTab == nullptr)
        return nullptr;
    newTab->trigger();
    EditorWidget* editor = nullptr;
    for (EditorWidget* each : workbench->findChildren<EditorWidget*>())
        if (each->document().isUntitled())
            editor = each;
    if (editor != nullptr)
        editor->replaceAllText("unsaved\n");
    return editor;
}

// Answers the next questions in turn, noting what each one asked.
class Answers final : public QObject {
  public:
    explicit Answers(QList<QMessageBox::StandardButton> answers) : answers_(std::move(answers)) {
        timer_.setInterval(20);
        connect(&timer_, &QTimer::timeout, this, [this] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (box == nullptr || answers_.isEmpty())
                return;
            asked.append(box->text());
            parents.append(box->parentWidget());
            box->button(answers_.takeFirst())->click();
        });
        timer_.start();
    }

    QStringList asked;
    QList<QWidget*> parents;

  private:
    QList<QMessageBox::StandardButton> answers_;
    QTimer timer_;
};
} // namespace

// The window that holds the workbenches (specs/003-one-window-all-machines).
class DesktopWindowTest final : public QObject {
    Q_OBJECT
    QTemporaryDir settings_;
    QTemporaryDir first_;
    QTemporaryDir second_;

  private slots:
    void initTestCase() {
        QVERIFY(settings_.isValid() && first_.isValid() && second_.isValid());
        QCoreApplication::setOrganizationName(QStringLiteral("FaifoCodeDesktopWindowTests"));
        QCoreApplication::setApplicationName(QStringLiteral("FaifoCode"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        qputenv("FAIFOCODE_CONVERSATION_WORKTREES",
                settings_.filePath("worktrees.sqlite").toUtf8());
    }
    void init() { QSettings().clear(); }

    void windowHoldsTheSidebarAndShowsTheTitleOfTheWorkbenchInFront() {
        ThemeManager theme(*qApp);
        DesktopWindow window(theme);
        MainWindow* front = window.front();
        QVERIFY(front);
        QVERIFY(!front->isWindow());
        QCOMPARE(window.windowTitle(), QStringLiteral("FaifoCode"));
        QCOMPARE(window.width(), 1100);
        // macOS adds the height of its title band to the window.
        QVERIFY(window.height() >= 720);
        QCOMPARE(window.minimumSize(), QSize(680, 420));
        front->openFolder(first_.path());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const QString frontTitle = window.windowTitle();
        QVERIFY(frontTitle.startsWith(QFileInfo(first_.path()).fileName()));

        const auto bars = window.findChildren<ActivityBar*>();
        QCOMPARE(bars.size(), 1);
        ActivityBar* sidebar = bars.constFirst();
        QVERIFY(!front->isAncestorOf(sidebar));
        QVERIFY(sidebar->isVisible());
        QCOMPARE(sidebar->mapTo(&window, QPoint()).x(), 0);
        QCOMPARE(front->statusBar()->contentsMargins().left(), 0);

        QAction* toggle = front->findChild<QAction*>(QStringLiteral("toggleSidebarAction"));
        QVERIFY(toggle);
        toggle->trigger();
        QVERIFY(!sidebar->isVisible());
        toggle->trigger();
        QVERIFY(sidebar->isVisible());

        // What a workbench behind sets waits, and it cannot change the window.
        MainWindow* behind = window.addWorkbench({});
        behind->openFolder(second_.path());
        QCOMPARE(window.windowTitle(), frontTitle);
        QVERIFY(sidebar->isVisible());
        // The window has one sidebar, whatever it holds.
        QCOMPARE(window.findChildren<ActivityBar*>(), QList<ActivityBar*>{sidebar});
        QTest::ignoreMessage(QtWarningMsg, "A workbench behind cannot change the window's state.");
        behind->host().setFullScreen(behind, true);
        QVERIFY(!window.isFullScreen());

        window.showWorkbench(behind);
        QVERIFY(window.windowTitle().startsWith(QFileInfo(second_.path()).fileName()));
        QVERIFY(!sidebar->isVisible());
        window.showWorkbench(front);
        QCOMPARE(window.windowTitle(), frontTitle);
        QVERIFY(sidebar->isVisible());
    }

    void compactWindowAndFullScreenChangeTheWindow() {
        ThemeManager theme(*qApp);
        DesktopWindow window(theme);
        MainWindow* front = window.front();
        front->openFolder(first_.path());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const QSize size = window.size();
        // The sidebar ends where the status bar begins, also under the strip it gets.
        const auto* side = window.findChild<ActivityBar*>();
        const QStatusBar* status = front->statusBar();
        QTRY_COMPARE(side->mapTo(&window, QPoint(0, side->height())).y(),
                     status->mapTo(&window, QPoint()).y());

        QAction* compact = action(front, QStringLiteral("Compact conversation window"));
        QVERIFY(compact);
        compact->setChecked(true);
        QTRY_VERIFY(window.width() < size.width());
        QCOMPARE(window.minimumSize(), QSize(320, 420));
        compact->setChecked(false);
        QTRY_COMPARE(window.size(), size);
        QCOMPARE(window.minimumSize(), QSize(680, 420));

        QAction* fullScreen = action(front, QStringLiteral("Full Screen"));
        QVERIFY(fullScreen);
        fullScreen->setChecked(true);
        QTRY_VERIFY(window.isFullScreen());
        fullScreen->setChecked(false);
        QTRY_VERIFY(!window.isFullScreen());
    }

    void restoresTheWorkspaceAPresentVersionSaved() {
        ThemeManager theme(*qApp);
        {
            MainWindow window(theme);
            window.openFolder(first_.path());
            window.show();
            window.close();
        }
        DesktopWindow window(theme);
        QVERIFY(window.front()->restoreLastWorkspace());
        QCOMPARE(QFileInfo(window.front()->workspaceRoot()).canonicalFilePath(),
                 QFileInfo(first_.path()).canonicalFilePath());
    }

    void menuBarShowsTheMenusOfTheWorkbenchInFront() {
        ThemeManager theme(*qApp);
        DesktopWindow window(theme);
        MainWindow* first = window.front();
        MainWindow* second = window.addWorkbench({});
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(!first->menuBar()->actions().isEmpty());
        for (int index = 0; index < 20; ++index) {
            MainWindow* next = index % 2 == 0 ? second : first;
            window.showWorkbench(next);
            QCOMPARE(window.menuBar()->actions(), next->menuBar()->actions());
            const QList<QAction*> entries = menuTree(window.menuBar()->actions());
            QVERIFY(entries.size() > next->menuBar()->actions().size());
            for (const QAction* each : entries)
                QVERIFY2(belongsTo(each, next) || each->isSeparator(), qPrintable(each->text()));
            QVERIFY(!next->menuBar()->isVisible());
        }
    }

    // Linux and Windows: the band's menu opens what the window's menu bar holds.
    void bandMenuShowsTheMenusOfTheWorkbenchInFront() {
        OneBandHeader::setStyle(HeaderStyle::MenuBand);
        const auto restore = qScopeGuard([] {
            OneBandHeader::setStyle(std::nullopt);
            TitleBand::setMenuLayout(false);
            TitleBand::setWindowButtonsRight(0);
        });
        ThemeManager theme(*qApp);
        DesktopWindow window(theme);
        MainWindow* first = window.front();
        MainWindow* second = window.addWorkbench({});
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* appMenu = window.findChild<AppMenu*>();
        QVERIFY(appMenu);
        for (MainWindow* next : {second, first}) {
            window.showWorkbench(next);
            appMenu->open();
            QVERIFY(appMenu->menu());
            QCOMPARE(menuTree(appMenu->menu()->actions()), menuTree(next->menuBar()->actions()));
            delete appMenu->menu();
        }
    }

    // Finds the actions itself, so that a new one is covered.
    void shortcutsReachOnlyTheWorkbenchInFront() {
        ThemeManager theme(*qApp);
        DesktopWindow window(theme);
        MainWindow* first = window.front();
        MainWindow* second = window.addWorkbench({});
        first->openFolder(first_.path());
        second->openFolder(second_.path());
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));

        QHash<QAction*, int> triggered;
        for (MainWindow* workbench : {first, second}) {
            for (QAction* each : shortcutActions(workbench)) {
                // Only where the key goes is under test, not what the action does.
                each->disconnect();
                connect(each, &QAction::triggered, this, [&triggered, each] { ++triggered[each]; });
            }
        }
        for (MainWindow* front : {first, second, first}) {
            window.showWorkbench(front);
            front->setFocus();
            const QList<QAction*> actions = shortcutActions(front);
            QVERIFY(actions.size() > 20);
            // A key that two usable actions share is ambiguous, and Qt triggers neither.
            const auto usable = [](const QAction* each) {
                return each->isEnabled() && each->isVisible();
            };
            QHash<QString, int> uses;
            for (const QAction* each : actions)
                if (usable(each))
                    for (const QKeySequence& keys : each->shortcuts())
                        ++uses[keys.toString()];
            QStringList missed;
            for (QAction* each : actions) {
                for (const QKeySequence& keys : each->shortcuts()) {
                    triggered.clear();
                    QTest::keySequence(window.windowHandle(), keys);
                    for (auto it = triggered.cbegin(); it != triggered.cend(); ++it)
                        QVERIFY2(belongsTo(it.key(), front), qPrintable(it.key()->text()));
                    if (usable(each) && uses.value(keys.toString()) == 1 &&
                        triggered.value(each) != 1)
                        missed.append(each->text() + QLatin1Char(' ') + keys.toString());
                }
            }
            QVERIFY2(missed.isEmpty(), qPrintable(missed.join(QLatin1Char('\n'))));
        }
    }

    void systemMenuKeepsItsEntries() {
#ifdef Q_OS_MACOS
        if (QGuiApplication::platformName() != QStringLiteral("cocoa"))
            QSKIP("The system menu needs a display: run with -platform cocoa.");
        ThemeManager theme(*qApp);
        DesktopWindow window(theme);
        MainWindow* first = window.front();
        MainWindow* second = window.addWorkbench({});
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        QTest::qWait(300);
        const QStringList entries = nativeMenuEntries();
        QVERIFY2(entries.size() > 40, qPrintable(entries.join(QLatin1Char('\n'))));
        QAction* key = commandLetterAction(first);
        QVERIFY(key);
        QAction* other = action(second, key->text());
        QVERIFY(other);
        const char letter = static_cast<char>('a' + (key->shortcut()[0].key() - Qt::Key_A));
        int pressed[2] = {0, 0};
        int index = 0;
        for (QAction* each : {key, other}) {
            // Only where the key goes is under test, not what the action does.
            each->disconnect();
            connect(each, &QAction::triggered, this, [&pressed, index] { ++pressed[index]; });
            ++index;
        }
        int expected[2] = {0, 0};
        for (int switched = 0; switched < 20; ++switched) {
            const int which = switched % 2 == 0 ? 1 : 0;
            window.showWorkbench(which == 1 ? second : first);
            QTest::qWait(50);
            const QStringList now = nativeMenuEntries();
            if (now != entries) {
                QStringList added = now;
                QStringList gone = entries;
                for (const QString& entry : entries)
                    added.removeOne(entry);
                for (const QString& entry : now)
                    gone.removeOne(entry);
                qWarning() << "switch" << switched << "added" << added << "gone" << gone;
            }
            QCOMPARE(now, entries);
            QVERIFY(nativeMenuPressCommand(letter));
            ++expected[which];
            QTRY_COMPARE(pressed[which], expected[which]);
            QCOMPARE(pressed[1 - which], expected[1 - which]);
        }
#else
        QSKIP("macOS only.");
#endif
    }

    void closingAsksForEveryWorkbenchAndCancelClosesNothing() {
        QTemporaryDir directory;
        const QString name =
            QStringLiteral("faifocode-desktop-window-%1").arg(QCoreApplication::applicationPid());
        remote::ssh::testing::FakeDaemon daemon{name};
        const remote::ssh::SshTarget target{"devbox", "dev", 2222};
        remote::ssh::SshMachineStore store(directory.filePath("machines.json"));
        QVERIFY(store.add(target));
        remote::ssh::SshMachineBackend backend(
            target, &store, std::make_unique<remote::ssh::testing::FakeLink>(name));
        backend.connectToHost();
        QTRY_COMPARE(backend.connectionState(), remote::MachineBackend::ConnectionState::Connected);

        ThemeManager theme(*qApp);
        DesktopWindow window(theme);
        MainWindow* local = window.front();
        MainWindow* machine =
            window.addWorkbench(WindowMachine{"fp-devbox", "devbox", backend.daemonClient()});
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        EditorWidget* mine = unsaved(local);
        window.showWorkbench(machine);
        EditorWidget* theirs = unsaved(machine);
        QVERIFY(mine && theirs);
        window.showWorkbench(local);

        {
            Answers answers({QMessageBox::Discard, QMessageBox::Cancel});
            QAction* quit = action(local, QStringLiteral("&Quit"));
            QVERIFY(quit);
            quit->trigger();
            QCOMPARE(answers.asked.size(), 2);
            QVERIFY(!answers.asked.at(0).contains(QStringLiteral("devbox")));
            QVERIFY2(answers.asked.at(1).contains(QStringLiteral("on devbox")),
                     qPrintable(answers.asked.at(1)));
            QCOMPARE(answers.parents, (QList<QWidget*>{&window, &window}));
        }
        QVERIFY(window.isVisible());
        QVERIFY(mine->document().isModified() && theirs->document().isModified());
        QCOMPARE(window.front(), local);

        Answers answers({QMessageBox::Discard, QMessageBox::Discard});
        action(local, QStringLiteral("&Quit"))->trigger();
        QCOMPARE(answers.asked.size(), 2);
        QVERIFY(!window.isVisible());
    }

    // What nothing was pressed for waits until its workbench is in front, and a workbench behind
    // takes no focus.
    void questionsWaitAndFocusStaysInFront() {
        ThemeManager theme(*qApp);
        DesktopWindow window(theme);
        MainWindow* first = window.front();
        MainWindow* second = window.addWorkbench({});
        second->openFolder(second_.path());
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        int asked = 0;
        second->host().ask(second, [&asked] { ++asked; });
        first->host().ask(first, [&asked] { asked += 10; });
        QCOMPARE(asked, 10);
        QWidget* focused = QApplication::focusWidget();
        if (auto* editor = second->findChild<EditorWidget*>())
            editor->setFocus();
        QCOMPARE(QApplication::focusWidget(), focused);
        window.showWorkbench(second);
        QTRY_COMPARE(asked, 11);
    }

    // The window's title and the sidebar follow the workbench in front.
    void titleAndSidebarFollowTheWorkbenchInFront() {
        ThemeManager theme(*qApp);
        DesktopWindow window(theme);
        MainWindow* first = window.front();
        MainWindow* second =
            window.addWorkbench({QStringLiteral("fp-second"), QStringLiteral("devbox"), {}});
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        ActivityBar* bar = window.sidebar();
        QCOMPARE(window.findChildren<ActivityBar*>().size(), 1);
        QWidget* machine = bar->sections()->list(QStringLiteral("fp-second"));
        QVERIFY(machine != nullptr);

        first->host().setTitle(first, QStringLiteral("notes - FaifoCode"));
        second->host().setTitle(second, QString());
        QCOMPARE(window.windowTitle(), QStringLiteral("notes - FaifoCode"));

        const QString path = second_.path();
        const QVector<SidebarRepository> rows{
            {.path = path,
             .name = QStringLiteral("sample"),
             .conversations = {QVariantMap{{"id", "one"}, {"path", path}, {"title", "One"}}}}};
        second->host().setRepositories(second, rows);
        second->host().setSelection(second, {path, QStringLiteral("one")});
        second->host().setMode(second, ActivityBar::Mode::Search);
        // The rows are there at once; no row is open and the destination waits.
        QVERIFY(
            !machine->findChildren<QAbstractButton*>(QStringLiteral("productConversationButton"))
                 .isEmpty());
        QVERIFY(openRows(machine).isEmpty());
        QVERIFY(bar->mode() != ActivityBar::Mode::Search);

        window.showWorkbench(second);
        QCOMPARE(window.windowTitle(), QStringLiteral("FaifoCode"));
        QCOMPARE(openRows(machine), (QStringList{"conversation", "repository"}));
        QCOMPARE(bar->mode(), ActivityBar::Mode::Search);

        window.showWorkbench(first);
        QCOMPARE(window.windowTitle(), QStringLiteral("notes - FaifoCode"));
        QVERIFY(openRows(machine).isEmpty());
    }

    // A workbench reaches its window through WorkbenchHost. Only these files may call a window.
    void onlyListedFilesCallTheWindow() {
        const QStringList allowed{
            QStringLiteral("app/DesktopWindow.cpp"), QStringLiteral("app/WindowFrame.cpp"),
            QStringLiteral("app/MachineWindows.cpp"), QStringLiteral("app/RepositoryRouter.cpp"),
            QStringLiteral("main.cpp"),
            // The window's own chrome, and the input of an embedded window, which only reads
            // the handle of the top level it is in.
            QStringLiteral("ui/OneBandHeader.cpp"), QStringLiteral("ui/TitleBand.cpp"),
            QStringLiteral("app/EmbeddedWindowInput.cpp")};
        // Bare calls in the workbench, and calls on window() anywhere in a workbench file.
        const QRegularExpression bare(QStringLiteral(
            "(?<![\\w.>:])(setWindowTitle|setWindowModified|setWindowFilePath|showFullScreen|"
            "showMaximized|showNormal|showMinimized|resize|setMinimumSize|saveGeometry|"
            "restoreGeometry|raise|activateWindow|windowHandle|winId|setWindowFlags|"
            "setWindowState)\\s*\\("));
        const QRegularExpression through(QStringLiteral(
            "window\\(\\)->(setWindowTitle|showFullScreen|showMaximized|showNormal|resize|raise|"
            "activateWindow|windowHandle|winId|setWindowState|menuBar)\\b"));
        const QString source = QStringLiteral(FAIFOCODE_DESKTOP_SOURCE_DIR);
        QDirIterator files(source, {QStringLiteral("*.cpp")}, QDir::Files,
                           QDirIterator::Subdirectories);
        int checked = 0;
        QStringList found;
        while (files.hasNext()) {
            const QString path = files.next();
            const QString name = QDir(source).relativeFilePath(path);
            if (allowed.contains(name))
                continue;
            QFile file(path);
            QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
            const bool workbench = name.startsWith(QStringLiteral("app/MainWindow"));
            int number = 0;
            while (!file.atEnd()) {
                const QString line = QString::fromUtf8(file.readLine());
                ++number;
                if (line.trimmed().startsWith(QStringLiteral("//")))
                    continue;
                // The constructor's flags make the workbench a plain widget.
                if (line.trimmed() == QStringLiteral("setWindowFlags(Qt::Widget);"))
                    continue;
                if ((workbench && bare.match(line).hasMatch()) || through.match(line).hasMatch())
                    found.append(
                        QStringLiteral("%1:%2 %3").arg(name).arg(number).arg(line.trimmed()));
            }
            ++checked;
        }
        QVERIFY(checked > 40);
        QVERIFY2(found.isEmpty(), qPrintable(found.join(QLatin1Char('\n'))));
    }
};

QTEST_MAIN(DesktopWindowTest)
#include "DesktopWindowTest.moc"
