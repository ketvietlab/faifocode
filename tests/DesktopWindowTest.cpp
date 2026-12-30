#include "app/DesktopWindow.h"
#include "app/MainWindow.h"
#include "app/WorkbenchHost.h"
#include "ui/Theme.h"
#include "workspace/ActivityBar.h"
#ifdef Q_OS_MACOS
#include "NativeMenuProbe.h"
#endif

#include <QAction>
#include <QDirIterator>
#include <QMenu>
#include <QMenuBar>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTemporaryDir>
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
        QCOMPARE(window.size(), QSize(1100, 720));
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
        QCOMPARE(window.findChildren<ActivityBar*>().size(), 2);
        for (const ActivityBar* each : window.findChildren<ActivityBar*>())
            QCOMPARE(each->isVisible(), each == sidebar);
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

        QAction* compact = action(front, QStringLiteral("Compact Conversation Window"));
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
            QVERIFY(!next->menuBar()->isVisible());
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
        int reached = 0;
        for (MainWindow* front : {first, second, first}) {
            window.showWorkbench(front);
            front->setFocus();
            const QList<QAction*> actions = shortcutActions(front);
            QVERIFY(actions.size() > 20);
            QHash<QString, int> uses;
            for (const QAction* each : actions)
                ++uses[each->shortcut().toString()];
            for (QAction* each : actions) {
                triggered.clear();
                QTest::keySequence(window.windowHandle(), each->shortcut());
                for (auto it = triggered.cbegin(); it != triggered.cend(); ++it)
                    QVERIFY2(front->isAncestorOf(it.key()), qPrintable(it.key()->text()));
                if (each->isEnabled() && each->isVisible() &&
                    uses[each->shortcut().toString()] == 1 && triggered.value(each) > 0)
                    ++reached;
            }
        }
        // Guards the check above against keys that reach nothing at all.
        QVERIFY2(reached > 40, qPrintable(QString::number(reached)));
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
        int pressed[2] = {0, 0};
        int index = 0;
        for (MainWindow* workbench : {first, second}) {
            QAction* find = action(workbench, QStringLiteral("Command Palette…"));
            if (find == nullptr)
                find = action(workbench, QStringLiteral("New Window"));
            QVERIFY(find);
            connect(find, &QAction::triggered, this, [&pressed, index] { ++pressed[index]; });
            ++index;
        }
        for (int switched = 0; switched < 20; ++switched) {
            const int which = switched % 2 == 0 ? 1 : 0;
            window.showWorkbench(which == 1 ? second : first);
            QTest::qWait(50);
            QCOMPARE(nativeMenuEntries(), entries);
        }
#else
        QSKIP("macOS only.");
#endif
    }

    // A workbench reaches its window through WorkbenchHost. Only these files may call a window.
    void onlyListedFilesCallTheWindow() {
        const QStringList allowed{
            QStringLiteral("app/DesktopWindow.cpp"), QStringLiteral("app/WindowFrame.cpp"),
            QStringLiteral("app/MachineWindows.cpp"), QStringLiteral("app/RepositoryRouter.cpp"),
            QStringLiteral("main.cpp")};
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
