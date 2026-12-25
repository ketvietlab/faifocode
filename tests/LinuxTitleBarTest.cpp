#include "SidebarDestinations.h"
#include "TitleBandTestSupport.h"

#include "app/MainWindow.h"
#include "ui/LinuxButtonSettings.h"
#include "ui/LinuxMoveResize.h"
#include "ui/LinuxTitleBar.h"
#include "ui/OneBandHeader.h"
#include "ui/Theme.h"
#include "ui/TitleBand.h"
#include "workspace/ActivityBar.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"

#include <QAction>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusVariant>
#include <QDir>
#include <QFile>
#include <QMenuBar>
#include <QProcess>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickView>
#include <QSaveFile>
#include <QScopeGuard>
#include <QScrollBar>
#include <QSettings>
#include <QStandardPaths>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QTest>
#include <QWindow>

using namespace faifocode;
using namespace title_band_test;
using Kind = CaptionButton::Kind;

// Stands in for xdg-desktop-portal's settings.
class SettingsPortal final : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.Settings")
  public:
    QString layout{QStringLiteral("appmenu:close")};

    void change(const QString& value) {
        layout = value;
        emit SettingChanged(QStringLiteral("org.gnome.desktop.wm.preferences"),
                            QStringLiteral("button-layout"), QDBusVariant(value));
    }
  public slots:
    // As the real one does, in a variant within the variant.
    QDBusVariant Read(const QString& group, const QString& key) {
        Q_UNUSED(group)
        Q_UNUSED(key)
        return QDBusVariant(QVariant::fromValue(QDBusVariant(layout)));
    }
  signals:
    void SettingChanged(const QString& group, const QString& key, const QDBusVariant& value);
};

// The Linux frame of the one-band header, laid out without a desktop: what a real window manager
// does with it is checked by hand.
class LinuxTitleBarTest final : public QObject {
    Q_OBJECT

    QTemporaryDir settings_, repository_;
    QProcess bus_;

    static void writeKWin(const QString& path, const QByteArray& right) {
        // As KDE saves it: a new file in the old one's place.
        QSaveFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("[org.kde.kdecoration2]\nButtonsOnRight=" + right + "\n");
        QVERIFY(file.commit());
    }

  private slots:
    void initTestCase() {
        QVERIFY(settings_.isValid() && repository_.isValid());
        QCoreApplication::setOrganizationName(QStringLiteral("FaifoCodeLinuxTitleBarTests"));
        QCoreApplication::setApplicationName(QStringLiteral("FaifoCode"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        qputenv("FAIFOCODE_CONVERSATION_WORKTREES",
                settings_.filePath("worktrees.sqlite").toUtf8());
        // A bus of its own: nothing here reaches the desktop the tests run on.
        const auto daemon = QStandardPaths::findExecutable(QStringLiteral("dbus-daemon"));
        if (daemon.isEmpty())
            return;
        bus_.start(daemon, {QStringLiteral("--session"), QStringLiteral("--nofork"),
                            QStringLiteral("--print-address")});
        QVERIFY(bus_.waitForReadyRead(5'000));
        QVERIFY(qputenv("DBUS_SESSION_BUS_ADDRESS", bus_.readLine().trimmed()));
    }
    void init() {
        QSettings().clear();
        OneBandHeader::setStyle(HeaderStyle::MenuBand);
    }
    void cleanupTestCase() {
        OneBandHeader::setStyle(std::nullopt);
        TitleBand::setMenuLayout(false);
        TitleBand::setWindowButtonsRight(0);
        if (bus_.state() != QProcess::NotRunning) {
            bus_.kill();
            bus_.waitForFinished();
        }
    }

    void withoutAWindowManagerTheSystemKeepsItsTitleBar() {
        // The offscreen platform moves no window, like an X11 display without a window manager.
        if (QGuiApplication::platformName() != QStringLiteral("offscreen"))
            QSKIP("Needs the offscreen platform");
        OneBandHeader::setStyle(std::nullopt);
        QVERIFY(!LinuxTitleBar::available());
        QCOMPARE(OneBandHeader::style(), HeaderStyle::System);
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(!window.windowFlags().testFlag(Qt::FramelessWindowHint));
        QVERIFY(window.findChild<LinuxTitleBar*>() == nullptr);
        QTRY_VERIFY(window.menuBar()->height() > 0);
    }

    void theSystemTitleBarCanBeAskedFor() {
        const auto reset = qScopeGuard([] { qunsetenv("FAIFOCODE_SYSTEM_TITLE_BAR"); });
        QVERIFY(LinuxTitleBar::wanted());
        qputenv("FAIFOCODE_SYSTEM_TITLE_BAR", "1");
        QVERIFY(!LinuxTitleBar::wanted());
        qputenv("FAIFOCODE_SYSTEM_TITLE_BAR", "0");
        QVERIFY(LinuxTitleBar::wanted());
    }

    void buttonsStandWhereTheDesktopPutsThem() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.resize(1200, 700);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(window.windowFlags().testFlag(Qt::FramelessWindowHint));
        auto* frame = window.findChild<LinuxTitleBar*>();
        auto* header = window.findChild<OneBandHeader*>();
        auto* menu = window.findChild<ActivityBar*>()->titleBand()->menuButton();
        QVERIFY(frame && header);
        const qreal zoom = faifo::Appearance::instance().zoom();
        QTRY_VERIFY(frame->rightButtons()->isVisible());
        QVERIFY(!frame->leftButtons()->isVisible());

        // Changed while the window is open: close alone at the left, the others at the right.
        frame->setButtonLayout({{Kind::Close}, {Kind::Maximize, Kind::Minimize}});
        QTRY_VERIFY(frame->leftButtons()->isVisible());
        QCOMPARE(header->leftRoom(), CaptionButtons::widthFor(zoom, 1));
        QCOMPARE(header->rightRoom(), CaptionButtons::widthFor(zoom, 2));
        QCOMPARE(inWindow(frame->leftButtons()).left(), 0);
        QTRY_VERIFY(inWindow(menu).left() >= frame->leftButtons()->width());
        QVERIFY(frame->leftButtons()->closeButton()->isVisible());
        QVERIFY(!frame->leftButtons()->minimizeButton()->isVisible());
        QCOMPARE(inWindow(frame->rightButtons()).right(), window.width() - 1);
        QVERIFY(!frame->rightButtons()->closeButton()->isVisible());
        QVERIFY(inWindow(frame->rightButtons()->maximizeButton()).right() <
                inWindow(frame->rightButtons()->minimizeButton()).left());

        // None at the right: the band reaches the window's edge.
        frame->setButtonLayout({{Kind::Close, Kind::Minimize}, {}});
        QTRY_VERIFY(!frame->rightButtons()->isVisible());
        QCOMPARE(header->rightRoom(), 0);
        QTRY_COMPARE(
            productBand(window)->mapTo(&window, QPoint(productBand(window)->width(), 0)).x(),
            window.width());

        // They work from there, and full screen hides them.
        window.showFullScreen();
        QTRY_VERIFY(!frame->leftButtons()->isVisible());
        window.showNormal();
        QTRY_VERIFY(frame->leftButtons()->isVisible());
        QTest::mouseClick(frame->leftButtons()->closeButton(), Qt::LeftButton);
        QTRY_VERIFY(!window.isVisible());
    }

    // Left-hand buttons too are as tall as the row they lead, below 100% as well.
    void leftButtonsFollowTheZoom_data() {
        QTest::addColumn<int>("zoom");
        QTest::addColumn<int>("height");
        QTest::newRow("90%") << 90 << 40;
        QTest::newRow("100%") << 100 << 44;
        QTest::newRow("125%") << 125 << 55;
    }
    void leftButtonsFollowTheZoom() {
        QFETCH(int, zoom);
        QFETCH(int, height);
        ThemeManager theme(*qApp);
        const auto reset = qScopeGuard([&theme] { theme.setInterfaceScale(14, 100); });
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.resize(1200, 700);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* frame = window.findChild<LinuxTitleBar*>();
        QVERIFY(frame);
        frame->setButtonLayout({{Kind::Close, Kind::Minimize, Kind::Maximize}, {}});
        theme.setInterfaceScale(14, zoom);
        QTRY_COMPARE(frame->leftButtons()->height(), height);
        QTRY_COMPARE(window.findChild<ActivityBar*>()->titleBand()->height(), height);

        // The sidebar hidden, they lead the page's own band, then the conversation's header.
        auto* toggle = window.findChild<QAction*>(QStringLiteral("toggleSidebarAction"));
        QVERIFY(toggle);
        toggle->trigger();
        QTRY_VERIFY(productBand(window)->isVisible());
        QTRY_COMPARE(productBand(window)->height(), height);
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        QTRY_VERIFY(headerItem(window, "agentWorkspaceHeader"));
        QTRY_COMPARE(headerItem(window, "agentWorkspaceHeader")->height(), qreal(height));
        QCOMPARE(frame->leftButtons()->height(), height);
    }

    void borderShowsOnlyAroundANormalWindow() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.resize(1000, 640);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const auto lines = window.findChildren<QWidget*>(QStringLiteral("windowBorder"));
        QCOMPARE(lines.size(), 4);
        const auto shown = [&lines] {
            return std::ranges::count_if(lines,
                                         [](const QWidget* each) { return each->isVisible(); });
        };
        QTRY_COMPARE(shown(), 4);
        QRect around;
        for (const auto* line : lines)
            around |= line->geometry();
        QCOMPARE(around, window.rect());
        window.showMaximized();
        QTRY_COMPARE(shown(), 0);
        window.showNormal();
        QTRY_COMPARE(shown(), 4);
        window.showFullScreen();
        QTRY_COMPARE(shown(), 0);
    }

    // The dark border colour is translucent: alone in a native window it would show as white.
    void borderIsDrawnOnThePageColour() {
        ThemeManager theme(*qApp);
        theme.setMode(ThemeManager::Mode::Dark);
        const auto reset = qScopeGuard([&theme] { theme.setMode(ThemeManager::Mode::Light); });
        MainWindow window(theme);
        window.resize(1000, 640);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* line = window.findChild<QWidget*>(QStringLiteral("windowBorder"));
        QVERIFY(line);
        QImage drawn(line->size(), QImage::Format_ARGB32_Premultiplied);
        drawn.fill(Qt::white);
        line->render(&drawn);
        QCOMPARE_LT(drawn.pixelColor(drawn.rect().center()).lightness(), 96);
    }

    void edgesShowTheResizeCursorOverAnyView() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(repository_.path());
        window.resize(1000, 640);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const auto cursorAt = [&window](const QPoint& point) {
            QTest::mouseMove(window.windowHandle(), point);
            QCoreApplication::processEvents();
            const auto* cursor = QGuiApplication::overrideCursor();
            return cursor != nullptr ? cursor->shape() : Qt::ArrowCursor;
        };
        const int right = window.width() - 1, bottom = window.height() - 1;
        QCOMPARE(cursorAt({1, bottom / 2}), Qt::SizeHorCursor);
        QCOMPARE(cursorAt({right, bottom / 2}), Qt::SizeHorCursor);
        QCOMPARE(cursorAt({right / 2, bottom}), Qt::SizeVerCursor);
        QCOMPARE(cursorAt({1, 1}), Qt::SizeFDiagCursor);
        QCOMPARE(cursorAt({right, bottom}), Qt::SizeFDiagCursor);
        QCOMPARE(cursorAt({right, 1}), Qt::SizeBDiagCursor);
        QCOMPARE(cursorAt({1, bottom}), Qt::SizeBDiagCursor);
        // Empty band at the top edge resizes; a window button keeps all of itself.
        QCOMPARE(cursorAt({right / 2, 1}), Qt::SizeVerCursor);
        QCOMPARE(cursorAt({right - CaptionButtons::widthFor(1.0) / 2, 1}), Qt::ArrowCursor);
        QCOMPARE(cursorAt({right / 2, bottom / 2}), Qt::ArrowCursor);
        window.showMaximized();
        QTRY_VERIFY(window.isMaximized());
        QCOMPARE(cursorAt({1, window.height() / 2}), Qt::ArrowCursor);
    }

    // The chat view is a native window of its own, up to the right and bottom edges.
    void edgesResizeOverANativeView() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.resize(1000, 640);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* view = new QWindow;
        auto* holder = QWidget::createWindowContainer(view, &window);
        holder->setGeometry(window.width() - 300, 200, 300, 300);
        holder->show();
        QTRY_VERIFY(view->isVisible());
        QTRY_COMPARE(view->size(), QSize(300, 300));
        const auto cursorAt = [view](const QPoint& point) {
            QTest::mouseMove(view, point);
            QCoreApplication::processEvents();
            const auto* cursor = QGuiApplication::overrideCursor();
            return cursor != nullptr ? cursor->shape() : Qt::ArrowCursor;
        };
        QCOMPARE(cursorAt({298, 150}), Qt::SizeHorCursor);
        QCOMPARE(cursorAt({150, 150}), Qt::ArrowCursor);
    }

    // The chat header is QML. The window manager keeps the release of a press it took over, and
    // the header must still see the double click that follows the move.
    void aDoubleClickCountsRightAfterAMove() {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(
            "import QtQuick\n"
            "Item { property int moves: 0; property int doubles: 0\n"
            "DragHandler { target: null; onActiveChanged: if (active) parent.moves++ }\n"
            "TapHandler { onDoubleTapped: parent.doubles++ } }",
            {});
        QQuickView view(&engine, nullptr);
        auto* root = component.create();
        QVERIFY2(root != nullptr, qPrintable(component.errorString()));
        view.setResizeMode(QQuickView::SizeRootObjectToView);
        view.setContent({}, &component, root);
        view.resize(400, 44);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        QTest::mousePress(&view, Qt::LeftButton, {}, {100, 20});
        for (int x = 110; x <= 160; x += 10)
            QTest::mouseMove(&view, {x, 20});
        QTRY_COMPARE(root->property("moves").toInt(), 1);
        linux_move_resize::pressed(&view);
        linux_move_resize::endPress();
        QCoreApplication::processEvents();
        QTest::qWait(QGuiApplication::styleHints()->mouseDoubleClickInterval() + 50);
        QTest::mouseDClick(&view, Qt::LeftButton, {}, {200, 20});
        QTRY_COMPARE(root->property("doubles").toInt(), 1);
        QCOMPARE(root->property("moves").toInt(), 1);
    }

    void aScrollBarAtTheEdgeKeepsItsHandle() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.resize(1000, 640);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QScrollBar bar(Qt::Vertical, &window);
        bar.setRange(0, 100);
        bar.setGeometry(window.width() - 10, 200, 10, 300);
        bar.show();
        bar.raise();
        const auto cursorAt = [&window](const int fromRight) {
            QTest::mouseMove(window.windowHandle(), {window.width() - 1 - fromRight, 350});
            QCoreApplication::processEvents();
            const auto* cursor = QGuiApplication::overrideCursor();
            return cursor != nullptr ? cursor->shape() : Qt::ArrowCursor;
        };
        QCOMPARE(cursorAt(1), Qt::SizeHorCursor);
        QCOMPARE(cursorAt(2), Qt::ArrowCursor);
        QCOMPARE(cursorAt(4), Qt::ArrowCursor);
        // Nothing to scroll: the edge has its whole depth.
        bar.setRange(0, 0);
        QCOMPARE(cursorAt(3), Qt::SizeHorCursor);
    }

    void inactiveWindowQuietsItsButtons() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto* buttons = captions(window);
        QVERIFY(buttons);
        QTRY_VERIFY(buttons->isVisible());
        const auto picture = [buttons] { return buttons->grab().toImage(); };
        QCoreApplication::processEvents();
        const QImage active = picture();
        QWidget other;
        other.show();
        other.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&other));
        QTRY_VERIFY(picture() != active);
        window.activateWindow();
        QTRY_COMPARE(picture(), active);
        // Maximized, the middle button restores.
        window.showMaximized();
        QTRY_COMPARE(buttons->maximizeButton()->accessibleName(), QStringLiteral("Restore"));
        window.showNormal();
        QTRY_COMPARE(buttons->maximizeButton()->accessibleName(), QStringLiteral("Maximize"));
    }

    void kwinSettingIsFollowedWhileOpen() {
        QTemporaryDir config;
        QVERIFY(config.isValid());
        qputenv("XDG_CONFIG_HOME", config.path().toUtf8());
        qputenv("XDG_CONFIG_DIRS", config.filePath(QStringLiteral("none")).toUtf8());
        qputenv("XDG_CURRENT_DESKTOP", "KDE");
        LinuxButtonSettings settings(nullptr);
        QCOMPARE(settings.layout(), WindowButtonLayout::standard());
        const QString file = config.filePath(QStringLiteral("kwinrc"));
        // The file's arrival, then two saves that replace it.
        writeKWin(file, "X");
        QTRY_COMPARE(settings.layout().right, QList<Kind>{Kind::Close});
        writeKWin(file, "XA");
        QTRY_COMPARE(settings.layout().right, (QList<Kind>{Kind::Close, Kind::Maximize}));
        writeKWin(file, "IAX");
        QTRY_COMPARE(settings.layout(), WindowButtonLayout::standard());
    }

    void gnomeSettingIsFollowedWhileOpen() {
        if (bus_.state() != QProcess::Running)
            QSKIP("dbus-daemon is not installed");
        auto bus = QDBusConnection::sessionBus();
        SettingsPortal portal;
        QVERIFY(bus.registerService(QStringLiteral("org.freedesktop.portal.Desktop")));
        QVERIFY(bus.registerObject(QStringLiteral("/org/freedesktop/portal/desktop"), &portal,
                                   QDBusConnection::ExportAllSlots |
                                       QDBusConnection::ExportAllSignals));
        qputenv("XDG_CURRENT_DESKTOP", "ubuntu:GNOME");
        LinuxButtonSettings settings(nullptr);
        QTRY_COMPARE(settings.layout(), (WindowButtonLayout{{}, {Kind::Close}}));
        portal.change(QStringLiteral("close,minimize:maximize"));
        QTRY_COMPARE(settings.layout(),
                     (WindowButtonLayout{{Kind::Close, Kind::Minimize}, {Kind::Maximize}}));
        bus.unregisterObject(QStringLiteral("/org/freedesktop/portal/desktop"));
        bus.unregisterService(QStringLiteral("org.freedesktop.portal.Desktop"));
    }

    void anotherDesktopGetsTheStandardButtons() {
        qputenv("XDG_CURRENT_DESKTOP", "XFCE");
        const LinuxButtonSettings settings(nullptr);
        QCOMPARE(settings.layout(), WindowButtonLayout::standard());
    }
};

QTEST_MAIN(LinuxTitleBarTest)
#include "LinuxTitleBarTest.moc"
