// What costs a window-sized graphics surface. macOS gives every native child window its own
// swap chain of up to three buffers, each as large as the widget, and keeps it until the widget
// is destroyed: at 2056x1198 points and 2x that is 113 MB for one dialog that only hides, or for
// one page that turned native. So a dialog must be gone once it finishes, and the pages that hold
// a window container must stay without a native window. Run with QT_QPA_PLATFORM=offscreen.
//
// Started as `<this test> serve ... --port <port>`, it stands in for the KetAtlas CLI.
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoStyle.h"
#include "SidebarDestinations.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/ConversationChangesPane.h"
#include "agent/WorkReportPane.h"
#include "app/ApplicationAttributes.h"
#include "app/AtlasBuilderTab.h"
#include "app/AtlasConversationPanel.h"
#include "app/MainWindow.h"
#include "atlas/AtlasTab.h"
#include "daemon/TestSettings.h"
#include "teams/SidebarAgentChangeDialog.h"
#include "teams/SidebarBulkActions.h"
#include "teams/TeamAgentDialog.h"
#include "teams/TeamDialogs.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamMenus.h"
#include "teams/TeamProviderDialog.h"
#include "teams/TeamTaskDialog.h"
#include "teams/TeamTurnBudget.h"
#include "ui/AboutDialog.h"
#include "ui/Theme.h"
#include "workspace/ActivityBar.h"
#include "workspace/AtlasIndex.h"

#include <QAbstractButton>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QPointer>
#include <QQuickView>
#include <QScopeGuard>
#include <QSet>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QVBoxLayout>
#include <QWebView>
#include <QtTest>
#include <QtWebView>

#include <cstdio>
#include <functional>
#include <memory>

using namespace faifocode;

namespace {

const QVariantList models{QVariantMap{{"provider", "claude"},
                                      {"model", "claude-opus-5"},
                                      {"displayName", "Claude Opus 5"},
                                      {"isDefault", true}}};

QJsonObject team() {
    const auto member = [](const char* session, const char* role, const char* name) {
        return QJsonObject{{"session_id", session},
                           {"role", role},
                           {"name", name},
                           {"provider", "claude"},
                           {"state", "idle"}};
    };
    return {{"id", "7"},
            {"name", "Shop"},
            {"repository", "/work/shop"},
            {"merge_policy", "leader"},
            {"turn_budget", 60},
            {"members",
             QJsonArray{member("lead", "leader", "Lead"), member("dev1", "developer", "Dev 1")}},
            {"tasks",
             QJsonArray{QJsonObject{
                 {"id", "T-1"}, {"title", "Pay"}, {"state", "in_progress"}, {"owner", "dev1"}}}},
            {"decisions", QJsonArray{}},
            {"revision", 1}};
}

// The widgets inside `window` that own a native window of about its size.
QStringList largeNativeWidgets(const QWidget& window) {
    QStringList found;
    const auto widgets = window.findChildren<QWidget*>();
    for (const QWidget* widget : widgets)
        if (!widget->isWindow() && widget->internalWinId() != 0 &&
            widget->width() * widget->height() * 2 > window.width() * window.height())
            found.append(QStringLiteral("%1#%2").arg(
                QLatin1String(widget->metaObject()->className()), widget->objectName()));
    return found;
}

// The windows shown over `view` in the same top-level window; any of them would hide it.
QStringList windowsOver(const QQuickView& view) {
    QStringList found;
    const auto siblings = view.parent()->findChildren<QWindow*>(Qt::FindDirectChildrenOnly);
    for (const QWindow* sibling : siblings)
        if (sibling != &view && sibling->isVisible() &&
            sibling->geometry().intersects(view.geometry()))
            found.append(QStringLiteral("%1#%2").arg(
                QLatin1String(sibling->metaObject()->className()), sibling->objectName()));
    return found;
}

// How many colours the view draws; a blank page has one or two.
qsizetype drawnColours(QQuickView& view) {
    const QImage image = view.grabWindow();
    QSet<QRgb> colours;
    for (int y = 0; y < image.height(); y += 3)
        for (int x = 0; x < image.width(); x += 3)
            colours.insert(image.pixel(x, y));
    return colours.size();
}

// What the Atlas page needs of `ketatlas serve`: the address on the asked port, and a page there
// that has the viewer's object.
int serveAtlas(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const auto arguments = QCoreApplication::arguments();
    const auto port = arguments.value(arguments.indexOf(QStringLiteral("--port")) + 1).toUShort();
    QTcpServer server;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&server] {
        auto* socket = server.nextPendingConnection();
        QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket] {
            if (!socket->readAll().contains("\r\n\r\n"))
                return;
            const QByteArray page = "<h1>Sample</h1><script>window.atlas={getState:()=>({})}"
                                    "</script>";
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nConnection: close\r\n"
                          "Content-Length: " +
                          QByteArray::number(page.size()) + "\r\n\r\n" + page);
            socket->disconnectFromHost();
        });
    });
    if (!server.listen(QHostAddress::LocalHost, port))
        return 1;
    std::printf("KetAtlas: http://127.0.0.1:%d\n", port);
    std::fflush(stdout);
    return QCoreApplication::exec();
}

using Present = std::function<faifo::Dialog*(QWidget*, TeamDirectory*)>;

} // namespace

Q_DECLARE_METATYPE(Present)

class WindowSurfacesTest final : public QObject {
    Q_OBJECT

    std::unique_ptr<TeamDirectory> teams_;

  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        isolateTestSettings("WindowSurfacesTest");
        faifo::Style::install(*qApp);
    }

    void init() {
        teams_ = std::make_unique<TeamDirectory>();
        teams_->setTransport(
            [](const QString& request, const QJsonObject&, TeamDirectory::Reply reply) {
                if (request == QStringLiteral("team.list"))
                    reply({{"ok", true}, {"teams", QJsonArray{team()}}}, {});
                else
                    reply({{"ok", true}, {"team", team()}}, {});
            });
        teams_->setAvailable(true);
        QTRY_VERIFY(teams_->team("7"));
    }

    void aFinishedDialogLeavesNoNativeWindow_data() {
        QTest::addColumn<Present>("present");
        const auto row = [](const char* name, Present present) { QTest::newRow(name) << present; };
        row("task", [](QWidget* window, TeamDirectory* teams) {
            return TeamTaskDialog::present(window, teams, "7", "T-1");
        });
        row("turn budget", [](QWidget* window, TeamDirectory* teams) {
            return TeamTurnBudgetForm::present(window, teams, team());
        });
        row("provider", [](QWidget* window, TeamDirectory* teams) {
            return TeamProviderForm::present(window, teams, team(), models);
        });
        row("add member", [](QWidget* window, TeamDirectory* teams) {
            return AddMemberForm::present(window, teams, team(), models);
        });
        row("model", [](QWidget* window, TeamDirectory*) {
            return TeamAgentChooser::present(window, "Leader", models, {}, {},
                                             [](const TeamAgent&) {});
        });
        row("change agent", [](QWidget* window, TeamDirectory* teams) {
            return SidebarAgentChangeForm::present(window, {.teams = teams}, {}, models);
        });
        row("delete team", [](QWidget* window, TeamDirectory*) {
            return teamDeleteConfirmation(window, team(), {});
        });
        row("leave team", [](QWidget* window, TeamDirectory*) {
            return teamLeaveConfirmation(window, team(), "Dev 1");
        });
        row("kept worktrees", [](QWidget* window, TeamDirectory*) {
            const QJsonObject kept{{"path", "/work/a"}, {"reason", "has changes"}};
            return teamKeptWorktrees(window,
                                     {{"worktrees", QJsonObject{{"kept", QJsonArray{kept}}}}});
        });
        row("bulk action", [](QWidget* window, TeamDirectory*) {
            BulkPlan plan;
            plan.archive.emplaceBack("/work/a", "1");
            return bulkActionConfirmation(window, BulkAction::Archive, plan);
        });
        row("about", [](QWidget* window, TeamDirectory*) {
            showAboutDialog(window, BrandLockup::Edition::Pro);
            return window->findChild<faifo::Dialog*>("aboutDialog");
        });
    }

    void aFinishedDialogLeavesNoNativeWindow() {
        QFETCH(const Present, present);
        // As in the app: a conversation in a window container beside the dialog.
        QWidget window;
        window.resize(1280, 900);
        auto* layout = new QVBoxLayout(&window);
        layout->addWidget(QWidget::createWindowContainer(new QQuickView, &window));
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        for (const bool accepted : {true, false}) {
            QPointer<faifo::Dialog> dialog = present(&window, teams_.get());
            QVERIFY(dialog);
            if (!dialog->isVisible())
                dialog->open();
            QCOMPARE(largeNativeWidgets(window).size(), 1); // It covers the window, natively.
            accepted ? dialog->accept() : dialog->reject();
            QTRY_VERIFY2(!dialog, "the finished dialog is still there");
            QCOMPARE(largeNativeWidgets(window), QStringList{});
        }
    }

    // A window container makes its ancestors native once it is native itself, or below a scroll
    // area; each of them would then get buffers of its own.
    void thePagesAroundContainersStayWithoutANativeWindow() {
        QWidget window;
        window.resize(1280, 900);
        auto* layout = new QVBoxLayout(&window);
        layout->setContentsMargins(0, 0, 0, 0);
        auto* page = new QWidget(&window);
        auto* pageLayout = new QVBoxLayout(page);
        layout->addWidget(page);
        window.show();
        AtlasIndex index;
        for (QWidget* pane : std::initializer_list<QWidget*>{
                 new AgentWorkspaceView(page), new WorkReportPane(page),
                 new ConversationChangesPane(page), new AtlasTab(&index, page)}) {
            pageLayout->addWidget(pane);
            pane->show();
            QCoreApplication::processEvents();
            QVERIFY2(largeNativeWidgets(window).isEmpty(),
                     qPrintable(largeNativeWidgets(window).join(", ")));
            delete pane;
        }
    }

    void theMainWindowHasNoLargeNativeWidget() {
        ThemeManager theme(*qApp);
        QTemporaryDir workspace;
        MainWindow window(theme);
        window.openFolder(workspace.path());
        window.resize(1440, 900);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* bar = window.findChild<ActivityBar*>();
        QVERIFY(bar && sidebar_destinations::openAgentWorkspace(*bar));
        auto* conversation = window.findChild<AgentWorkspaceView*>();
        QTRY_VERIFY(conversation && conversation->isVisible());
        QCOMPARE(largeNativeWidgets(window), QStringList{});
        window.resize(1200, 800);
        theme.setInterfaceScale(14, 125);
        const auto restore = qScopeGuard([&theme] { theme.setInterfaceScale(14, 100); });
        QCoreApplication::processEvents();
        QCOMPARE(largeNativeWidgets(window), QStringList{});
    }

    // The Atlas page makes its window container only once the viewer answers, beside a chat that
    // is native on purpose. Neither may turn the pages around them native, and the conversation
    // must come back after them. Without QT_QPA_PLATFORM=offscreen the page must also load.
    void aLoadedAtlasLeavesNoLargeNativeWidget() {
#ifndef Q_OS_MACOS
        QSKIP("The buffers are those of macOS; elsewhere the web view may need a display.");
#endif
        const auto cli = qgetenv("FAIFOCODE_KETATLAS_CLI");
        qputenv("FAIFOCODE_KETATLAS_CLI", QCoreApplication::applicationFilePath().toUtf8());
        const auto restore = qScopeGuard([&cli] {
            cli.isNull() ? qunsetenv("FAIFOCODE_KETATLAS_CLI")
                         : qputenv("FAIFOCODE_KETATLAS_CLI", cli);
        });
        QTemporaryDir workspace;
        QVERIFY(QDir(workspace.path()).mkdir("sample.ketatlas"));
        QFile atlas(workspace.filePath("sample.ketatlas/atlas.json"));
        QVERIFY(atlas.open(QIODevice::WriteOnly));
        atlas.write(R"({"version":1,"title":"Sample","screens":[],)"
                    R"("flows":[{"id":"primary","title":"Primary flow"}]})");
        atlas.close();
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(workspace.path());
        window.resize(1440, 900);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* bar = window.findChild<ActivityBar*>();
        QVERIFY(bar && sidebar_destinations::openAgentWorkspace(*bar));
        auto* conversation = window.findChild<AgentWorkspaceView*>();
        QTRY_VERIFY(conversation && conversation->isVisible());
        QTRY_VERIFY(drawnColours(*conversation->quickView()) > 10);
        const auto before = drawnColours(*conversation->quickView());

        conversation->requestProductNavigation(QStringLiteral("atlas"));
        auto* panel = window.findChild<AtlasConversationPanel*>("conversationAtlasPanel");
        QVERIFY(panel);
        QTRY_VERIFY(panel->findChild<QAbstractButton*>("conversationAtlasEdit"));
        panel->findChild<QAbstractButton*>("conversationAtlasEdit")->click();
        auto* preview = window.findChild<AtlasTab*>("atlasBuilderPreview");
        QVERIFY(preview && !conversation->isVisible());
        QSignalSpy loaded(preview, &AtlasTab::loaded);
        const auto webView = [] {
            QWebView* found = nullptr;
            for (auto* candidate : QGuiApplication::allWindows())
                if (auto* view = qobject_cast<QWebView*>(candidate))
                    found = view;
            return found;
        };
        QTRY_VERIFY_WITH_TIMEOUT(webView(), 30000);
        auto* web = webView();
        // Offscreen has the container and its window, but no system view that could load a page.
        if (QGuiApplication::platformName() != QStringLiteral("offscreen"))
            QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 30000);
        QTRY_VERIFY(web->isVisible());
        QCOMPARE(web->parent(), window.windowHandle()); // No native widget in between.
        QCOMPARE(largeNativeWidgets(window), QStringList{});
        window.resize(1200, 800);
        QCoreApplication::processEvents();
        QCOMPARE(largeNativeWidgets(window), QStringList{});

        QVERIFY(sidebar_destinations::openAgentWorkspace(*bar));
        QTRY_VERIFY(conversation->isVisible() && !preview->isVisible());
        QTRY_VERIFY(conversation->quickView()->isVisible() && !web->isVisible());
        QCOMPARE(conversation->quickView()->parent(), window.windowHandle());
        QCOMPARE(largeNativeWidgets(window), QStringList{});
        QCOMPARE(windowsOver(*conversation->quickView()), QStringList{});
        QTRY_VERIFY(drawnColours(*conversation->quickView()) > before / 4);
    }
};

int main(int argc, char** argv) {
    if (argc > 1 && qstrcmp(argv[1], "serve") == 0)
        return serveAtlas(argc, argv);
    QtWebView::initialize();
    faifocode::applyApplicationAttributes();
    QApplication app(argc, argv);
    WindowSurfacesTest test;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&test, argc, argv);
}
#include "WindowSurfacesTest.moc"
