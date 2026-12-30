#include "SidebarDestinations.h"
#include "TitleBandTestSupport.h"
#include "agent/AgentWorkspaceView.h"
#include "app/DesktopWindow.h"
#include "app/MainWindow.h"
#include "ui/AppMenu.h"
#include "ui/CaptionButtons.h"
#include "ui/OneBandHeader.h"
#include "ui/Theme.h"
#include "ui/TitleBand.h"
#include "workspace/ActivityBar.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"

#include <QAbstractEventDispatcher>
#include <QAccessible>
#include <QAction>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QQuickItem>
#include <QQuickView>
#include <QSet>
#include <QSettings>
#include <QShortcutEvent>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

#ifdef Q_OS_MACOS
QT_BEGIN_NAMESPACE
// Exported by Qt GUI, declared in its header for the documentation build only.
Q_GUI_EXPORT void qt_set_sequence_auto_mnemonic(bool enable);
QT_END_NAMESPACE
#endif

using namespace faifocode;
using namespace title_band_test;

namespace {
QAction* action(const MainWindow& window, const char* name) {
    return window.findChild<QAction*>(QString::fromLatin1(name));
}

// Records a menu action's shortcut instead of running it.
class ShortcutRecorder final : public QObject {
  public:
    QList<QObject*> fired;

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() != QEvent::Shortcut)
            return false;
        fired.append(watched);
        return true;
    }
};

#ifdef Q_OS_WIN
// A service session, as over SSH, has a window station that is never drawn: no window in it is
// exposed.
bool hasVisibleDesktop() {
    USEROBJECTFLAGS flags{};
    return GetUserObjectInformationW(GetProcessWindowStation(), UOI_FLAGS, &flags, sizeof(flags),
                                     nullptr) &&
           (flags.dwFlags & WSF_VISIBLE) != 0;
}
#endif

void collectActions(const QList<QAction*>& actions, QList<QAction*>& found) {
    for (QAction* each : actions) {
        if (each->menu() != nullptr)
            collectActions(each->menu()->actions(), found);
        else if (!each->isSeparator())
            found.append(each);
    }
}
} // namespace

// The Windows layout of the main window (one band, no title bar or menu bar row), which every
// platform can lay out; the native frame itself is checked on Windows.
class WindowsTitleBarTest final : public QObject {
    Q_OBJECT
    QTemporaryDir settings_;
    QTemporaryDir repository_;

  private slots:
    void initTestCase() {
        QVERIFY(settings_.isValid() && repository_.isValid());
        QCoreApplication::setOrganizationName(QStringLiteral("FaifoCodeWindowsTitleBarTests"));
        QCoreApplication::setApplicationName(QStringLiteral("FaifoCode"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        qputenv("FAIFOCODE_CONVERSATION_WORKTREES",
                settings_.filePath("worktrees.sqlite").toUtf8());
        OneBandHeader::setStyle(HeaderStyle::MenuBand);
#ifdef Q_OS_MACOS
        qt_set_sequence_auto_mnemonic(true); // off by default on macOS
#endif
    }
    void init() { QSettings().clear(); }
    void cleanupTestCase() {
        OneBandHeader::setStyle(std::nullopt);
        TitleBand::setMenuLayout(false);
    }

    void twoMachinesShareTheWindowButtons() {
        ThemeManager theme(*qApp);
        DesktopWindow window(theme);
        MainWindow* first = window.front();
        first->openFolder(repository_.path());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        MainWindow* second =
            window.addWorkbench({QStringLiteral("fp-second"), QStringLiteral("devbox"), {}});

        // One set for the window, not one for each machine. Linux keeps a second group for the
        // left corner.
        const auto right = window.findChildren<CaptionButtons*>(QStringLiteral("captionButtons"));
        QCOMPARE(right.size(), 1);
        QVERIFY(window.findChildren<CaptionButtons*>(QStringLiteral("captionButtonsLeft")).size() <=
                1);
        CaptionButtons* buttons = right.constFirst();
        const qreal zoom = faifo::Appearance::instance().zoom();
        const QRect corner(window.width() - CaptionButtons::widthFor(zoom), 0,
                           CaptionButtons::widthFor(zoom), TitleBand::bandHeight(zoom));
        for (MainWindow* workbench : {second, first, second}) {
            window.showWorkbench(workbench);
            QTRY_COMPARE(buttons->geometry(), corner);
            QVERIFY(buttons->isVisible());
        }
        // Close closes the window, not only the machine in front.
        QTest::mouseClick(buttons->closeButton(), Qt::LeftButton);
        QTRY_VERIFY(!window.isVisible());
    }

    void oneBandHoldsTheMenuButtonAndWindowButtons() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* buttons = captions(window);
        auto* band = productBand(window);
        auto* sidebarBand = window.findChild<ActivityBar*>()->titleBand();
        QVERIFY(buttons && band);
        const qreal zoom = faifo::Appearance::instance().zoom();
        const int height = TitleBand::bandHeight(zoom);

        // The menu bar keeps its menus and shortcuts and takes no room.
        QVERIFY(window.menuBar()->isVisible());
        QTRY_COMPARE(window.menuBar()->height(), 0);
        QCOMPARE(inWindow(window.centralWidget()).top(), 0);

        // Files & Editor has no row of its own: the band reaches to the window buttons.
        QTRY_VERIFY(band->isVisible());
        QCOMPARE(band->height(), height);
        QCOMPARE(sidebarBand->height(), height);
        QVERIFY(!band->sidebarToggle()->isVisible());
        QVERIFY(!band->menuButton()->isVisible());
        QTRY_COMPARE(buttons->geometry(), QRect(window.width() - CaptionButtons::widthFor(zoom), 0,
                                                CaptionButtons::widthFor(zoom), height));
        QVERIFY(sidebarBand->menuButton()->isVisible());
        QCOMPARE(sidebarBand->menuButton()->label(), QStringLiteral("Menu"));
        QVERIFY(inWindow(sidebarBand->sidebarToggle()).left() >
                inWindow(sidebarBand->menuButton()).right());
        QTRY_COMPARE(underButtons(window), QString());

        action(window, "toggleSidebarAction")->trigger();
        QTRY_VERIFY(band->menuButton()->isVisible());
        QVERIFY(band->sidebarToggle()->isVisible());
    }

    void conversationHeaderAndContentPaneMakeRoom() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        QTRY_VERIFY(headerItem(window, "agentWorkspaceHeader"));
        auto* header = headerItem(window, "agentWorkspaceHeader");
        auto* menu = headerItem(window, "headerMenuButton");
        QVERIFY(menu);
        const int reserved = CaptionButtons::widthFor(faifo::Appearance::instance().zoom());
        // The header is the top row: no band above it, and it ends before the window buttons.
        QTRY_VERIFY(!productBand(window)->isVisible());
        QTRY_COMPARE(header->property("trailing").toInt(), reserved);
        QVERIFY(!menu->isVisible());
        QTRY_COMPARE(underButtons(window), QString());

        action(window, "toggleSidebarAction")->trigger();
        QTRY_VERIFY(menu->isVisible());
        auto* toggle = headerItem(window, "headerSidebarToggle");
        QVERIFY(toggle->x() >= menu->x() + menu->width());
        QVERIFY(header->property("contentStart").toReal() >= toggle->x() + toggle->width());
    }

    void atlasTabRowMakesRoom() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.resize(window.minimumWidth(), 600);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QAction* atlas = action(window, "newAtlasTabAction");
        QVERIFY(atlas);
        atlas->trigger();
        auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("atlasWorkspaceTabs"));
        QVERIFY(tabs);
        QTRY_VERIFY(tabs->isVisible());
        QTRY_VERIFY(!productBand(window)->isVisible());
        const int height = TitleBand::bandHeight(faifo::Appearance::instance().zoom());
        QTRY_COMPARE(tabs->tabBar()->height(), height);
        QTRY_COMPARE(inWindow(tabs->tabBar()).top(), 0);
        QTRY_COMPARE(underButtons(window), QString());
    }

    // Alt and a letter opens one menu: two menus with the same letter only take turns.
    // QKeySequence::mnemonic answers nothing on macOS, so the titles are read directly.
    void everyMenuBarMenuHasItsOwnAltKey() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        QSet<QChar> taken;
        QVERIFY(!window.menuBar()->actions().isEmpty());
        for (const auto* menu : window.menuBar()->actions()) {
            const QString title = menu->text();
            const int mark = title.indexOf(QLatin1Char('&'));
            QVERIFY2(mark >= 0 && mark + 1 < title.size(), qPrintable(title));
            const QChar key = title.at(mark + 1).toUpper();
            QVERIFY2(!taken.contains(key), qPrintable(title));
            taken.insert(key);
        }
    }

    void menuButtonAltAndF10OpenTheSameMenus() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto* appMenu = window.findChild<AppMenu*>();
        QVERIFY(appMenu);
        const auto close = [appMenu, &window] {
            QTest::keyClick(appMenu->menu(), Qt::Key_Escape);
            QTRY_VERIFY(appMenu->menu() == nullptr);
            window.activateWindow();
            QVERIFY(QTest::qWaitForWindowActive(&window));
        };

        auto* button = window.findChild<ActivityBar*>()->titleBand()->menuButton();
        auto* named = QAccessible::queryAccessibleInterface(button);
        QVERIFY(named);
        QCOMPARE(named->text(QAccessible::Name), QStringLiteral("Menu"));

        // A click opens the menu without taking the keyboard, so Esc leaves it where it was.
        // A widget of the test's own holds it: the screen's native view hands widget focus on
        // to its own window.
        QLineEdit probe(&window);
        probe.show();
        probe.setFocus();
        QTRY_COMPARE(QApplication::focusWidget(), &probe);
        QWidget* before = &probe;
        QTest::mouseClick(button, Qt::LeftButton);
        QTRY_VERIFY(appMenu->menu() && appMenu->menu()->isVisible());
        QStringList titles;
        for (const auto* each : appMenu->menu()->actions())
            titles.append(each->text());
        QStringList expected{"&File", "&Edit", "&Go", "Gi&t", "&View"};
#ifndef Q_OS_MACOS
        expected.append("&Help");
#endif
        QCOMPARE(titles, expected);
        // The menu bar's own menus, not copies of them.
        QCOMPARE(appMenu->menu()->actions(), window.menuBar()->actions());
        close();
        QTRY_COMPARE(QApplication::focusWidget(), before);

        // F10 highlights File; Right opens it, Esc steps back out and returns the focus.
        QWidget* focused = QApplication::focusWidget();
        QTest::keyClick(window.windowHandle(), Qt::Key_F10);
        QTRY_VERIFY(appMenu->menu() && appMenu->menu()->isVisible());
        QMenu* opened = appMenu->menu();
        QCOMPARE(opened->activeAction(), opened->actions().constFirst());
        QTest::qWait(400); // longer than the submenu delay: nothing opens by itself
        QCOMPARE(QApplication::activePopupWidget(), opened);
        QTest::keyClick(opened, Qt::Key_Right);
        QTRY_COMPARE(QApplication::activePopupWidget(), opened->actions().constFirst()->menu());
        QTest::keyClick(QApplication::activePopupWidget(), Qt::Key_Escape);
        QTRY_COMPARE(QApplication::activePopupWidget(), opened);
        close();
        QTRY_COMPARE(QApplication::focusWidget(), focused);

        QTest::keyPress(window.windowHandle(), Qt::Key_Alt);
        QTest::keyRelease(window.windowHandle(), Qt::Key_Alt);
        QTRY_VERIFY(appMenu->menu() && appMenu->menu()->isVisible());
        close();

        // Alt held for something else opens nothing.
        QTest::keyPress(window.windowHandle(), Qt::Key_Alt);
        QTest::keyClick(window.windowHandle(), Qt::Key_Right, Qt::AltModifier);
        QTest::keyRelease(window.windowHandle(), Qt::Key_Alt);
        QVERIFY(appMenu->menu() == nullptr);
    }

    void altMnemonicsOpenTheirMenu_data() {
        QTest::addColumn<int>("key");
        QTest::addColumn<QString>("title");
        QTest::newRow("file") << int(Qt::Key_F) << "&File";
        QTest::newRow("edit") << int(Qt::Key_E) << "&Edit";
        QTest::newRow("go") << int(Qt::Key_G) << "&Go";
        QTest::newRow("view") << int(Qt::Key_V) << "&View";
#ifndef Q_OS_MACOS
        QTest::newRow("help") << int(Qt::Key_H) << "&Help";
#endif
    }

    void altMnemonicsOpenTheirMenu() {
        QFETCH(int, key);
        QFETCH(QString, title);
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));

        QTest::keyClick(window.windowHandle(), Qt::Key(key), Qt::AltModifier);
        QTRY_VERIFY(qobject_cast<QMenu*>(QApplication::activePopupWidget()));
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        QCOMPARE(menu->title(), title);
        // It hangs below the band, not over ☰ and the window's top edge.
        QTRY_VERIFY(menu->mapToGlobal(QPoint()).y() >=
                    window.mapToGlobal(QPoint()).y() +
                        TitleBand::bandHeight(faifo::Appearance::instance().zoom()));
        QTest::keyClick(menu, Qt::Key_Escape);
        QTRY_VERIFY(QApplication::activePopupWidget() == nullptr);
    }

    void everyMenuShortcutStillFires() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        QList<QAction*> actions;
        collectActions(window.menuBar()->actions(), actions);
        ShortcutRecorder recorder;
        int checked = 0;
        for (QAction* each : std::as_const(actions)) {
            if (each->shortcut().isEmpty() || !each->isEnabled() || !each->isVisible())
                continue;
            each->installEventFilter(&recorder);
            recorder.fired.clear();
            const QKeySequence sequence = each->shortcut();
            for (int index = 0; index < sequence.count(); ++index)
                QTest::keyClick(window.windowHandle(), sequence[index].key(),
                                sequence[index].keyboardModifiers());
            QVERIFY2(recorder.fired.contains(each),
                     qPrintable(each->text() + QStringLiteral(" ") + sequence.toString()));
            each->removeEventFilter(&recorder);
            ++checked;
        }
        QVERIFY2(checked > 20, qPrintable(QString::number(checked)));
    }

    void windowButtonsGoUnderADialogsBackdrop() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* buttons = captions(window);
        QVERIFY(buttons);
        const auto surface = [buttons] { return buttons->grab().toImage().pixelColor(2, 2); };
        const QColor plain = surface();

        auto* dialog = new faifo::Dialog(QStringLiteral("Probe"), &window);
        dialog->open();
        QTRY_VERIFY(surface().lightness() < plain.lightness());
        dialog->reject();
        QTRY_COMPARE(surface(), plain);

        // Destroyed while open, it takes its backdrop with it.
        dialog->open();
        QTRY_VERIFY(surface() != plain);
        delete dialog;
        QTRY_COMPARE(surface(), plain);
    }

    // A screen keeps its dialog after closing it and deletes it in its own destructor, while the
    // window is deleting its children (as Connections does).
    void closingAWindowThatShowedADialogIsSafe() {
        ThemeManager theme(*qApp);
        auto window = std::make_unique<MainWindow>(theme);
        window->openFolder(repository_.path());
        window->show();
        QVERIFY(QTest::qWaitForWindowExposed(window.get()));
        auto* screen = new QWidget(window->centralWidget());
        QPointer<faifo::Dialog> dialog(new faifo::Dialog(QStringLiteral("Probe"), window.get()));
        connect(screen, &QObject::destroyed, window.get(), [dialog] { delete dialog.data(); });
        dialog->open();
        dialog->reject();
        window.reset();
        QVERIFY(dialog.isNull());
    }

    // The window buttons are outside the client area, so their clicks are queued window messages,
    // which Qt's event dispatcher filters without a result to write. Needs the Windows plugin;
    // the window is never shown.
    void queuedFrameMessagesAreHandledWithoutAResult() {
#ifndef Q_OS_WIN
        QSKIP("Windows window messages");
#else
        if (QGuiApplication::platformName() != QStringLiteral("windows"))
            QSKIP("Needs the Windows platform plugin");
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        const auto hwnd = reinterpret_cast<HWND>(window.winId());
        const auto consumed = [hwnd](const UINT message, const WPARAM wParam) {
            MSG queued{};
            queued.hwnd = hwnd;
            queued.message = message;
            queued.wParam = wParam;
            return QAbstractEventDispatcher::instance()->filterNativeEvent(
                QByteArrayLiteral("windows_generic_MSG"), &queued, nullptr);
        };
        QVERIFY(consumed(WM_NCLBUTTONDOWN, HTMAXBUTTON));
        QVERIFY(consumed(WM_NCLBUTTONDBLCLK, HTMAXBUTTON));
        QVERIFY(consumed(WM_SYSCOMMAND, SC_KEYMENU));
        QVERIFY(!consumed(WM_NCLBUTTONDOWN, HTCAPTION));
#endif
    }

    // The top edge resizes where nothing is to be clicked, and full screen has no border.
    // Needs the Windows plugin and a desktop to show the window on.
    void frameGivesWayToControlsAndFullScreen() {
#ifndef Q_OS_WIN
        QSKIP("Windows window messages");
#else
        if (QGuiApplication::platformName() != QStringLiteral("windows"))
            QSKIP("Needs the Windows platform plugin");
        if (!hasVisibleDesktop())
            QSKIP("Needs a visible desktop");
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.resize(1100, 700);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const auto hwnd = reinterpret_cast<HWND>(window.winId());
        auto* buttons = captions(window);
        auto* band = window.findChild<ActivityBar*>()->titleBand();
        QVERIFY(buttons);
        QTRY_VERIFY(band->menuButton()->isVisible());
        QTRY_VERIFY(buttons->isVisible());

        // Qt sizes an expanded client area wider than it is; nothing may be laid out out there.
        const auto clientWidth = [hwnd, &window] {
            RECT client{};
            GetClientRect(hwnd, &client);
            return qFloor(client.right / window.devicePixelRatioF());
        };
        const auto contentReaches = [&clientWidth, &window] {
            return window.centralWidget()->geometry().right() + 1 == clientWidth();
        };
        const auto allReaches = [&clientWidth, &contentReaches, buttons] {
            return contentReaches() && buttons->geometry().right() + 1 == clientWidth();
        };
        QTRY_VERIFY(allReaches());
        window.showMaximized();
        QTRY_VERIFY(window.isMaximized());
        QTRY_VERIFY(allReaches());
        window.showNormal();
        QTRY_VERIFY(!window.isMaximized());
        QTRY_VERIFY(allReaches());

        // What a point of the window (logical, by default on its top row) answers to the hit test.
        const auto hitAt = [hwnd, &window](const int x, const int y = 1) {
            POINT point{qRound(x * window.devicePixelRatioF()),
                        qRound(y * window.devicePixelRatioF())};
            ClientToScreen(hwnd, &point);
            return SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(point.x, point.y));
        };
        // A band control keeps all of itself, its top row inside the resize zone included;
        // the strip above it still resizes.
        for (const QWidget* control :
             std::initializer_list<const QWidget*>{band->menuButton(), band->sidebarToggle()}) {
            const int x = control->mapTo(&window, control->rect().center()).x();
            const int top = control->mapTo(&window, QPoint()).y();
            QVERIFY(top > 1);
            QCOMPARE(hitAt(x, top), LRESULT(HTCLIENT));
            QCOMPARE(hitAt(x), LRESULT(HTTOP));
        }
        const int third = buttons->width() / 3;
        QCOMPARE(hitAt(buttons->x() + third / 2), LRESULT(HTCLIENT));
        QCOMPARE(hitAt(buttons->x() + third + third / 2), LRESULT(HTMAXBUTTON));
        QCOMPARE(hitAt(buttons->geometry().right() - 1), LRESULT(HTCLIENT));
        // Empty band still resizes, and so do the corners beside the client area.
        QCOMPARE(hitAt(buttons->x() - 20), LRESULT(HTTOP));
        QCOMPARE(hitAt(-2), LRESULT(HTTOPLEFT));
        QCOMPARE(hitAt(window.width() + 2), LRESULT(HTTOPRIGHT));

        const auto clientFor = [hwnd](const RECT& proposed) {
            NCCALCSIZE_PARAMS params{};
            params.rgrc[0] = proposed;
            WINDOWPOS position{};
            params.lppos = &position;
            SendMessageW(hwnd, WM_NCCALCSIZE, TRUE, reinterpret_cast<LPARAM>(&params));
            const RECT& client = params.rgrc[0];
            return QRect(QPoint(client.left, client.top),
                         QPoint(client.right - 1, client.bottom - 1));
        };
        const QRect whole(0, 0, 800, 600);
        QVERIFY(clientFor({0, 0, 800, 600}).width() < whole.width());
        window.showFullScreen();
        QTRY_VERIFY(window.isFullScreen());
        QCOMPARE(clientFor({0, 0, 800, 600}), whole);
        // And the real one: the content reaches all four edges of the screen.
        RECT outer{}, client{};
        QTRY_VERIFY(GetWindowRect(hwnd, &outer) && GetClientRect(hwnd, &client) &&
                    client.right == outer.right - outer.left &&
                    client.bottom == outer.bottom - outer.top);
        QTRY_VERIFY(contentReaches());
#endif
    }
};

QTEST_MAIN(WindowsTitleBarTest)
#include "WindowsTitleBarTest.moc"
