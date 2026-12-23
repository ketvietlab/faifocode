#include "ui/OneBandHeader.h"
#include "SidebarDestinations.h"
#include "TitleBandTestSupport.h"
#include "ui/AppMenu.h"
#include "ui/Theme.h"
#include "workspace/ActivityBar.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"

#include <QAction>
#include <QFile>
#include <QFocusEvent>
#include <QMenu>
#include <QMenuBar>
#include <QProcess>
#include <QScopeGuard>
#include <QSettings>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

using namespace faifocode;
using namespace title_band_test;

namespace {
QAction* action(const MainWindow& window, const char* name) {
    return window.findChild<QAction*>(QString::fromLatin1(name));
}

QRect itemRect(const MainWindow& window, const char* name) {
    for (const auto& control : headerControls(window)) {
        if (control.name == QString::fromLatin1(name))
            return control.rect;
    }
    return {};
}

int bandHeight() { return TitleBand::bandHeight(faifo::Appearance::instance().zoom()); }

bool modalShown(const MainWindow& window) {
    for (const auto* dialog : window.findChildren<faifo::Dialog*>()) {
        if (dialog->isVisible())
            return true;
    }
    return false;
}

bool inModal(const QWidget* widget) {
    for (; widget != nullptr; widget = widget->parentWidget()) {
        if (qobject_cast<const faifo::Dialog*>(widget) != nullptr)
            return true;
    }
    return false;
}

// The points of the band's middle line where isDragArea() is not what the controls say.
QString dragMismatches(const MainWindow& window, const OneBandHeader& header) {
    // A modal's backdrop covers the controls behind it: the whole band moves the window.
    const QList<Control> found = modalShown(window) ? QList<Control>() : controls(window);
    const int y = bandHeight() / 2;
    QStringList wrong;
    for (int x = 1; x < window.width(); x += 4) {
        const QPoint point(x, y);
        QString control;
        bool onEdge = false;
        for (const auto& each : found) {
            if (each.rect.contains(point)) {
                control = each.name;
                onEdge = !each.rect.adjusted(1, 0, -1, 0).contains(point);
            }
        }
        // An item at a fractional position owns only part of the pixel column at its edge.
        if (onEdge)
            continue;
        const bool underWindowButtons =
            x < header.leftRoom() || x >= window.width() - header.rightRoom();
        if (header.isDragArea(point) != (control.isEmpty() && !underWindowButtons))
            wrong.append(QStringLiteral("%1 %2").arg(x).arg(control));
    }
    return wrong.join(QStringLiteral(", "));
}

// Header controls that lie on one another, and header texts that reach under the window
// buttons; empty when the conversation header is clear.
QString headerOverlaps(const MainWindow& window) {
    QStringList found;
    const QList<Control> controls = headerControls(window);
    for (qsizetype i = 0; i < controls.size(); ++i) {
        for (qsizetype j = i + 1; j < controls.size(); ++j) {
            const Control &a = controls[i], &b = controls[j];
            const QRect shared = a.rect & b.rect;
            // Rounding lets neighbours share a pixel; a control inside another is its own part.
            if (shared.width() > 1 && shared.height() > 1 && !a.rect.contains(b.rect) &&
                !b.rect.contains(a.rect))
                found.append(a.name + u'/' + b.name);
        }
    }
    const int limit = window.width() - captions(window)->width();
    for (const char* name : {"conversationTitle", "workspaceScopeChip"}) {
        const QQuickItem* item = headerItem(window, name);
        if (item == nullptr || !item->isVisible() || item->width() <= 1)
            continue;
        const QPoint right =
            item->window()->mapToGlobal(item->mapToScene(QPointF(item->width(), 0)).toPoint());
        const QPoint left = item->window()->mapToGlobal(item->mapToScene({}).toPoint());
        if (right.x() - window.mapToGlobal(QPoint()).x() > limit &&
            left.y() - window.mapToGlobal(QPoint()).y() < bandHeight())
            found.append(QString::fromLatin1(name) + QStringLiteral(" under the buttons"));
    }
    return found.join(QStringLiteral(", "));
}

// Controls of the band whose clicks land elsewhere somewhere on their area.
QString coveredControls(const MainWindow& window) {
    QStringList covered;
    for (const auto* button : window.findChildren<QAbstractButton*>()) {
        // What lies behind a modal is covered on purpose.
        if (!button->isVisible() || !button->isEnabled() || button->window() != &window ||
            (modalShown(window) && !inModal(button)))
            continue;
        const QRect rect = inWindow(button);
        if (rect.bottom() >= bandHeight() || shownInWindow(button) != rect)
            continue;
        const QRect inner = rect.adjusted(2, 2, -2, -2);
        for (const QPoint& point : {inner.topLeft(), inner.topRight(), inner.center(),
                                    inner.bottomLeft(), inner.bottomRight()}) {
            const QWidget* hit = window.childAt(point);
            if (hit != button && (hit == nullptr || !button->isAncestorOf(hit))) {
                covered.append(button->objectName().isEmpty() ? button->text()
                                                              : button->objectName());
                break;
            }
        }
    }
    return covered.join(QStringLiteral(", "));
}
} // namespace

// The parts of the one-band header that any platform shares. The menu layout is chosen at
// run time here, so this runs on macOS and Linux as it does on Windows.
class OneBandHeaderTest final : public QObject {
    Q_OBJECT

    QTemporaryDir settings_, repository_;

    // Shows the screen a data row names; false when it could not be opened.
    static bool openScreen(MainWindow& window, const QString& screen) {
        const auto trigger = [&window](const char* name) {
            QAction* each = action(window, name);
            // The Git actions are enabled once the repository has been read.
            if (each == nullptr || !QTest::qWaitFor([each] { return each->isEnabled(); }, 5000))
                return false;
            each->trigger();
            return true;
        };
        if (screen == QStringLiteral("explorer"))
            return true;
        if (screen == QStringLiteral("atlas"))
            return trigger("newAtlasTabAction") && trigger("newAtlasTabAction");
        if (screen == QStringLiteral("connections"))
            return trigger("connectionsAction");
        if (screen == QStringLiteral("attention"))
            return trigger("attentionAction");
        if (screen == QStringLiteral("settings"))
            return trigger("settingsAction");
        if (screen == QStringLiteral("source control"))
            return trigger("sourceControlAction");
        if (screen == QStringLiteral("distraction-free")) {
            auto* each = window.findChild<QAction*>(QStringLiteral("distractionFreeAction"));
            if (each == nullptr)
                return false;
            each->trigger();
            return true;
        }
        if (!sidebar_destinations::openAgentWorkspace(window))
            return false;
        if (screen == QStringLiteral("conversation"))
            return true;
        if (screen == QStringLiteral("editor view"))
            return trigger("editorViewAction");
        if (screen == QStringLiteral("git view"))
            return trigger("gitViewAction");
        if (screen == QStringLiteral("compact"))
            return trigger("compactConversationWindowAction");
        return false;
    }

    static void settle() { QTest::qWait(50); }

  private slots:
    void initTestCase() {
        QVERIFY(settings_.isValid() && repository_.isValid());
        // Source Control opens in a repository only.
        QCOMPARE(QProcess::execute(QStringLiteral("git"),
                                   {QStringLiteral("-C"), repository_.path(),
                                    QStringLiteral("init"), QStringLiteral("-q")}),
                 0);
        QCoreApplication::setOrganizationName(QStringLiteral("FaifoCodeOneBandHeaderTests"));
        QCoreApplication::setApplicationName(QStringLiteral("FaifoCode"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        qputenv("FAIFOCODE_CONVERSATION_WORKTREES",
                settings_.filePath("worktrees.sqlite").toUtf8());
    }
    void init() {
        QSettings().clear();
        OneBandHeader::setStyle(HeaderStyle::MenuBand);
    }
    void cleanupTestCase() {
        OneBandHeader::setStyle(std::nullopt);
        TitleBand::setMenuLayout(false);
        TitleBand::setWindowButtonsRight(0);
    }

    void systemStyleBringsBackTheTitleBarAndMenuBar() {
        OneBandHeader::setStyle(HeaderStyle::System);
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(!window.windowFlags().testFlag(Qt::ExpandedClientAreaHint));
        // macOS has this one anyway, from the window's unified title and toolbar.
#ifndef Q_OS_MACOS
        QVERIFY(!window.windowFlags().testFlag(Qt::NoTitleBarBackgroundHint));
#endif
        QTRY_VERIFY(window.menuBar()->isNativeMenuBar() || window.menuBar()->height() > 0);
        QVERIFY(window.menuBar()->styleSheet().isEmpty());
        QVERIFY(window.findChild<OneBandHeader*>() == nullptr);
        QVERIFY(window.findChild<AppMenu*>() == nullptr);
        QVERIFY(captions(window) == nullptr);
        QVERIFY(!window.findChild<ActivityBar*>()->titleBand()->menuButton()->isVisible());
    }

    void roomAtEitherEndMovesTheControlsWhileOpen() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.resize(1200, 700);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* header = window.findChild<OneBandHeader*>();
        auto* sidebar = window.findChild<ActivityBar*>();
        QVERIFY(header && sidebar);
        TitleBand* band = sidebar->titleBand();
        QAction* toggle = action(window, "toggleSidebarAction");
        QVERIFY(toggle);

        // Buttons at the left: ☰ and the sidebar toggle start after them.
        header->setButtonsRoom(120, 0);
        QTRY_VERIFY(inWindow(band->menuButton()).left() >= 120);
        QVERIFY(inWindow(band->sidebarToggle()).left() > inWindow(band->menuButton()).right());
        QTRY_VERIFY(inWindow(band->sidebarToggle()).right() < sidebar->width());
        toggle->trigger();
        QTRY_VERIFY(productBand(window)->menuButton()->isVisible());
        QTRY_VERIFY(inWindow(productBand(window)->menuButton()).left() >= 120);

        toggle->trigger();
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        QTRY_VERIFY(headerItem(window, "agentWorkspaceHeader"));
        toggle->trigger();
        QTRY_VERIFY(itemRect(window, "headerMenuButton").left() >= 120);
        QVERIFY(itemRect(window, "headerSidebarToggle").left() >
                itemRect(window, "headerMenuButton").right());

        // Moved to the right while open: the header's left is free again and its right is kept.
        header->setButtonsRoom(0, 150);
        QTRY_VERIFY(itemRect(window, "headerMenuButton").left() < 20);
        QQuickItem* conversation = headerItem(window, "agentWorkspaceHeader");
        QTRY_COMPARE(conversation->property("trailing").toInt(), 150);
        QTRY_COMPARE(controlsIn(window, QRect(window.width() - 150, 0, 150, bandHeight())),
                     QString());
    }

    void dragAreaIsTheEmptyBand_data() {
        QTest::addColumn<QString>("screen");
        for (const char* screen : {"explorer", "conversation", "editor view", "git view", "atlas",
                                   "connections", "attention", "settings"})
            QTest::newRow(screen) << QString::fromLatin1(screen);
    }

    void dragAreaIsTheEmptyBand() {
        QFETCH(QString, screen);
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.resize(1200, 700);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(openScreen(window, screen));
        auto* header = window.findChild<OneBandHeader*>();
        QVERIFY(header);
        // With the sidebar shown and then hidden.
        for (int round = 0; round < 2; ++round) {
            settle();
            QTRY_COMPARE(dragMismatches(window, *header), QString());
            QVERIFY(!header->isDragArea({window.width() / 2, bandHeight() + 4}));
            QVERIFY(!header->isDragArea({window.width() - 5, bandHeight() / 2}));
            action(window, "toggleSidebarAction")->trigger();
        }
    }

    void doubleClickOnEmptyBandMaximizesAndRestores() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.resize(1100, 700);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        TitleBand* band = productBand(window);
        QTRY_VERIFY(band->isVisible());
        const auto doubleClick = [band] {
            QTest::mouseDClick(band, Qt::LeftButton, {}, {band->width() / 2, band->height() / 2});
        };
        doubleClick();
        QTRY_VERIFY(window.isMaximized());
        doubleClick();
        QTRY_VERIFY(!window.isMaximized());

        // The sidebar's band lies on a drag surface: one double-click still counts once.
        TitleBand* sidebarBand = window.findChild<ActivityBar*>()->titleBand();
        const auto doubleClickSidebar = [sidebarBand] {
            const QPoint empty(sidebarBand->sidebarToggle()->geometry().right() + 4,
                               sidebarBand->height() / 2);
            QVERIFY(sidebarBand->childAt(empty) == nullptr);
            QTest::mouseDClick(sidebarBand, Qt::LeftButton, {}, empty);
        };
        doubleClickSidebar();
        QTRY_VERIFY(window.isMaximized());
        doubleClickSidebar();
        QTRY_VERIFY(!window.isMaximized());

        QVERIFY(openScreen(window, QStringLiteral("atlas")));
        auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("atlasWorkspaceTabs"));
        QVERIFY(tabs);
        QTRY_VERIFY(tabs->isVisible());
        settle();
        QTabBar* bar = tabs->tabBar();
        const QPoint after(bar->tabRect(bar->count() - 1).right() + 40, bar->height() / 2);
        QVERIFY(bar->rect().contains(after));
        QTest::mouseDClick(bar, Qt::LeftButton, {}, after);
        QTRY_VERIFY(window.isMaximized());
    }

    void noControlSitsUnderTheWindowButtons_data() {
        QTest::addColumn<QString>("screen");
        for (const char* screen :
             {"explorer", "conversation", "editor view", "git view", "atlas", "connections",
              "attention", "settings", "source control", "compact", "distraction-free"})
            QTest::newRow(screen) << QString::fromLatin1(screen);
    }

    // At the narrowest window and every zoom level, with the sidebar shown and then hidden.
    void noControlSitsUnderTheWindowButtons() {
        QFETCH(QString, screen);
        ThemeManager theme(*qApp);
        const auto reset = qScopeGuard([&theme] { theme.setInterfaceScale(14, 100); });
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.resize(window.minimumWidth(), 600);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(openScreen(window, screen));
        for (const int zoom : {90, 100, 110, 125}) {
            theme.setInterfaceScale(14, zoom);
            const QByteArray at = QByteArray::number(zoom) + "%";
            for (int round = 0; round < 2; ++round) {
                settle();
                QTRY_VERIFY2(underButtons(window).isEmpty(),
                             at + ' ' + underButtons(window).toUtf8());
                QTRY_VERIFY2(coveredControls(window).isEmpty(),
                             at + ' ' + coveredControls(window).toUtf8());
                QTRY_VERIFY2(headerOverlaps(window).isEmpty(),
                             at + ' ' + headerOverlaps(window).toUtf8());
                QAction* toggle = action(window, "toggleSidebarAction");
                if (toggle == nullptr || !toggle->isEnabled())
                    break;
                toggle->trigger();
            }
        }
    }

    // The room for the window buttons goes into the tab rows' corners, which have buttons of
    // their own: they stay shown and take clicks, with many tabs at the narrowest window.
    void tabRowsKeepTheirButtons() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.resize(window.minimumWidth(), 600);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(openScreen(window, QStringLiteral("atlas")));
        auto* header = window.findChild<OneBandHeader*>();
        auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("atlasWorkspaceTabs"));
        auto* add = window.findChild<QAbstractButton*>(QStringLiteral("atlasNewTabButton"));
        QAction* toggle = action(window, "toggleSidebarAction");
        QVERIFY(header && tabs && add && toggle);
        // With the sidebar, without it, and with it again: the row takes and gives back room.
        for (int round = 0; round < 3; ++round) {
            settle();
            QTRY_VERIFY(add->isVisible());
            QTRY_COMPARE(window.childAt(inWindow(add).center()), add);
            // In the middle of its row. With the sidebar shown the row is the band, so it is
            // clear of the window buttons; without it the row is under the band.
            const QRect row = inWindow(tabs->tabBar());
            const QByteArray where = QStringLiteral("round %1, add %2+%3, row %4+%5")
                                         .arg(round)
                                         .arg(inWindow(add).top())
                                         .arg(inWindow(add).height())
                                         .arg(row.top())
                                         .arg(row.height())
                                         .toUtf8();
            QVERIFY2(qAbs(inWindow(add).center().y() - row.center().y()) <= 2, where);
            QVERIFY(inWindow(add).bottom() <= row.bottom());
            if (toggle->text() == QStringLiteral("Hide Sidebar")) {
                QCOMPARE(row.top(), 0);
                QVERIFY(inWindow(add).right() < window.width() - header->rightRoom());
            } else {
                QVERIFY(row.top() >= bandHeight());
            }
            const int count = tabs->count();
            QTest::mouseClick(add, Qt::LeftButton);
            QCOMPARE(tabs->count(), count + 1);
            for (int more = 0; more < 4; ++more)
                QTest::mouseClick(add, Qt::LeftButton);
            toggle->trigger();
        }

        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* agent = window.findChild<AgentWorkspaceView*>();
        QVERIFY(agent);
        QFile file(repository_.filePath(QStringLiteral("notes.txt")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        window.resize(1200, 700);
        emit agent->fileOpenRequested(QUrl::fromLocalFile(file.fileName()).toString());
        for (const char* name :
             {"agentDetailOpenContent", "agentDetailOpenTabs", "agentDetailHidePane"}) {
            auto* each = window.findChild<QAbstractButton*>(QLatin1String(name));
            QVERIFY2(each, name);
            QTRY_VERIFY2(each->isVisible(), name);
            QTRY_COMPARE(window.childAt(inWindow(each).center()), each);
            QTRY_VERIFY2(inWindow(each).right() < window.width() - header->rightRoom(), name);
        }
    }

    // The window buttons take the surface of the row they end, so the band reads as one.
    void windowButtonsMatchTheRowTheyEnd_data() {
        QTest::addColumn<bool>("dark");
        QTest::newRow("light") << false;
        QTest::newRow("dark") << true;
    }
    void windowButtonsMatchTheRowTheyEnd() {
        QFETCH(bool, dark);
        ThemeManager theme(*qApp);
        theme.setMode(dark ? ThemeManager::Mode::Dark : ThemeManager::Mode::Light);
        const auto reset = qScopeGuard([&theme] { theme.setMode(ThemeManager::Mode::Light); });
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.resize(1200, 700);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* header = window.findChild<OneBandHeader*>();
        QVERIFY(header);
        // One pixel of the row just before the buttons, and one of the buttons' own corner.
        const auto difference = [&window, header] {
            const QImage drawn = window.grab().toImage();
            const qreal ratio = drawn.devicePixelRatio();
            const auto at = [&drawn, ratio](const int x) {
                return drawn.pixelColor(qRound(x * ratio), qRound(2 * ratio)).name();
            };
            const QString row = at(window.width() - header->rightRoom() - 2);
            const QString buttons = at(window.width() - 2);
            return row == buttons ? QString() : row + u' ' + buttons;
        };
        settle();
        QTRY_COMPARE(difference(), QString());
        QVERIFY(openScreen(window, QStringLiteral("atlas")));
        settle();
        QTRY_COMPARE(difference(), QString());
        // The empty tab bar itself, past the last tab, not only what follows it.
        auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("atlasWorkspaceTabs"));
        QVERIFY(tabs);
        QTabBar* bar = tabs->tabBar();
        const QPoint empty =
            bar->mapTo(&window, QPoint(bar->tabRect(bar->count() - 1).right() + 12, 2));
        const QImage drawn = window.grab().toImage();
        const qreal ratio = drawn.devicePixelRatio();
        QCOMPARE(drawn.pixelColor(empty * ratio).name(),
                 drawn.pixelColor(QPoint(window.width() - 2, 2) * ratio).name());
        // A conversation with its content pane: the header is a view of its own, so compare
        // with the pane's tab row.
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* agent = window.findChild<AgentWorkspaceView*>();
        QVERIFY(agent);
        QFile file(repository_.filePath(QStringLiteral("surface.txt")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        emit agent->fileOpenRequested(QUrl::fromLocalFile(file.fileName()).toString());
        QTRY_VERIFY(window.findChild<QTabWidget*>(QStringLiteral("agentDetailTabs"))->isVisible());
        settle();
        QTRY_COMPARE(difference(), QString());
    }

    // Nobody takes the keyboard into the band by opening the window or a menu.
    void bandButtonsTakeTheKeyboardOnlyWhenAskedTo() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        TitleBand* band = window.findChild<ActivityBar*>()->titleBand();
        const auto inBand = [band] {
            const QWidget* focused = QApplication::focusWidget();
            return focused != nullptr &&
                   (focused == band->menuButton() || focused == band->sidebarToggle());
        };
        settle();
        QVERIFY(!inBand());
        for (QAbstractButton* button : {band->menuButton(), band->sidebarToggle()}) {
            if (QWidget* focused = QApplication::focusWidget())
                focused->clearFocus();
            button->setFocus(Qt::ActiveWindowFocusReason);
            QVERIFY(!button->hasFocus());
            // Tab takes it there, and leaving the window and coming back keeps it.
            button->setFocus(Qt::TabFocusReason);
            QVERIFY(button->hasFocus());
            QFocusEvent out(QEvent::FocusOut, Qt::ActiveWindowFocusReason);
            QApplication::sendEvent(button, &out);
            QFocusEvent in(QEvent::FocusIn, Qt::ActiveWindowFocusReason);
            QApplication::sendEvent(button, &in);
            QVERIFY(button->hasFocus());
        }
    }

    void noSidebarToggleWithoutASidebarToShow_data() {
        QTest::addColumn<QString>("screen");
        for (const char* screen : {"explorer", "atlas", "connections", "attention"})
            QTest::newRow(screen) << QString::fromLatin1(screen);
    }

    void noSidebarToggleWithoutASidebarToShow() {
        QFETCH(QString, screen);
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(openScreen(window, screen));
        TitleBand* band = productBand(window);
        action(window, "distractionFreeAction")->trigger();
        QTRY_VERIFY(band->isVisible());
        QTRY_VERIFY(band->menuButton()->isVisible());
        QVERIFY(!band->sidebarToggle()->isVisible());
        // Back with the sidebar hidden, the band has its toggle again.
        action(window, "distractionFreeAction")->trigger();
        action(window, "toggleSidebarAction")->trigger();
        if (band->isVisible())
            QTRY_VERIFY(band->sidebarToggle()->isVisible());
    }

    void fullScreenGivesTheRoomBack() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* header = window.findChild<OneBandHeader*>();
        QVERIFY(header && header->rightRoom() > 0);
        window.showFullScreen();
        QTRY_VERIFY(!captions(window)->isVisible());
        QCOMPARE(header->rightRoom(), 0);
        QCOMPARE(window.centralWidget()->mapTo(&window, QPoint()).y(), 0);
        window.showNormal();
        QTRY_VERIFY(captions(window)->isVisible());
        QVERIFY(header->rightRoom() > 0);
    }

    void windowButtonsFollowTheAppTheme() {
        ThemeManager theme(*qApp);
        theme.setMode(ThemeManager::Mode::Light);
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        CaptionButtons* buttons = captions(window);
        QVERIFY(buttons);
        // The corner of the minimize button is background, its middle row has the glyph.
        const auto lightness = [buttons] {
            return buttons->grab().toImage().pixelColor(1, 1).lightness();
        };
        QTRY_VERIFY(lightness() > 180);
        theme.setMode(ThemeManager::Mode::Dark);
        QTRY_VERIFY(lightness() < 80);
        theme.setMode(ThemeManager::Mode::Light);
        QTRY_VERIFY(lightness() > 180);
    }

    void userMenuShowsTheSettingsKeysAndTheWholeName() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        auto* entry = window.findChild<QAction*>(QStringLiteral("productSettingsAction"));
        auto* settings = action(window, "settingsAction");
        auto* account = window.findChild<QAction*>(QStringLiteral("productAccountAction"));
        QVERIFY(entry && settings && account);
        const auto shown = [](const QString& keys) {
            return QStringLiteral("Settings\t") +
                   QKeySequence(keys).toString(QKeySequence::NativeText);
        };
        QCOMPARE(entry->text(), shown(QStringLiteral("Ctrl+,")));
        settings->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+S")));
        QCOMPARE(entry->text(), shown(QStringLiteral("Ctrl+Alt+S")));
        settings->setShortcut({});
        QCOMPARE(entry->text(), QStringLiteral("Settings"));
        // A doubled ampersand is the one a menu draws.
        QCOMPARE(account->text(), QStringLiteral("Account && devices"));
    }

    void sidebarKeysWorkAndAreNamedByTheToggles_data() {
        QTest::addColumn<HeaderStyle>("style");
        QTest::addColumn<bool>("namesKeys");
        QTest::newRow("menu band") << HeaderStyle::MenuBand << true;
        // What Linux has: the title bar and menu bar, with the same toggles below them.
        QTest::newRow("system") << HeaderStyle::System << true;
#ifdef Q_OS_MACOS
        QTest::newRow("mac band") << HeaderStyle::MacBand << false;
#endif
    }

    void sidebarKeysWorkAndAreNamedByTheToggles() {
        QFETCH(HeaderStyle, style);
        QFETCH(bool, namesKeys);
        OneBandHeader::setStyle(style);
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));

        auto* toggle = action(window, "toggleSidebarAction");
        QVERIFY(toggle);
#ifdef Q_OS_MACOS
        const QKeySequence keys(Qt::MetaModifier | Qt::ControlModifier | Qt::Key_S);
#else
        // Win+Ctrl+S is the system's.
        const QKeySequence keys(QStringLiteral("Ctrl+Alt+B"));
#endif
        QCOMPARE(toggle->shortcut(), keys);
        for (const QAction* other : window.findChildren<QAction*>())
            QVERIFY2(other == toggle || !other->shortcuts().contains(keys),
                     qPrintable(other->text()));

        const auto named = [namesKeys](const QString& name, const QKeySequence& sequence) {
            if (!namesKeys)
                return name;
            return name + QStringLiteral(" (") + sequence.toString(QKeySequence::NativeText) +
                   QStringLiteral(")");
        };
        auto* sidebar = window.findChild<ActivityBar*>();
        auto* sidebarButton = sidebar->titleBand()->sidebarToggle();
        auto* bandButton = productBand(window)->sidebarToggle();
        QCOMPARE(sidebarButton->toolTip(), named(QStringLiteral("Hide sidebar"), keys));
        QCOMPARE(sidebarButton->accessibleName(), QStringLiteral("Hide sidebar"));

        const auto press = [&window, &keys] {
            QTest::keyClick(&window, keys[0].key(), keys[0].keyboardModifiers());
        };
        press();
        QTRY_VERIFY(!sidebar->isVisible());
        QCOMPARE(bandButton->toolTip(), named(QStringLiteral("Show sidebar"), keys));

        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        QTRY_VERIFY(headerItem(window, "headerSidebarToggle"));
        const auto headerText = [&window] {
            return headerItem(window, "headerSidebarToggle")->property("text").toString();
        };
        QTRY_COMPARE(headerText(), named(QStringLiteral("Show sidebar"), keys));

        const QKeySequence other(QStringLiteral("Ctrl+Alt+Shift+B"));
        toggle->setShortcut(other);
        QCOMPARE(bandButton->toolTip(), named(QStringLiteral("Show sidebar"), other));
        QTRY_COMPARE(headerText(), named(QStringLiteral("Show sidebar"), other));
        toggle->setShortcut({});
        QCOMPARE(bandButton->toolTip(), QStringLiteral("Show sidebar"));
        QTRY_COMPARE(headerText(), QStringLiteral("Show sidebar"));
    }
};

QTEST_MAIN(OneBandHeaderTest)
#include "OneBandHeaderTest.moc"
