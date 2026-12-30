// SPDX-License-Identifier: MPL-2.0
// The whole path of browser_tab.view/1: a real faifoengine, a fake Codex that starts the real
// browser worker, a local page and the desktop's window. The test is the worker's MCP client, so
// it chooses what the agent does and when. AS numbers are those of
// specs/002-agent-browser-tab-watch/spec.md. It needs no provider quota.
#include "BrowserPath.h"

#include "browser/BrowserPageView.h"
#include "browser/BrowserPageWidgets.h"

#include "FaifoAppearance.h"
#include "FaifoDialog.h"

#include <QAbstractButton>
#include <QAction>
#include <QGuiApplication>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPointer>
#include <QQuickView>
#include <QSignalSpy>
#include <QTabBar>
#include <QTabWidget>
#include <QtTest>

using faifocode::browser::AgentPointer;
using faifocode::browser::BrowserPageView;
using namespace browser_path;

namespace {

const char* const typedText = "typed-secret-4f1c";

QList<BrowserPageView*> views(const faifocode::MainWindow& window) {
    return window.findChildren<BrowserPageView*>();
}

BrowserPageView* view(const faifocode::MainWindow& window, const QString& title) {
    for (auto* candidate : views(window))
        if (candidate->page().title == title)
            return candidate;
    return nullptr;
}

QTabWidget* tabsOf(const BrowserPageView* page) {
    for (QWidget* widget = page->parentWidget(); widget != nullptr; widget = widget->parentWidget())
        if (auto* tabs = qobject_cast<QTabWidget*>(widget))
            return tabs;
    return nullptr;
}

// The colour the tab shows at a point of the page.
QColor shown(BrowserPageView* page, const int x, const int y) {
    const QRect drawn = page->pictureRect();
    if (drawn.isEmpty() || page->page().viewport.width() <= 0)
        return {};
    const qreal scale = qreal(drawn.width()) / page->page().viewport.width();
    const QImage grabbed = page->grab().toImage();
    const qreal density = grabbed.devicePixelRatio();
    const QPoint point = (QPointF(drawn.topLeft()) + QPointF(x, y) * scale).toPoint() * density;
    return grabbed.rect().contains(point) ? grabbed.pixelColor(point) : QColor();
}

bool isNear(const QColor& colour, const QColor& expected) {
    return colour.isValid() && qAbs(colour.red() - expected.red()) < 40 &&
           qAbs(colour.green() - expected.green()) < 40 &&
           qAbs(colour.blue() - expected.blue()) < 40;
}

// The whole window in light and dark, to lay beside the mock.
void capture(faifocode::MainWindow& window, const QString& state) {
    const QString folder = qEnvironmentVariable("FAIFOCODE_BROWSER_TAB_CAPTURE_DIR");
    if (folder.isEmpty())
        return;
    auto& appearance = faifo::Appearance::instance();
    const auto mode = appearance.mode();
    for (const auto theme : {faifo::Appearance::Mode::Light, faifo::Appearance::Mode::Dark}) {
        appearance.setMode(theme);
        QTest::qWait(600);
        const bool dark = theme == faifo::Appearance::Mode::Dark;
        // grab() leaves out the Qt Quick content, which is drawn over it.
        QPixmap picture = window.grab();
        auto* agent = window.findChild<faifocode::AgentWorkspaceView*>();
        const auto* settings = window.findChild<faifo::Dialog*>(QStringLiteral("settingsModal"));
        if ((!settings || !settings->isVisible()) && agent != nullptr &&
            agent->quickView() != nullptr && agent->isVisible()) {
            QPainter painter(&picture);
            painter.drawImage(QRect(agent->mapTo(&window, QPoint()), agent->size()),
                              agent->quickView()->grabWindow());
        }
        QVERIFY(picture.save(
            QStringLiteral("%1/window-%2-%3.png").arg(folder, state, dark ? "dark" : "light")));
    }
    appearance.setMode(mode);
}

faifo::Dialog* openBrowserSettings(faifocode::MainWindow& window) {
    auto* settings = window.findChild<QAction*>(QStringLiteral("productSettingsAction"));
    if (!settings)
        return nullptr;
    settings->trigger();
    auto* modal = window.findChild<faifo::Dialog*>(QStringLiteral("settingsModal"));
    auto* navigation =
        modal ? modal->findChild<QListWidget*>(QStringLiteral("settingsWorkspaceNavigation"))
              : nullptr;
    if (!navigation)
        return nullptr;
    for (int index = 0; index < navigation->count(); ++index) {
        if (navigation->item(index)->data(Qt::UserRole).toString() == QStringLiteral("browser")) {
            navigation->setCurrentRow(index);
            return modal;
        }
    }
    return nullptr;
}

QRectF sceneRect(const QQuickItem* item) {
    return item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
}

void assertActionGeometry(const Path& path, qreal zoom, bool stacked) {
    const auto scaled = [zoom](int pixels) { return qRound(pixels * zoom); };
    for (const auto name : {"transcriptShowBrowser", "transcriptShowChrome"}) {
        QTRY_VERIFY(path.transcriptItem(name));
        QTRY_COMPARE(qRound(path.transcriptItem(name)->height()), scaled(22));
        const auto* button = path.transcriptItem(name);
        QCOMPARE(button->property("font").value<QFont>().pixelSize(), scaled(12));
        QCOMPARE(button->property("leftPadding").toReal(), scaled(8));
        QCOMPARE(button->property("rightPadding").toReal(), scaled(8));
        QVERIFY(button->property("hoverEnabled").toBool());
        QVERIFY(button->activeFocusOnTab());
    }
    const auto* browser = path.transcriptItem("transcriptShowBrowser");
    const auto* chrome = path.transcriptItem("transcriptShowChrome");
    QVERIFY(browser && chrome);
    auto* actions = browser->parentItem()->parentItem();
    QVERIFY(actions && actions->parentItem());
    QTRY_COMPARE(actions->property("stacked").toBool(), stacked);
    QTRY_VERIFY(!sceneRect(browser).intersects(sceneRect(chrome)));
    QList<QQuickItem*> row{actions->parentItem()};
    bool hasTitle = false;
    for (qsizetype index = 0; index < row.size(); ++index) {
        const auto* item = row.at(index);
        if (!item->isVisible())
            continue;
        row += item->childItems();
        if (item->objectName() != "transcriptActivityTitle" &&
            item->objectName() != "transcriptGroupSummary")
            continue;
        QVERIFY(sceneRect(item).width() > 0);
        QTRY_VERIFY(!sceneRect(item).intersects(sceneRect(browser)));
        QTRY_VERIFY(!sceneRect(item).intersects(sceneRect(chrome)));
        hasTitle = true;
    }
    QVERIFY(hasTitle);
}

} // namespace

class BrowserTabsEndToEndTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        const QString missing = Path::unavailable();
        if (!missing.isEmpty())
            QSKIP(qPrintable(missing));
    }

    void theAgentsPagesReachTheWindow() {
        Path path;
        QVERIFY(path.open());
        auto& window = *path.window;

        auto agent = path.startTurn();
        QVERIFY(agent != nullptr);
        const QString session =
            agent->tool("browser_create_session", {}).value("sessionId").toString();
        QVERIFY(!session.isEmpty());

        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        path.agentView()->requestChanges();
        QTabWidget* tabs = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(
            (tabs = window.findChild<QTabWidget*>(QStringLiteral("agentDetailTabs"))) != nullptr &&
                tabs->count() == 1,
            patience);
        QWidget* const changes = tabs->currentWidget();
        // The Changes view takes the keyboard once when it loads: wait for that, then type again.
        QTest::qWait(2000);
        auto* transcript = path.agentView()->quickView();
        transcript->requestActivate();
        QTRY_COMPARE(QGuiApplication::focusWindow(), static_cast<QWindow*>(transcript));
        path.agentView()->focusPrompt();
        auto* prompt = path.transcriptItem(QStringLiteral("agentPrompt"));
        QVERIFY(prompt);
        QTRY_COMPARE(transcript->activeFocusItem(), prompt);
        const QString first = agent->open(session, path.url("first"));
        QVERIFY(!first.isEmpty());
        // A page brings no tab by itself: Show Browser is offered, and clicking it does.
        QTRY_VERIFY_WITH_TIMEOUT(path.agentView()->browserOffered(), patience);
        QTest::qWait(500);
        QCOMPARE(views(window).size(), 0);
        QCOMPARE(tabs->count(), 1);
        QCOMPARE(tabs->currentWidget(), changes);
        QCOMPARE(QGuiApplication::focusWindow(), static_cast<QWindow*>(transcript));
        QCOMPARE(transcript->activeFocusItem(), prompt);
        QVERIFY(path.showBrowser());
        QTRY_COMPARE_WITH_TIMEOUT(views(window).size(), 1, patience);
        BrowserPageView* one = nullptr;
        // The tab can be there before the page's title is.
        QTRY_VERIFY_WITH_TIMEOUT(
            (one = view(window, QStringLiteral("marker-title first"))) != nullptr, patience);
        QCOMPARE(tabsOf(one), tabs);
        QCOMPARE(tabs->currentWidget(), one);
        QVERIFY(tabs->tabText(tabs->indexOf(one)).startsWith(QStringLiteral("marker-title")));
        QVERIFY(tabs->tabToolTip(tabs->indexOf(one)).contains(path.url("first")));
        // AS-001: the tab in front has the live picture.
        QTRY_VERIFY_WITH_TIMEOUT(one->hasPicture(), patience);

        // AS-002: a change is shown, and the last picture is the page's final state.
        QTRY_VERIFY_WITH_TIMEOUT(isNear(shown(one, 900, 500), Qt::red), patience);

        // AS-003: the agent's own pointer, with the provider's name and the action, never the text.
        const QJsonObject observed = agent->tool(
            "browser_observe", {{"sessionId", session}, {"pageId", first}, {"detail", "full"}});
        const QString button = nodeRef(observed, "button");
        const QString field = nodeRef(observed, "textbox");
        QVERIFY(!button.isEmpty() && !field.isEmpty());
        auto* pointer = static_cast<AgentPointer*>(one->findChild<QWidget*>("browserPointer"));
        QVERIFY(pointer != nullptr);
        agent->tool("browser_act",
                    {{"sessionId", session},
                     {"pageId", first},
                     {"expectedSnapshotId", observed.value("snapshotId")},
                     {"action", QJsonObject{{"type", "click"},
                                            {"target", QJsonObject{{"nodeRef", button}}}}}});
        QTRY_COMPARE_WITH_TIMEOUT(pointer->text(), QStringLiteral("Codex · Click"), patience);
        QVERIFY(pointer->isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(isNear(shown(one, 900, 500), Qt::green), patience);
        capture(window, QStringLiteral("live"));
        const QJsonObject again = agent->tool(
            "browser_observe", {{"sessionId", session}, {"pageId", first}, {"detail", "full"}});
        agent->tool(
            "browser_act",
            {{"sessionId", session},
             {"pageId", first},
             {"expectedSnapshotId", again.value("snapshotId")},
             {"action", QJsonObject{{"type", "fill"},
                                    {"target", QJsonObject{{"nodeRef", nodeRef(again, "textbox")}}},
                                    {"value", typedText}}}});
        QTRY_COMPARE_WITH_TIMEOUT(pointer->text(), QStringLiteral("Codex · Type"), patience);
        for (const auto* label : window.findChildren<QLabel*>())
            QVERIFY(!label->text().contains(typedText) &&
                    !label->accessibleName().contains(typedText));

        // The user's earlier transcript click can move focus into Qt Quick. A page that
        // opens by itself must preserve the focus as it is now.
        const auto* typing = QApplication::focusWidget();
        const QString second = agent->open(session, path.url("second"));
        QVERIFY(!second.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(path.agentView()->browserOffered(), patience);
        QCOMPARE(views(window).size(), 1);
        QCOMPARE(tabs->currentWidget(), one);
        QCOMPARE(QApplication::focusWidget(), typing);
        QTRY_VERIFY_WITH_TIMEOUT(path.transcriptItem("transcriptShowBrowser") != nullptr, patience);
        capture(window, QStringLiteral("offered"));
        QVERIFY(path.showBrowser());
        QTRY_COMPARE_WITH_TIMEOUT(views(window).size(), 2, patience);
        BrowserPageView* two = nullptr;
        // The tab can be there before the page's title is.
        QTRY_VERIFY_WITH_TIMEOUT(
            (two = view(window, QStringLiteral("marker-title second"))) != nullptr, patience);
        QTRY_COMPARE_WITH_TIMEOUT(tabs->currentWidget(), static_cast<QWidget*>(two), patience);
        QTRY_VERIFY_WITH_TIMEOUT(two->hasPicture(), patience);

        // AS-005: a page that closes leaves the tab in front with its last picture and the reason;
        // the next page takes its place.
        agent->tool("browser_close_page", {{"sessionId", session}, {"pageId", second}});
        QTRY_VERIFY_WITH_TIMEOUT(two->isOver(), patience);
        QVERIFY(two->hasPicture());
        QCOMPARE(tabs->currentWidget(), two);
        const QString third = agent->open(session, path.url("third"));
        QTRY_COMPARE_WITH_TIMEOUT(two->page().id, third, patience);
        QVERIFY(!two->isOver());
        QCOMPARE(views(window).size(), 2);
        // The turn's pages end: the tab in front stays, the other one goes.
        QTRY_VERIFY_WITH_TIMEOUT(two->hasPicture(), patience);
        agent->tool("browser_close_all_sessions", {});
        QTRY_VERIFY_WITH_TIMEOUT(two->isOver(), patience);
        QTRY_COMPARE_WITH_TIMEOUT(views(window).size(), 1, patience);
        capture(window, QStringLiteral("over"));

        // The browser exits: the same for a page it still had.
        const QString session2 =
            agent->tool("browser_create_session", {}).value("sessionId").toString();
        const QString fourth = agent->open(session2, path.url("fourth"));
        QTRY_COMPARE_WITH_TIMEOUT(two->page().id, fourth, patience);
        QTRY_VERIFY_WITH_TIMEOUT(two->hasPicture(), patience);
        QVERIFY(path.endTurn(agent));
        QTRY_VERIFY_WITH_TIMEOUT(two->isOver(), patience);

        // AS-006: the user closes the last tab; no page brings one back, also in a new turn,
        // Show Browser does.
        agent = path.startTurn();
        QVERIFY(agent != nullptr);
        const QString session3 =
            agent->tool("browser_create_session", {}).value("sessionId").toString();
        const QString fifth = agent->open(session3, path.url("fifth"));
        QTRY_COMPARE_WITH_TIMEOUT(two->page().id, fifth, patience);
        QVERIFY(!agent->open(session3, path.url("later-turn")).isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(path.agentView()->browserOffered(), patience);
        QCOMPARE(views(window).size(), 1);
        QCOMPARE(tabs->currentWidget(), two);
        emit tabs->tabCloseRequested(tabs->indexOf(two));
        QTRY_COMPARE_WITH_TIMEOUT(views(window).size(), 0, patience);
        QVERIFY(path.endTurn(agent));
        // The next turn starts with nothing offered, so the offer below is for its own page.
        QTRY_VERIFY_WITH_TIMEOUT(!path.agentView()->browserOffered(), patience);
        agent = path.startTurn();
        QVERIFY(agent != nullptr);
        const QString session4 =
            agent->tool("browser_create_session", {}).value("sessionId").toString();
        const QString sixth = agent->open(session4, path.url("sixth"));
        QVERIFY(!sixth.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(path.agentView()->browserOffered(), patience);
        QTest::qWait(500);
        QCOMPARE(views(window).size(), 0);
        const QString seventh = agent->open(session4, path.url("seventh"));
        QVERIFY(!seventh.isEmpty());
        QTest::qWait(500);
        QCOMPARE(views(window).size(), 0);
        QVERIFY(path.showBrowser());
        QTRY_COMPARE_WITH_TIMEOUT(views(window).size(), 1, patience);
        QCOMPARE(views(window).constFirst()->pageId(), seventh);

        // AS-006, the hidden pane: a new page does not open it, Show Browser does.
        tabs = tabsOf(views(window).constFirst());
        auto* hide = window.findChild<QAbstractButton*>(QStringLiteral("agentDetailHidePane"));
        QVERIFY(tabs != nullptr && hide != nullptr);
        hide->click();
        QTRY_VERIFY_WITH_TIMEOUT(!tabs->isVisible(), patience);
        QVERIFY(!agent->open(session4, path.url("eighth")).isEmpty());
        QTest::qWait(500);
        QVERIFY(!tabs->isVisible());
        QCOMPARE(views(window).size(), 1);
        QVERIFY(path.showBrowser());
        QTRY_VERIFY_WITH_TIMEOUT(tabs->isVisible(), patience);
        QTRY_COMPARE_WITH_TIMEOUT(views(window).size(), 2, patience);

        QVERIFY(path.endTurn(agent));
        // SC-003 and nothing left behind.
        QVERIFY(path.close());
        QVERIFY2(path.foundInDaemonFiles(
                         {"marker-title", "marker-address", "marker-content", typedText, "/9j/"})
                     .isEmpty(),
                 qPrintable(path.foundInDaemonFiles(
                     {"marker-title", "marker-address", "marker-content", typedText, "/9j/"})));
        QTRY_VERIFY2_WITH_TIMEOUT(path.leftovers().isEmpty(), qPrintable(path.leftovers()),
                                  patience);
    }

    void chromeSettingReachesTheWorker_data() {
        QTest::addColumn<bool>("window");
        QTest::newRow("fallback") << false;
        QTest::newRow("window") << true;
    }

    void chromeSettingReachesTheWorker() {
        QFETCH(bool, window);
        Path path;
        QVERIFY(path.open(QSize(1140, 780), window ? QString{} : QStringLiteral("playwright")));
        auto* modal = openBrowserSettings(*path.window);
        QVERIFY(modal);
        auto* chrome = modal->findChild<QAbstractButton*>(QStringLiteral("browserChromeSetting"));
        QVERIFY(chrome && chrome->isVisible() && !chrome->isChecked());
        if (window)
            capture(*path.window, QStringLiteral("settings-chrome-off"));
        QTest::mouseClick(chrome, Qt::LeftButton);
        QVERIFY(faifocode::browser_tools::loadSettings().openChromeWindow);
        if (window)
            capture(*path.window, QStringLiteral("settings-chrome-on"));
        const QPointer<faifo::Dialog> closedSettings(modal);
        modal->reject();
        QTRY_VERIFY(!closedSettings || !closedSettings->isVisible());

        auto agent = path.startTurn();
        QVERIFY(agent);
        const auto session = agent->tool("browser_create_session", {});
        const QString sessionId = session.value("sessionId").toString();
        QVERIFY(!sessionId.isEmpty());
        const auto mode = session.value("window").toObject();
        if (window && mode.value("mode") != QJsonValue("window") &&
            qEnvironmentVariableIsEmpty("FAIFOCODE_TEST_REQUIRE_BROWSER_WINDOW")) {
            const QString reason = mode.value("fallback_reason").toString();
            QSKIP(
                qPrintable(QStringLiteral("This host could not open a native browser window (%1).")
                               .arg(reason)));
        }
        QCOMPARE(mode.value("mode").toString(), window ? "window" : "headless");
        const QString pageId = agent->open(sessionId, path.url("chrome"));
        QVERIFY(!pageId.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(path.agentView()->browserOffered(), patience);

        if (!window) {
            QVERIFY(path.agentView()->chromePageId().isEmpty());
            QVERIFY(path.transcriptItem("transcriptShowChrome") == nullptr);
            modal = openBrowserSettings(*path.window);
            QVERIFY(modal);
            const QString reason = mode.value("fallback_reason").toString();
            QVERIFY(reason == "no-window-engine" || reason == "no-display");
            const auto hasReason = [modal] {
                for (const auto* label : modal->findChildren<QLabel*>())
                    if (label->isVisible() && label->text().contains("without a window"))
                        return true;
                return false;
            };
            QTRY_VERIFY(hasReason());
            capture(*path.window, QStringLiteral("settings-chrome-fallback"));
            modal->reject();
            QVERIFY(path.endTurn(agent));
            return;
        }

        QTRY_COMPARE_WITH_TIMEOUT(path.agentView()->chromePageId(), pageId, patience);
        assertActionGeometry(path, 1.0, false);
        if (QTest::currentTestFailed())
            return;
        capture(*path.window, QStringLiteral("offered-chrome"));

        auto& appearance = faifo::Appearance::instance();
        const auto oldMode = appearance.mode();
        const int oldWidth = path.agentView()->conversationWidth();
        appearance.setMode(faifo::Appearance::Mode::Dark);
        appearance.setZoom(1.25);
        path.agentView()->setConversationWidth(300);
        assertActionGeometry(path, 1.25, true);
        if (QTest::currentTestFailed())
            return;
        capture(*path.window, QStringLiteral("offered-chrome-narrow"));
        path.agentView()->setConversationWidth(oldWidth);
        appearance.setZoom(1.0);
        appearance.setMode(oldMode);

        QVERIFY(path.showBrowser());
        QPointer<BrowserPageView> pageView;
        const auto previewReady = [&] {
            pageView = view(*path.window, QStringLiteral("marker-title chrome"));
            return pageView && pageView->hasPicture();
        };
        QTRY_VERIFY_WITH_TIMEOUT(previewReady(), patience);
        QCOMPARE(pageView->page().id, pageId);
        QVERIFY(pageView->page().windowed);
        QTRY_VERIFY(!path.agentView()->browserOffered());
        const auto observed = agent->tool(
            "browser_observe", {{"sessionId", sessionId}, {"pageId", pageId}, {"detail", "full"}});
        QVERIFY(!observed.isEmpty());
        const QJsonObject actionResult = agent->tool(
            "browser_act",
            {{"sessionId", sessionId},
             {"pageId", pageId},
             {"expectedSnapshotId", observed.value("snapshotId")},
             {"action",
              QJsonObject{{"type", "click"},
                          {"target", QJsonObject{{"nodeRef", nodeRef(observed, "button")}}}}}});
        QVERIFY(!actionResult.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(pageView && isNear(shown(pageView, 900, 500), Qt::green),
                                 patience);
        auto* pointer = pageView->findChild<QWidget*>("browserPointer");
        QVERIFY(pointer && !pointer->isVisible());
        capture(*path.window, QStringLiteral("preview-chrome"));

        QSignalSpy clicks(path.agentView(), &faifocode::AgentWorkspaceView::showChromeRequested);
        auto* transcript = path.agentView()->quickView();
        // Request focus only on the window that will receive the key. A separate activation of
        // the main window can arrive after the transcript has focus and cancel the button press.
        QGuiApplication::sync();
        if (QGuiApplication::focusWindow() != transcript)
            transcript->requestActivate();
        const auto transcriptHasNativeFocus = [transcript] {
            QGuiApplication::sync();
            return QGuiApplication::focusWindow() == transcript;
        };
        QTRY_VERIFY(transcriptHasNativeFocus());
        const QPointer<QQuickItem> action = path.transcriptItem("transcriptShowChrome");
        QVERIFY(action);
        action->forceActiveFocus(Qt::TabFocusReason);
        QTRY_COMPARE(transcript->activeFocusItem(), action.data());
        // QtTest processes window and model events after the press, as it would for a held key.
        QTest::keyPress(transcript, Qt::Key_Space);
        QCOMPARE(QGuiApplication::focusWindow(), static_cast<QWindow*>(transcript));
        QVERIFY(action && action->property("pressed").toBool());
        QCOMPARE(clicks.size(), 0);
        QTest::keyRelease(transcript, Qt::Key_Space);
        QTRY_COMPARE(clicks.size(), 1);
        QCOMPARE(clicks.first().first().toString(), pageId);
        auto* browserTabs = tabsOf(pageView);
        QVERIFY(browserTabs);
        QCOMPARE(browserTabs->currentWidget(), pageView.data());
        QCOMPARE(views(*path.window).size(), 1);
        agent->tool("browser_close_page", {{"sessionId", sessionId}, {"pageId", pageId}});
        QTRY_VERIFY_WITH_TIMEOUT(path.agentView()->chromePageId().isEmpty(), patience);
        QTRY_VERIFY(path.transcriptItem("transcriptShowChrome") == nullptr);
        QVERIFY(path.endTurn(agent));
    }
};

QTEST_MAIN(BrowserTabsEndToEndTest)
#include "BrowserTabsEndToEndTest.moc"
