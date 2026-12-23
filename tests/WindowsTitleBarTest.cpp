#include "ui/WindowsTitleBar.h"
#include "SidebarDestinations.h"
#include "agent/AgentWorkspaceView.h"
#include "app/MainWindow.h"
#include "ui/AppMenu.h"
#include "ui/CaptionButtons.h"
#include "ui/Theme.h"
#include "ui/TitleBand.h"
#include "workspace/ActivityBar.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"

#include <QAbstractEventDispatcher>
#include <QAction>
#include <QMenu>
#include <QMenuBar>
#include <QQuickItem>
#include <QQuickView>
#include <QSettings>
#include <QShortcutEvent>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QtTest>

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

namespace {
QRect inWindow(const QWidget* widget) {
    return {widget->mapTo(widget->window(), QPoint()), widget->size()};
}

// What of a widget can show: its rectangle clipped by every parent below the window.
QRect shownInWindow(const QWidget* widget) {
    QRect rect = inWindow(widget);
    for (const auto* parent = widget->parentWidget(); parent != nullptr && !parent->isWindow();
         parent = parent->parentWidget())
        rect &= inWindow(parent);
    return rect;
}

CaptionButtons* captions(const MainWindow& window) {
    return window.findChild<CaptionButtons*>(QStringLiteral("captionButtons"));
}

TitleBand* productBand(const MainWindow& window) {
    return window.findChild<TitleBand*>(QStringLiteral("productTitleBand"));
}

QAction* action(const MainWindow& window, const char* name) {
    return window.findChild<QAction*>(QString::fromLatin1(name));
}

QQuickItem* headerItem(const MainWindow& window, const char* name) {
    auto* view = window.findChild<AgentWorkspaceView*>();
    if (view == nullptr || view->quickView()->rootObject() == nullptr)
        return nullptr;
    return view->quickView()->rootObject()->findChild<QQuickItem*>(QString::fromLatin1(name));
}

// Every visible control of the window that reaches into the area of the window buttons.
QString underButtons(const MainWindow& window) {
    const auto* buttons = captions(window);
    const QRect reserved = inWindow(buttons);
    QStringList found;
    for (const auto* widget : window.findChildren<QWidget*>()) {
        if (!widget->isVisible() || widget == buttons || buttons->isAncestorOf(widget) ||
            widget->window() != &window)
            continue;
        if (const auto* bar = qobject_cast<const QTabBar*>(widget)) {
            for (int index = 0; index < bar->count(); ++index) {
                const QRect tab = bar->tabRect(index).translated(inWindow(bar).topLeft());
                if (tab.intersected(inWindow(bar)).intersects(reserved))
                    found.append(QStringLiteral("tab %1").arg(bar->tabText(index)));
            }
            continue;
        }
        if (qobject_cast<const QAbstractButton*>(widget) != nullptr &&
            shownInWindow(widget).intersects(reserved))
            found.append(widget->objectName().isEmpty() ? widget->metaObject()->className()
                                                        : widget->objectName());
    }
    return found.join(QStringLiteral(", "));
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
        WindowsTitleBar::setForced(true);
#ifdef Q_OS_MACOS
        qt_set_sequence_auto_mnemonic(true); // off by default on macOS
#endif
    }
    void init() { QSettings().clear(); }
    void cleanupTestCase() {
        WindowsTitleBar::setForced(false);
        TitleBand::setWindowsLayout(false);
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

        window.findChild<ActivityBar*>()->titleBand()->menuButton()->click();
        QTRY_VERIFY(appMenu->menu() && appMenu->menu()->isVisible());
        QStringList titles;
        for (const auto* each : appMenu->menu()->actions())
            titles.append(each->text());
        QStringList expected{"&File", "&Edit", "&Go", "&Git", "&View"};
#ifndef Q_OS_MACOS
        expected.append("&Help");
#endif
        QCOMPARE(titles, expected);
        // The menu bar's own menus, not copies of them.
        QCOMPARE(appMenu->menu()->actions(), window.menuBar()->actions());
        close();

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
};

QTEST_MAIN(WindowsTitleBarTest)
#include "WindowsTitleBarTest.moc"
