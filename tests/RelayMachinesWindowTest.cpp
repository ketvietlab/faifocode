// specs/003: machines reached through the Relay in the app's window. The machines are
// stand-ins: no relay, no provider. Run with QT_QPA_PLATFORM=offscreen.
#include "FakeMachineBackend.h"
#include "MachineHosts.h"
#include "MachineShell.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "editor/EditorWidget.h"
#include "app/RepositoryRouter.h"
#ifdef Q_OS_UNIX
#include "app/AppInstance.h"
#endif
#include "attention/AttentionPage.h"
#include "daemon/FakeSshLink.h"
#include "machine/MachineWorkspaceView.h"
#include "ssh/SshMachineStore.h"
#include "ui/Theme.h"
#include "workspace/SidebarMachineHeader.h"
#include "workspace/SidebarSections.h"
#include <QQuickItem>
#include <QQuickView>

#include <QAbstractButton>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QLabel>
#include <QLocalSocket>
#include <QPlainTextEdit>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using namespace faifocode;
using namespace faifocode::remote::ssh;
using faifocode::remote::ssh::testing::FakeDaemon;
using faifocode::remote::ssh::testing::FakeLink;
using faifocode::test::FakeMachineBackend;

namespace {

// A Relay link over a stand-in backend that is reachable at once.
class StandInRelayLink final : public LinuxRelayLink {
  public:
    explicit StandInRelayLink(FakeMachineBackend* backend) : backend_(backend) {
        backend->setParent(this);
    }
    remote::MachineBackend* backend() override { return backend_; }
    void connectToRelay() override { backend_->setState(test::State::Connected); }
    void disconnectFromRelay() override {
        backend_->setState(test::State::Offline, QStringLiteral("Disconnected."));
    }
    void endRelayAccess() override { disconnectFromRelay(); }
    [[nodiscard]] int pendingCommands() const override { return 0; }

  private:
    FakeMachineBackend* backend_;
};

SidebarSection sectionOf(const DesktopWindow& window, const QString& id) {
    for (const SidebarSection& section : window.sidebar()->sections()->sections())
        if (section.id == id)
            return section;
    return {};
}

QStringList sectionIds(const DesktopWindow& window) {
    QStringList ids;
    for (const SidebarSection& section : window.sidebar()->sections()->sections())
        ids.append(section.id);
    return ids;
}

// The machine of every row marked as the open conversation, across the whole sidebar.
QStringList selectedRows(const DesktopWindow& window) {
    QStringList machines;
    for (const QString& id : sectionIds(window))
        if (const auto* list = window.sidebar()->sections()->list(id))
            for (const auto* row : list->findChildren<faifo::SidebarRow*>())
                if (row->property("selectedConversation").toBool() && row->isVisibleTo(list))
                    machines.append(id);
    return machines;
}

// One listed conversation in `path` and its empty history, as a stand-in engine names them.
void serveConversation(FakeDaemon& daemon, const QString& session, const QString& path) {
    daemon.takes = [path](QLocalSocket* socket, const QJsonObject& request) {
        if (request.value("message_type").toString() != "workspace.list")
            return false;
        FakeDaemon::answer(
            socket, request,
            {{"ok", true},
             {"workspaces", QJsonArray{QJsonObject{{"path", path}, {"available", true}}}}});
        return true;
    };
    daemon.answers["session.list"] = {
        {"ok", true},
        {"transcript_window_version", 1},
        {"sessions", QJsonArray{QJsonObject{{"session_id", session},
                                            {"worktree_path", path},
                                            {"conversation_path", path},
                                            {"number", "4822"},
                                            {"title", "Conversation " + session},
                                            {"session_generation", 1},
                                            {"state", "completed"},
                                            {"last_event_cursor", 1}}}}};
    daemon.answers["session.transcript_window"] = {{"ok", true},
                                                   {"transcript_window_version", 1},
                                                   {"session_id", session},
                                                   {"session_generation", 1},
                                                   {"events", QJsonArray{}},
                                                   {"has_more_before", false},
                                                   {"snapshot_cursor", 1},
                                                   {"projection_revision", 1},
                                                   {"current_turn_sequence", 0},
                                                   {"state", "ready"},
                                                   {"pending_approvals", QJsonArray{}}};
}

// Uses the sidebar row of the engine's listed conversation.
bool openRow(DesktopWindow& window, MainWindow* workbench, const QString& machine,
             const QString& path, const QString& session) {
    auto* manager = workbench->findChild<AgentSessionManager*>();
    if (manager == nullptr)
        return false;
    QString id;
    if (!QTest::qWaitFor([&] {
            for (const QVariant& each : manager->conversations(path))
                if (each.toMap().value("sessionId").toString() == session)
                    id = each.toMap().value("id").toString();
            return !id.isEmpty() && window.sidebar()->sections()->list(machine) != nullptr;
        }))
        return false;
    emit window.sidebar()->sections()->list(machine)->conversationRequested(path, id, machine);
    return true;
}

// This computer's engine as a stand-in with one conversation, for as long as this lives. A
// window made meanwhile connects to it.
struct LocalEngine {
    LocalEngine(const QTemporaryDir& settings, const QString& path)
        : socket(qgetenv("FAIFOCODE_DAEMON_SOCKET")) {
        serveConversation(daemon, "s-here", path);
        const QString token = settings.filePath("local.token");
        QFile file(token);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
            file.write(faifocode::remote::ssh::testing::token) < 0 ||
            !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner))
            qFatal("The stand-in engine's token was not saved.");
        qputenv("FAIFOCODE_DAEMON_SOCKET", daemon.server.fullServerName().toUtf8());
        qputenv("FAIFOCODE_DAEMON_TOKEN_FILE", token.toUtf8());
        qputenv("FAIFOCODE_DAEMON_EXECUTABLE", QCoreApplication::applicationFilePath().toUtf8());
    }
    ~LocalEngine() {
        qputenv("FAIFOCODE_DAEMON_SOCKET", socket);
        qunsetenv("FAIFOCODE_DAEMON_TOKEN_FILE");
        qunsetenv("FAIFOCODE_DAEMON_EXECUTABLE");
    }

    FakeDaemon daemon{
        QStringLiteral("faifocode-relay-local-%1").arg(QCoreApplication::applicationPid())};
    QByteArray socket;
};

int rowsOf(const DesktopWindow& window, const QString& id) {
    const auto* list = window.sidebar()->sections()->list(id);
    return list ? static_cast<int>(list->findChildren<faifo::SidebarRow*>().size()) : 0;
}

// With FAIFOCODE_E2E_SCREENSHOTS set, the window in light and dark, for the mock comparison.
// The saved width starts at its least, so the two sizes differ by the window: from kWideWindow
// the sidebar shows its default width, and below it the narrower share of it.
void screenshot(DesktopWindow& window, ThemeManager& theme, const QString& name) {
    const QString folder = qEnvironmentVariable("FAIFOCODE_E2E_SCREENSHOTS");
    if (folder.isEmpty())
        return;
    const QSize size = window.size();
    const int saved = window.sidebar()->sidebarWidth();
    window.sidebar()->setSidebarWidth(ActivityBar::kWidth);
    for (const bool narrow : {false, true}) {
        window.resize(narrow ? size.width() : ActivityBar::kWideWindow + 80, size.height());
        QTRY_COMPARE(window.sidebar()->widthFactor(), narrow ? ActivityBar::kNarrowFactor : 1.0);
        const int shown = qRound(ActivityBar::kWidth * window.sidebar()->widthFactor());
        QTRY_COMPARE(window.sidebar()->width(), shown);
        for (const bool dark : {false, true}) {
            theme.setMode(dark ? ThemeManager::Mode::Dark : ThemeManager::Mode::Light);
            QTest::qWait(400);
            QCOMPARE(window.sidebar()->width(), shown);
            window.grab().save(QDir(folder).filePath(name + (narrow ? "-narrow" : "") +
                                                     (dark ? "-dark.png" : "-light.png")));
        }
    }
    window.sidebar()->setSidebarWidth(saved);
    theme.setMode(ThemeManager::Mode::Light);
}

// Runs this executable as another process of the app. "launch" is a second launch on Linux,
// which hands its paths to the running app and exits. "activate" is another process asking for
// a repository over the repository's own socket, which every system has; it prints "open" when
// no process has the repository, so this one would open it itself.
int otherProcess(const QStringList& arguments) {
    QTextStream out(stdout);
#ifdef Q_OS_UNIX
    if (arguments.at(2) == QStringLiteral("launch")) {
        AppInstance instance(arguments.at(3), QStringLiteral("two-machines"));
        const auto role = instance.start({arguments.mid(4), {}});
        out << (role == AppInstance::Role::Forwarded ? "forwarded" : "refused") << Qt::endl;
        return 0;
    }
#endif
    RepositoryRouter repositories;
    QString result = QStringLiteral("answered");
    QObject::connect(&repositories, &RepositoryRouter::openRequested, qApp, [&](const QString&) {
        result = QStringLiteral("open");
        qApp->quit();
    });
    QObject::connect(&repositories, &RepositoryRouter::activationFailed, qApp,
                     [&](const QString& message) {
                         result = message;
                         qApp->quit();
                     });
    repositories.activate(arguments.at(3));
    // The request's socket goes away once the running app has answered it.
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, qApp, [&] {
        if (repositories.findChildren<QLocalSocket*>().isEmpty())
            qApp->quit();
    });
    poll.start(20);
    QCoreApplication::exec();
    out << result << Qt::endl;
    return 0;
}

// What the other process printed, or empty when it did not end by itself. The running app is
// this process, so its events keep being handled meanwhile.
QString askFromOtherProcess(const QStringList& arguments) {
    QProcess process;
    process.start(QCoreApplication::applicationFilePath(),
                  QStringList{QStringLiteral("--other-process")} + arguments);
    if (!QTest::qWaitFor([&] { return process.state() == QProcess::NotRunning; }, 20'000) ||
        process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
        return {};
    return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
}

// A checkout with a linked worktree beside it and one file.
struct Checkout {
    Checkout() {
        root = RepositoryRouter::canonicalPath(folder.path()) + "/repo";
        linked = RepositoryRouter::canonicalPath(folder.path()) + "/linked";
        const QStringList git{"-C", root, "-c", "user.name=test", "-c", "user.email=test@invalid"};
        if (!QDir().mkpath(root) || QProcess::execute("git", {"init", "-q", root}) != 0 ||
            QProcess::execute("git", git + QStringList{"commit", "-q", "--allow-empty", "-m", "1",
                                                       "--no-gpg-sign"}) != 0 ||
            QProcess::execute("git", git + QStringList{"worktree", "add", "-q", linked}) != 0)
            qFatal("The test repository was not made.");
        QFile file(root + "/note.txt");
        if (!file.open(QIODevice::WriteOnly) || file.write("note\n") < 0)
            qFatal("The test file was not made.");
    }
    QTemporaryDir folder;
    QString root;
    QString linked;
};

} // namespace

class RelayMachinesWindowTest final : public QObject {
    Q_OBJECT

    struct Fixture {
        // `remembered`: the identity an earlier run saved for the SSH machine.
        explicit Fixture(const QString& remembered = {}) {
            SshMachineStore saved(store.filePath("machines.json"));
            if (!saved.add({QStringLiteral("alpha"), {}, 0}))
                qFatal("The stand-in machine was not saved.");
            if (!remembered.isEmpty() &&
                !saved.trustFirstIdentity(sshTargetKey({QStringLiteral("alpha"), {}, 0}),
                                          remembered))
                qFatal("The stand-in machine's identity was not saved.");
            daemon.fingerprint = QStringLiteral("key-alpha");
            machines.attachSshBackend(store.filePath("machines.json"),
                                      [this](const SshTarget&) -> std::unique_ptr<SshLink> {
                                          auto made = std::make_unique<FakeLink>(
                                              daemon.server.serverName());
                                          made->autoConnect = sshReachable;
                                          link = made.get();
                                          return made;
                                      });
            machines.attachRelayBackend(
                [this](const QString& relayId) -> std::unique_ptr<LinuxRelayLink> {
                    auto* backend = new FakeMachineBackend(relayId, test::Route::Relay);
                    backend->answer = test::relayHost(&verified);
                    hosts.insert(relayId, backend);
                    return std::make_unique<StandInRelayLink>(backend);
                });
        }
        ~Fixture() {
            QList<QPointer<DesktopWindow>> open;
            for (QWidget* widget : QApplication::topLevelWidgets())
                if (auto* window = qobject_cast<DesktopWindow*>(widget))
                    open.append(window);
            for (const auto& window : open)
                delete window.data();
        }
        DesktopWindow* open() {
            return faifocode::testing::makeShell(theme, machines, windows, {1100, 760});
        }

        bool verified{true};
        bool sshReachable{true};
        QTemporaryDir store;
        FakeDaemon daemon{
            QStringLiteral("faifocode-relay-%1").arg(QCoreApplication::applicationPid())};
        FakeLink* link{};
        QHash<QString, QPointer<FakeMachineBackend>> hosts;
        ThemeManager theme{*qApp};
        LinuxMachines machines;
        MachineWindows windows{machines, [this] { return open(); }};
    };

    static void list(Fixture& fixture, const QList<LinuxRelayListing>& listed) {
        fixture.machines.relay_->setEnabled(true);
        fixture.machines.relay_->setListed(listed);
    }

    // Opens the second machine's conversation. Building Connections on the way reads the
    // stand-in's signed-out account and ends the Relay links, so they are listed as entitled
    // again, as a signed-in account would have them.
    static void openSecondMachine(Fixture& fixture, MainWindow* local, DesktopWindow* window) {
        emit window->sidebar()->conversationRequested("wt-main", "relay-1", "key-two");
        QTRY_COMPARE(local->openRelaySession("key-two"), QStringLiteral("relay-1"));
        fixture.machines.relay_->setEnabled(true);
    }

    // This computer shows `root`, registered as main() registers it, and the SSH machine is in
    // front of it.
    static void openBehindAnotherMachine(Fixture& fixture, RepositoryRouter& repositories,
                                         const QString& root, MainWindow*& local,
                                         MainWindow*& other) {
        local = fixture.windows.showThisMac();
        connect(local, &MainWindow::repositoryOpened, &repositories,
                [&repositories, local](const QString& path) {
                    repositories.registerWindow(path, local);
                });
        connect(&repositories, &RepositoryRouter::worktreeRequested, local,
                [local](QWidget*, const QString& path) { local->switchToWorktree(path); });
        connect(&repositories, &RepositoryRouter::fileRequested, local,
                [local](QWidget*, const QString& path) { local->openFile(path); });
        fixture.windows.follow(repositories);
        local->openFolder(root);
        for (const auto& row : fixture.machines.model()->machines())
            fixture.machines.model()->requestConnect(row.id);
        QTRY_VERIFY(fixture.windows.machineWindow("key-alpha"));
        other = fixture.windows.machineWindow("key-alpha");
        QVERIFY(fixture.windows.openMachine("key-alpha"));
    }

  private slots:
    void initTestCase() {
        QVERIFY(settings_.isValid());
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        qputenv("FAIFOCODE_DAEMON_SOCKET", settings_.filePath("no-daemon").toUtf8());
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
    }
    void init() { QSettings().clear(); }

    void everyRelayMachineListsAtOnceAndOpensInThisWorkbench() {
        Fixture fixture;
        MainWindow* local = fixture.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        list(fixture, {{"relay-1", "key-one", "one", {}}, {"relay-2", "key-two", "two", {}}});

        QTRY_VERIFY(rowsOf(*window, "key-one") > 0 && rowsOf(*window, "key-two") > 0);
        QCOMPARE(sectionOf(*window, "key-one").route, SidebarSection::Route::Relay);
        QCOMPARE(sectionOf(*window, "key-one").state, SidebarSection::State::Connected);
        QCOMPARE(window->workbenches().size(), 1);

        emit window->sidebar()->conversationRequested("wt-main", "relay-1", "key-two");
        QTRY_COMPARE(local->openRelaySession("key-two"), QStringLiteral("relay-1"));
        QCOMPARE(window->front(), local);
        QVERIFY(local->openRelaySession("key-one").isEmpty());
        // The other machine keeps its rows.
        QVERIFY(rowsOf(*window, "key-one") > 0);

        // Gone from the listing: its heading goes.
        list(fixture, {{"relay-1", "key-one", "one", {}}});
        QTRY_VERIFY(!sectionIds(*window).contains("key-two"));
    }

    void aMachineWithBothRoutesKeepsOneSectionWhenTheRouteChanges() {
        // Reached in an earlier run, so SSH and the Relay are known to be one machine.
        Fixture fixture(QStringLiteral("key-alpha"));
        fixture.sshReachable = false;
        fixture.machines.start();
        MainWindow* local = fixture.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        for (const auto& row : fixture.machines.model()->machines())
            fixture.machines.model()->requestConnect(row.id);
        QTRY_VERIFY(fixture.link);
        fixture.link->setTunnelState(SshTunnel::State::Offline);
        list(fixture, {{"relay-1", "key-alpha", "alpha", {}}, {"relay-2", "key-two", "zulu", {}}});

        // SSH cannot reach it: the Relay stands in, under one heading.
        QTRY_COMPARE(window->sidebar()->sections()->sections().size(), 3);
        QTRY_COMPARE(sectionOf(*window, "key-alpha").route, SidebarSection::Route::Relay);
        QVERIFY(!fixture.windows.openMachine("key-alpha"));
        const QStringList order = sectionIds(*window);
        auto* fold = window->sidebar()
                         ->sections()
                         ->header("key-alpha")
                         ->findChild<QAbstractButton*>("productMachineFold");
        QVERIFY(fold);
        fold->click();

        fixture.link->autoConnect = true;
        fixture.machines.model()->requestSshRoute("key-alpha");
        QTRY_COMPARE(sectionOf(*window, "key-alpha").route, SidebarSection::Route::Ssh);
        QCOMPARE(sectionIds(*window), order);
        QVERIFY(!window->sidebar()->sections()->list("key-alpha")->isVisibleTo(window));
    }

    // The Relay standing in for a while is no removal: the machine's workbench, and what was
    // half written in it, are there when SSH is back.
    void aDraftSurvivesSshThenRelayThenSsh() {
        Fixture fixture(QStringLiteral("key-alpha"));
        const QString path = QStringLiteral("/home/dev/app");
        serveConversation(fixture.daemon, "s-alpha", path);
        fixture.machines.start();
        MainWindow* local = fixture.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        for (const auto& row : fixture.machines.model()->machines())
            fixture.machines.model()->requestConnect(row.id);
        QTRY_VERIFY(fixture.windows.machineWindow("key-alpha"));
        const QPointer<MainWindow> alpha = fixture.windows.machineWindow("key-alpha");
        QVERIFY(openRow(*window, alpha, "key-alpha", path, "s-alpha"));
        QTRY_COMPARE(window->front(), alpha.data());
        auto* agent = alpha->findChild<AgentWorkspaceView*>(QStringLiteral("agentWorkspaceView"));
        QVERIFY(agent != nullptr && agent->quickView() != nullptr);
        QObject* prompt = nullptr;
        QTRY_VERIFY(agent->quickView()->rootObject() != nullptr &&
                    (prompt = agent->quickView()->rootObject()->findChild<QObject*>(
                         QStringLiteral("agentPrompt"))) != nullptr);
        QTRY_VERIFY(!agent->composerScope().isEmpty());
        const QString scope = agent->composerScope();
        QVERIFY(prompt->setProperty("text", QStringLiteral("half written")));
        QTRY_COMPARE(agent->composerDraft(scope), QStringLiteral("half written"));

        list(fixture, {{"relay-1", "key-alpha", "alpha", {}}});
        fixture.link->autoConnect = false;
        // A dropped tunnel only retries; a refused one lets the Relay stand in.
        fixture.link->setTunnelState(SshTunnel::State::DaemonTokenInsecure);
        QTRY_COMPARE(sectionOf(*window, "key-alpha").route, SidebarSection::Route::Relay);
        QVERIFY(alpha != nullptr);
        QCOMPARE(agent->composerDraft(scope), QStringLiteral("half written"));

        fixture.link->autoConnect = true;
        fixture.machines.model()->requestSshRoute("key-alpha");
        QTRY_COMPARE(sectionOf(*window, "key-alpha").route, SidebarSection::Route::Ssh);
        QCOMPARE(fixture.windows.machineWindow("key-alpha"), alpha.data());
        QVERIFY(openRow(*window, alpha, "key-alpha", path, "s-alpha"));
        QTRY_COMPARE(window->front(), alpha.data());
        QTRY_COMPARE(prompt->property("text").toString(), QStringLiteral("half written"));
        QCOMPARE(agent->composerDraft(scope), QStringLiteral("half written"));
        QTRY_COMPARE(selectedRows(*window), QStringList{"key-alpha"});
    }

    void anOpenRelayConversationUsesItsOwnMachinesComposerApprovalsAndWorktrees() {
        Fixture fixture;
        MainWindow* local = fixture.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        list(fixture, {{"relay-1", "key-one", "one", {}},
                       {"relay-2", "key-two", "two", {}},
                       {"relay-3", "key-long", "build-server-frankfurt-production", {}}});
        QTRY_VERIFY(rowsOf(*window, "key-one") > 0 && rowsOf(*window, "key-two") > 0);
        FakeMachineBackend* one = fixture.hosts.value("relay-1");
        FakeMachineBackend* two = fixture.hosts.value("relay-2");
        QVERIFY(one && two);
        two->answer =
            [base = test::relayHost(&fixture.verified)](const FakeMachineBackend::Call& call,
                                                        QJsonObject* result, QString* error) {
                if (call.operation == "pendingApprovals")
                    *result = {{"pending_approvals",
                                QJsonArray{QJsonObject{{"approval_id", "ap-1"},
                                                       {"kind", "command"},
                                                       {"command", "make install"}}}}};
                else
                    base(call, result, error);
            };

        openSecondMachine(fixture, local, window);
        if (QTest::currentTestFailed())
            return;
        auto* view = local->findChild<MachineWorkspaceView*>("machineWorkspace");
        QVERIFY(view);
        auto* composer = view->findChild<QPlainTextEdit*>("machineComposer");
        QVERIFY(composer);
        QTRY_VERIFY2(
            composer->isVisibleTo(window) && composer->isEnabled(),
            qPrintable(QStringLiteral("visible=%1 enabled=%2 reason=%3")
                           .arg(composer->isVisibleTo(window))
                           .arg(composer->isEnabled())
                           .arg(view->findChild<QLabel*>("machineComposerReason")->text())));
        QTRY_VERIFY(view->findChild<QAbstractButton*>("machineApprove"));
        screenshot(*window, fixture.theme, QStringLiteral("relay"));
        view->findChild<QAbstractButton*>("machineApprove")->click();
        QCOMPARE(two->calls("resolveApproval").size(), 1);
        QVERIFY(one->calls("resolveApproval").isEmpty());

        view->startNewConversation();
        auto* worktrees = view->findChild<QWidget*>("machineWorktreePicker");
        QVERIFY(worktrees && worktrees->isVisibleTo(window));
    }

    void reconnectingAndOfflineKeepTheRowsAndStopTheComposer() {
        Fixture fixture;
        MainWindow* local = fixture.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        list(fixture, {{"relay-1", "key-one", "one", {}},
                       {"relay-2", "key-two", "two", {}},
                       {"relay-3", "key-long", "build-server-frankfurt-production", {}}});
        QTRY_VERIFY(rowsOf(*window, "key-two") > 0);
        const int rows = rowsOf(*window, "key-two");
        openSecondMachine(fixture, local, window);
        if (QTest::currentTestFailed())
            return;
        auto* view = local->findChild<MachineWorkspaceView*>("machineWorkspace");
        QVERIFY(view);
        auto* composer = view->findChild<QPlainTextEdit*>("machineComposer");
        auto* banner = view->findChild<QLabel*>("machineStateBanner");
        QVERIFY(composer && banner);
        QTRY_VERIFY(composer->isEnabled());
        FakeMachineBackend* two = fixture.hosts.value("relay-2");

        QTRY_COMPARE(rowsOf(*window, "key-two"), rows);
        QTRY_COMPARE(sectionOf(*window, "key-two").state, SidebarSection::State::Connected);
        two->setState(test::State::Reconnecting, "Host unreachable.");
        QTRY_COMPARE(sectionOf(*window, "key-two").state, SidebarSection::State::Reconnecting);
        QVERIFY(!sectionOf(*window, "key-two").reason.isEmpty());
        QTRY_VERIFY2(
            rowsOf(*window, "key-two") == rows,
            qPrintable(
                QStringLiteral("rows=%1/%2 visible=%3")
                    .arg(rowsOf(*window, "key-two"))
                    .arg(rows)
                    .arg(window->sidebar()->sections()->list("key-two")->isVisibleTo(window))));
        QTRY_VERIFY(!composer->isEnabled());
        QVERIFY(banner->isVisibleTo(window));
        screenshot(*window, fixture.theme, QStringLiteral("relay-reconnecting"));

        two->setState(test::State::Offline, "Host unreachable.");
        QTRY_COMPARE(sectionOf(*window, "key-two").state, SidebarSection::State::Offline);
        QVERIFY(!sectionOf(*window, "key-two").reason.isEmpty());
        QCOMPARE(rowsOf(*window, "key-two"), rows);
        QVERIFY(!composer->isEnabled());
        QCOMPARE(sectionOf(*window, "key-one").state, SidebarSection::State::Connected);
    }

    void attentionOfARelayMachineBehindBringsItForward() {
        Fixture fixture;
        fixture.machines.start();
        MainWindow* local = fixture.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        for (const auto& row : fixture.machines.model()->machines())
            fixture.machines.model()->requestConnect(row.id);
        QTRY_VERIFY(fixture.windows.machineWindow("key-alpha"));
        list(fixture, {{"relay-2", "key-two", "two", {}}});
        QTRY_VERIFY(rowsOf(*window, "key-two") > 0);
        QVERIFY(fixture.windows.openMachine("key-alpha"));
        QVERIFY(window->front() != local);

        emit window->sidebar()->sections()->list("key-two")->attentionRequested("repo-salted",
                                                                                "key-two");
        QCOMPARE(window->front(), local);
        QVERIFY(local->findChild<attention::Page*>());
    }

    // Another process asks for a folder while another machine is in front.
    void aFolderOfThisComputerComesForwardFromBehindAnotherMachine() {
        QTemporaryDir folder;
        Fixture fixture;
        fixture.machines.start();
        MainWindow* local = fixture.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        local->openFolder(folder.path());
        for (const auto& row : fixture.machines.model()->machines())
            fixture.machines.model()->requestConnect(row.id);
        QTRY_VERIFY(fixture.windows.machineWindow("key-alpha"));
        QVERIFY(fixture.windows.openMachine("key-alpha"));
        QVERIFY(window->front() != local);

        QVERIFY(fixture.windows.raiseFolder(folder.path()));
        QCOMPARE(window->front(), local);
    }

    void aSecondLaunchOpensOnThisComputerFromBehindAnotherMachine() {
#ifndef Q_OS_UNIX
        QSKIP("Only Linux hands a second launch to the running app.");
#else
        Checkout checkout;
        RepositoryRouter repositories;
        Fixture fixture;
        fixture.machines.start();
        MainWindow* local = nullptr;
        MainWindow* other = nullptr;
        openBehindAnotherMachine(fixture, repositories, checkout.root, local, other);
        if (QTest::currentTestFailed())
            return;
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        const auto benches = window->workbenches();

        QTemporaryDir runtime(QDir::tempPath() + "/fci-XXXXXX");
        AppInstance app(runtime.path(), QStringLiteral("two-machines"));
        QCOMPARE(app.start({}), AppInstance::Role::Primary);
        app.setHandler([&](const LaunchRequest& request) {
            fixture.windows.openLaunched(request.paths, repositories);
        });
        const auto launch = [&](const QString& path) {
            QVERIFY(fixture.windows.openMachine("key-alpha"));
            QCOMPARE(window->front(), other);
            QCOMPARE(askFromOtherProcess({"launch", runtime.path(), path}),
                     QStringLiteral("forwarded"));
            QTRY_COMPARE(window->front(), local);
            QCOMPARE(window->workbenches(), benches);
        };
        // The folder shown, another worktree of its repository, and a file.
        launch(checkout.root);
        QCOMPARE(local->workspaceRoot(), checkout.root);
        launch(checkout.linked);
        QCOMPARE(local->workspaceRoot(), checkout.linked);
        launch(checkout.root + "/note.txt");
        QVERIFY(local->findChild<EditorWidget*>());
#endif
    }

    // The one cross-process way in that Windows has too.
    void anotherProcessReachesARepositoryBehindAnotherMachine() {
        Checkout checkout;
        RepositoryRouter repositories;
        Fixture fixture;
        fixture.machines.start();
        MainWindow* local = nullptr;
        MainWindow* other = nullptr;
        openBehindAnotherMachine(fixture, repositories, checkout.root, local, other);
        if (QTest::currentTestFailed())
            return;
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        const auto benches = window->workbenches();

        // A folder no process has: the asking process opens it itself, and this one stays.
        QTemporaryDir unopened;
        QCOMPARE(askFromOtherProcess({"activate", unopened.path()}), QStringLiteral("open"));
        QCOMPARE(window->front(), other);
        QCOMPARE(local->workspaceRoot(), checkout.root);

        for (const QString& path : {checkout.root, checkout.linked}) {
            QVERIFY(fixture.windows.openMachine("key-alpha"));
            QCOMPARE(window->front(), other);
            QCOMPARE(askFromOtherProcess({"activate", path}), QStringLiteral("answered"));
            QTRY_COMPARE(window->front(), local);
            QCOMPARE(local->workspaceRoot(), path);
            QCOMPARE(window->workbenches(), benches);
        }
    }

    void attentionOfThisComputerIgnoresTheOpenRelayConversation() {
        QTemporaryDir folder;
        // The page keeps a filter only for a machine the board knows.
        LocalEngine engine(settings_, QFileInfo(folder.path()).canonicalFilePath());
        Fixture fixture;
        MainWindow* local = fixture.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        list(fixture, {{"relay-1", "key-one", "one", {}}, {"relay-2", "key-two", "two", {}}});
        QTRY_VERIFY(rowsOf(*window, "key-two") > 0);
        openSecondMachine(fixture, local, window);
        if (QTest::currentTestFailed())
            return;
        // The board knows this computer once its engine has listed the conversation.
        QTRY_VERIFY(rowsOf(*window, "local") > 0);

        emit window->sidebar()->sections()->list("local")->attentionRequested("/repo", "local");
        auto* page = local->findChild<attention::Page*>();
        QVERIFY(page);
        QCOMPARE(page->filter().machineId, QStringLiteral("local"));
        QCOMPARE(page->filter().repository, QStringLiteral("/repo"));
    }

    void onlyTheConversationInFrontIsMarkedAcrossTheSidebar() {
        QTemporaryDir folder;
        const QString here = QFileInfo(folder.path()).canonicalFilePath();
        LocalEngine engine(settings_, here);

        Fixture fixture;
        const QString theirs = QStringLiteral("/home/dev/app");
        serveConversation(fixture.daemon, "s-alpha", theirs);
        fixture.machines.start();
        MainWindow* local = fixture.windows.showThisMac();
        local->openFolder(here);
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        for (const auto& row : fixture.machines.model()->machines())
            fixture.machines.model()->requestConnect(row.id);
        QTRY_VERIFY(fixture.windows.machineWindow("key-alpha"));
        MainWindow* alpha = fixture.windows.machineWindow("key-alpha");
        list(fixture, {{"relay-2", "key-two", "two", {}}});
        QTRY_VERIFY(rowsOf(*window, "key-two") > 0);
        const auto openRelay = [&] {
            emit window->sidebar()->sections()->list("key-two")->conversationRequested(
                "wt-main", "relay-1", "key-two");
        };

        openSecondMachine(fixture, local, window);
        if (QTest::currentTestFailed())
            return;
        QTRY_COMPARE(selectedRows(*window), QStringList{"key-two"});

        // Relay, then SSH.
        QVERIFY(openRow(*window, alpha, "key-alpha", theirs, "s-alpha"));
        QTRY_COMPARE(window->front(), alpha);
        QTRY_COMPARE(selectedRows(*window), QStringList{"key-alpha"});

        // SSH, then Relay.
        openRelay();
        QTRY_COMPARE(window->front(), local);
        QTRY_COMPARE(selectedRows(*window), QStringList{"key-two"});

        // Relay, then This Mac.
        QVERIFY(openRow(*window, local, "local", here, "s-here"));
        QTRY_COMPARE(selectedRows(*window), QStringList{"local"});
    }

  private:
    QTemporaryDir settings_;
};

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    if (app.arguments().value(1) == QStringLiteral("--other-process")) {
        QStandardPaths::setTestModeEnabled(true);
        return otherProcess(app.arguments());
    }
    RelayMachinesWindowTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "RelayMachinesWindowTest.moc"
