#include "SidebarDestinations.h"
#include "agent/AgentWorkspaceView.h"
#include "app/MainWindow.h"
#include "ui/Theme.h"
#include "ui/TitleBand.h"
#include "workspace/ActivityBar.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"

#include <QAbstractButton>
#include <QAction>
#include <QQuickItem>
#include <QQuickView>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

using namespace faifocode;

namespace {
// Where a widget's left edge sits in its window.
int windowX(const QWidget* widget) { return widget->mapTo(widget->window(), QPoint()).x(); }

int toggleLeft(const qreal buttonsRight = TitleBand::windowButtonsRight()) {
    return qRound(TitleBand::toggleLeft(faifo::Appearance::instance().zoom(), buttonsRight));
}

QAction* sidebarAction(const MainWindow& window) {
    return window.findChild<QAction*>(QStringLiteral("toggleSidebarAction"));
}

QQuickItem* headerItem(const MainWindow& window, const char* name) {
    auto* view = window.findChild<AgentWorkspaceView*>();
    if (view == nullptr || view->quickView()->rootObject() == nullptr)
        return nullptr;
    return view->quickView()->rootObject()->findChild<QQuickItem*>(QString::fromLatin1(name));
}
} // namespace

// The sidebar toggle after the window buttons (the mock's top band): View > Hide Sidebar and
// ⌃⌘S, a band over the other screens, and room in the conversation header.
class WindowChromeTest final : public QObject {
    Q_OBJECT
    QTemporaryDir settings_;
    QTemporaryDir repository_;

  private slots:
    void initTestCase() {
        QVERIFY(settings_.isValid() && repository_.isValid());
        QCoreApplication::setOrganizationName(QStringLiteral("FaifoCodeWindowChromeTests"));
        QCoreApplication::setApplicationName(QStringLiteral("FaifoCode"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        qputenv("FAIFOCODE_CONVERSATION_WORKTREES",
                settings_.filePath("worktrees.sqlite").toUtf8());
    }
    void init() { QSettings().clear(); }

    void sidebarToggleStaysPutAcrossBands() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));

        auto* action = sidebarAction(window);
        QVERIFY(action);
#ifdef Q_OS_MACOS
        QCOMPARE(action->shortcut(),
                 QKeySequence(Qt::MetaModifier | Qt::ControlModifier | Qt::Key_S));
#else
        QCOMPARE(action->shortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+B")));
#endif
        QCOMPARE(action->text(), QStringLiteral("Hide Sidebar"));
        auto* sidebar = window.findChild<ActivityBar*>();
        auto* sidebarBand = sidebar->titleBand();
        auto* productBand = window.findChild<TitleBand*>(QStringLiteral("productTitleBand"));
        QVERIFY(sidebarBand && productBand);
        QVERIFY(sidebar->isVisible());
        QVERIFY(!productBand->isVisible());
        QTRY_COMPARE(windowX(sidebarBand->sidebarToggle()), toggleLeft());
        QCOMPARE(sidebarBand->sidebarToggle()->label(), QStringLiteral("Hide sidebar"));

        action->trigger();
        QVERIFY(!sidebar->isVisible());
        QCOMPARE(action->text(), QStringLiteral("Show Sidebar"));
        QCOMPARE(QSettings().value(QStringLiteral("sidebar/open")).toBool(), false);
        // Files & Editor has no header of its own: a band of the header's height keeps its top
        // clear, with the toggle where it was.
        QTRY_VERIFY(productBand->isVisible());
        QCOMPARE(productBand->height(),
                 TitleBand::bandHeight(faifo::Appearance::instance().zoom()));
        QTRY_COMPARE(windowX(productBand->sidebarToggle()), toggleLeft());
        QCOMPARE(productBand->sidebarToggle()->label(), QStringLiteral("Show sidebar"));

        productBand->sidebarToggle()->click();
        QVERIFY(sidebar->isVisible());
        QVERIFY(!productBand->isVisible());
        QCOMPARE(QSettings().value(QStringLiteral("sidebar/open")).toBool(), true);
    }

    void conversationHeaderMakesRoomForTheToggle() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* view = window.findChild<AgentWorkspaceView*>();
        QVERIFY(view);
        QTRY_VERIFY(headerItem(window, "agentWorkspaceHeader"));
        auto* header = headerItem(window, "agentWorkspaceHeader");
        auto* toggle = headerItem(window, "headerSidebarToggle");
        QVERIFY(toggle);
        const auto px = [](qreal value) {
            return faifo::Appearance::scale(value, faifo::Appearance::instance().zoom());
        };
        QVERIFY(!toggle->isVisible());
        QCOMPARE(header->property("contentStart").toReal(), px(16));

        sidebarAction(window)->trigger();
        auto* productBand = window.findChild<TitleBand*>(QStringLiteral("productTitleBand"));
        // The conversation's header stands in for the band.
        QVERIFY(!productBand->isVisible());
        QTRY_VERIFY(toggle->isVisible());
        QTRY_COMPARE(windowX(view), 0);
        QCOMPARE(qRound(toggle->x()), toggleLeft());
        QVERIFY(header->property("contentStart").toReal() >= toggle->x() + toggle->width());
        // The menu layout follows the name with the keys.
        QVERIFY(toggle->property("text").toString().startsWith(QStringLiteral("Show sidebar")));

        QVERIFY(QMetaObject::invokeMethod(toggle, "clicked"));
        QVERIFY(window.findChild<ActivityBar*>()->isVisible());
        QTRY_VERIFY(!toggle->isVisible());
        QTRY_COMPARE(header->property("contentStart").toReal(), px(16));
    }

    // In full screen macOS hides the window buttons: the toggle takes their place, in the bands
    // and the conversation header, and goes back after them on the way out.
    void fullScreenMovesTheToggleToTheStart() {
        // Offscreen has no title bar to take away; stand in for the buttons a Mac would show.
        const qreal systemButtons = TitleBand::windowButtonsRight();
        TitleBand::setWindowButtonsRight(68);
        const auto restore =
            qScopeGuard([systemButtons] { TitleBand::setWindowButtonsRight(systemButtons); });
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* sidebarToggle = window.findChild<ActivityBar*>()->titleBand()->sidebarToggle();
        QTRY_COMPARE(windowX(sidebarToggle), toggleLeft(68));

        window.showFullScreen();
        QTRY_VERIFY(window.isFullScreen());
        QTRY_COMPARE(windowX(sidebarToggle), toggleLeft(0));
        sidebarAction(window)->trigger();
        auto* productBand = window.findChild<TitleBand*>(QStringLiteral("productTitleBand"));
        QTRY_VERIFY(productBand->isVisible());
        QTRY_COMPARE(windowX(productBand->sidebarToggle()), toggleLeft(0));

        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        QTRY_VERIFY(headerItem(window, "headerSidebarToggle"));
        auto* toggle = headerItem(window, "headerSidebarToggle");
        QTRY_VERIFY(toggle->isVisible());
        QTRY_COMPARE(qRound(toggle->x()), toggleLeft(0));

        window.showNormal();
        QTRY_VERIFY(!window.isFullScreen());
        QTRY_COMPARE(qRound(toggle->x()), toggleLeft(68));
        sidebarAction(window)->trigger();
        QTRY_COMPARE(windowX(sidebarToggle), toggleLeft(68));
    }

    void compactWindowHasNoToggle() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        QTRY_VERIFY(headerItem(window, "headerSidebarToggle"));
        auto* toggle = headerItem(window, "headerSidebarToggle");
        auto* header = headerItem(window, "agentWorkspaceHeader");
        auto* compact =
            window.findChild<QAction*>(QStringLiteral("compactConversationWindowAction"));
        auto* sidebar = window.findChild<ActivityBar*>();
        QVERIFY(compact && sidebar);

        compact->trigger();
        QVERIFY(!sidebar->isVisible());
        QVERIFY(!sidebarAction(window)->isEnabled());
        QTRY_VERIFY(!toggle->isVisible());
        // Only the window buttons sit over the compact header (none offscreen).
        const qreal buttonsRight = TitleBand::windowButtonsRight();
        const auto px = [](qreal value) {
            return faifo::Appearance::scale(value, faifo::Appearance::instance().zoom());
        };
        QCOMPARE(header->property("contentStart").toReal(),
                 buttonsRight > 0 ? buttonsRight + px(14) : px(16));

        compact->trigger();
        QVERIFY(sidebar->isVisible());
        QVERIFY(sidebarAction(window)->isEnabled());

        // A sidebar hidden before the compact window stays hidden after it.
        sidebarAction(window)->trigger();
        compact->trigger();
        compact->trigger();
        QVERIFY(!sidebar->isVisible());
        QTRY_VERIFY(toggle->isVisible());
    }
};

QTEST_MAIN(WindowChromeTest)
#include "WindowChromeTest.moc"
