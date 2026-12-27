// What costs a window-sized graphics surface. macOS gives every native child window its own
// swap chain of up to three buffers, each as large as the widget, and keeps it until the widget
// is destroyed: at 2056x1198 points and 2x that is 113 MB for one dialog that only hides, or for
// one page that turned native. So a dialog must be gone once it finishes, and the pages that hold
// a window container must stay without a native window. Run with QT_QPA_PLATFORM=offscreen.
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoStyle.h"
#include "SidebarDestinations.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/ConversationChangesPane.h"
#include "agent/WorkReportPane.h"
#include "app/ApplicationAttributes.h"
#include "app/AtlasBuilderTab.h"
#include "app/MainWindow.h"
#include "atlas/AtlasTab.h"
#include "daemon/TestSettings.h"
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

#include <QApplication>
#include <QJsonArray>
#include <QPointer>
#include <QQuickView>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QVBoxLayout>
#include <QtTest>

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
};

int main(int argc, char** argv) {
    faifocode::applyApplicationAttributes();
    QApplication app(argc, argv);
    WindowSurfacesTest test;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&test, argc, argv);
}
#include "WindowSurfacesTest.moc"
