// specs/003: the machines reached over SSH in the app's window — one section and one workbench
// each, built behind the one in front. The machines are stand-ins on local sockets.
// Run with QT_QPA_PLATFORM=offscreen.
#include "DaemonClient.h"
#include "MachineShell.h"
#include "agent/AgentMessageFormatter.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "daemon/FakeSshLink.h"
#include "editor/EditorWidget.h"
#include "git/GitChangesPanel.h"
#include "ssh/SshMachineStore.h"
#include "terminal/TerminalPanel.h"
#include "terminal/TerminalSession.h"
#include "ui/Theme.h"
#include "workspace/SidebarMachineHeader.h"
#include "workspace/SidebarRepositoryList.h"
#include "workspace/SidebarSections.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QLocalSocket>
#include <QMessageBox>
#include <QMutex>
#include <QProcess>
#include <QScopeGuard>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtCore/private/qabstractfileengine_p.h>
#include <QtCore/private/qfsfileengine_p.h>
#include <QtTest>

using namespace faifocode;
using namespace faifocode::remote::ssh;
using faifocode::remote::ssh::testing::FakeDaemon;
using faifocode::remote::ssh::testing::FakeLink;

namespace {

// Saved machines, three unless told otherwise, each with its own stand-in daemon and link.
struct Machines {
    explicit Machines(const int count = 3) {
        SshMachineStore saved(store.filePath("machines.json"));
        const char* names[] = {"alpha", "bravo", "charlie"};
        for (int i = 0; i < count; ++i) {
            const char* name = names[i];
            auto daemon =
                std::make_unique<FakeDaemon>(QStringLiteral("faifocode-sidebar-%1-%2")
                                                 .arg(QLatin1String(name))
                                                 .arg(QCoreApplication::applicationPid()));
            daemon->fingerprint = QStringLiteral("key-%1").arg(QLatin1String(name));
            daemons.push_back(std::move(daemon));
            if (!saved.add({QString::fromLatin1(name), {}, 0}))
                qFatal("The stand-in machine was not saved.");
        }
        machines.attachSshBackend(
            store.filePath("machines.json"),
            [this](const SshTarget& target) -> std::unique_ptr<SshLink> {
                const int index = target.alias == "alpha" ? 0 : target.alias == "bravo" ? 1 : 2;
                auto link = std::make_unique<FakeLink>(daemons[index]->server.serverName());
                links[index] = link.get();
                return link;
            });
    }
    ~Machines() {
        // Deleting a window takes other top levels with it: collect the windows first.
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
    void connectAll() {
        for (const auto& row : machines.model()->machines())
            machines.model()->requestConnect(row.id);
    }
    static QString id(const char* name) {
        return QStringLiteral("key-%1").arg(QLatin1String(name));
    }
    [[nodiscard]] bool built() const {
        return windows.machineWindow(id("alpha")) && windows.machineWindow(id("bravo")) &&
               windows.machineWindow(id("charlie"));
    }

    QTemporaryDir store;
    std::vector<std::unique_ptr<FakeDaemon>> daemons;
    FakeLink* links[3]{};
    ThemeManager theme{*qApp};
    LinuxMachines machines;
    MachineWindows windows{machines, [this] { return open(); }};
};

SidebarSection sectionOf(const DesktopWindow& window, const QString& id) {
    for (const SidebarSection& section : window.sidebar()->sections()->sections())
        if (section.id == id)
            return section;
    return {};
}

bool shownIn(const DesktopWindow& window, const char* name) {
    auto* part = window.sidebar()->findChild<QWidget*>(QLatin1String(name));
    return part != nullptr && part->isVisibleTo(window.sidebar());
}

// The flat list alone: no row asking for a first machine.
bool listOnly(const DesktopWindow& window) { return !shownIn(window, "productConnectMachine"); }

// With FAIFOCODE_E2E_SCREENSHOTS set, what the sidebar looks like at its narrowest.
void screenshot(DesktopWindow& window, ThemeManager& theme) {
    const QString folder = qEnvironmentVariable("FAIFOCODE_E2E_SCREENSHOTS");
    if (folder.isEmpty())
        return;
    window.sidebar()->setSidebarWidth(window.sidebar()->narrowestSidebarWidth());
    for (const bool dark : {false, true}) {
        theme.setMode(dark ? ThemeManager::Mode::Dark : ThemeManager::Mode::Light);
        QTest::qWait(300);
        window.grab().save(
            QDir(folder).filePath(dark ? "shared-sidebar-dark.png" : "shared-sidebar-light.png"));
    }
    theme.setMode(ThemeManager::Mode::Light);
}

QAction* actionNamed(const MainWindow* workbench, const QString& text) {
    for (QAction* action : workbench->findChildren<QAction*>())
        if (action->text() == text)
            return action;
    return nullptr;
}

EditorWidget* untitled(const MainWindow* workbench) {
    for (EditorWidget* editor : workbench->findChildren<EditorWidget*>())
        if (editor->document().isUntitled())
            return editor;
    return nullptr;
}

// A new tab with unsaved text, long enough to scroll; a machine's workbench opens no file here.
EditorWidget* unsavedTab(MainWindow* workbench, const QByteArray& mark) {
    QAction* newTab = actionNamed(workbench, QStringLiteral("&New Tab"));
    if (newTab == nullptr)
        return nullptr;
    newTab->trigger();
    EditorWidget* editor = untitled(workbench);
    if (editor != nullptr) {
        editor->replaceAllText((mark + "\n").repeated(400));
        editor->goToLine(250);
    }
    return editor;
}

// What a workbench has to keep while another one is in front.
QString stateOfWorkbench(const MainWindow* workbench) {
    QStringList state;
    for (EditorWidget* editor : workbench->findChildren<EditorWidget*>())
        state << QStringLiteral("tab %1 modified=%2 line=%3 first=%4 bytes=%5")
                     .arg(reinterpret_cast<quintptr>(editor))
                     .arg(editor->document().isModified())
                     .arg(editor->currentLine())
                     .arg(editor->send(SCI_GETFIRSTVISIBLELINE))
                     .arg(editor->send(SCI_GETLENGTH));
    for (auto* agent : workbench->findChildren<AgentWorkspaceView*>())
        state << QStringLiteral("chat hidden=%1 path=%2 scope=%3")
                     .arg(agent->isHidden())
                     .arg(agent->activePath(), agent->composerScope());
    for (auto* terminal : workbench->findChildren<TerminalPanel*>())
        state << QStringLiteral("terminal %1 hidden=%2")
                     .arg(reinterpret_cast<quintptr>(terminal))
                     .arg(terminal->isHidden());
    return state.join(QLatin1Char('\n'));
}

// Answers the next questions in turn, noting each one.
class Answers final : public QObject {
  public:
    explicit Answers(QList<QMessageBox::StandardButton> answers) : answers_(std::move(answers)) {
        timer_.setInterval(20);
        connect(&timer_, &QTimer::timeout, this, [this] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (box == nullptr || answers_.isEmpty())
                return;
            ++asked;
            if (auto* button = box->button(answers_.takeFirst()))
                button->click();
            else
                box->reject();
        });
        timer_.start();
    }
    int asked{0};

  private:
    QList<QMessageBox::StandardButton> answers_;
    QTimer timer_;
};

// One listed conversation in `path`, as a stand-in engine names it.
QJsonObject listing(const QString& session, const QString& number, const QString& path) {
    return {{"ok", true},
            {"transcript_window_version", 1},
            {"sessions", QJsonArray{QJsonObject{{"session_id", session},
                                                {"worktree_path", path},
                                                {"conversation_path", path},
                                                {"number", number},
                                                {"title", "Conversation " + session},
                                                {"session_generation", 1},
                                                {"state", "completed"},
                                                {"last_event_cursor", 1}}}}};
}

// The stored history of that conversation, empty: a turn waits until it has been read.
QJsonObject history(const QString& session) {
    return {{"ok", true},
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

void serveRepository(FakeDaemon& daemon, const QString& path) {
    daemon.takes = [path](QLocalSocket* socket, const QJsonObject& request) {
        if (request.value("message_type").toString() != "workspace.list")
            return false;
        FakeDaemon::answer(
            socket, request,
            {{"ok", true},
             {"workspaces", QJsonArray{QJsonObject{{"path", path}, {"available", true}}}}});
        return true;
    };
}

void allowTerminals(FakeDaemon& daemon) {
    daemon.features += {"pty/1", "pty.close_checked/1"};
    daemon.answers["pty.open"] = {
        {"ok", true},  {"terminal_id", "t1"}, {"attachment_id", "a"}, {"input_offset", 0},
        {"offset", 0}, {"live_offset", 0},    {"shell", "/bin/bash"}};
    daemon.answers["pty.attach"] = daemon.answers["pty.open"];
}

void serveFile(FakeDaemon& daemon, const QByteArray& content) {
    const auto digest =
        QString::fromLatin1(QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex());
    daemon.features += {"fs/1", "git/1"};
    daemon.answers["fs.stat"] = {
        {"ok", true}, {"exists", true}, {"size", content.size()}, {"sha256", digest}};
    daemon.answers["fs.read"] = {{"ok", true},
                                 {"content_base64", QString::fromLatin1(content.toBase64())},
                                 {"sha256", digest}};
    daemon.answers["fs.write"] = {{"ok", true}, {"sha256", digest}};
    daemon.answers["git.run"] = {{"ok", true}, {"exit_code", 0}};
}

EditorWidget* editorOf(const MainWindow* workbench, const QString& path) {
    for (EditorWidget* editor : workbench->findChildren<EditorWidget*>())
        if (editor->document().filePath().endsWith(path))
            return editor;
    return nullptr;
}

// Opens the engine's listed conversation as its sidebar row does.
bool openListed(DesktopWindow& window, MainWindow* workbench, const QString& machine,
                const QString& path, const QString& session) {
    auto* manager = workbench->findChild<AgentSessionManager*>();
    if (manager == nullptr)
        return false;
    QString id;
    if (!QTest::qWaitFor([&] {
            for (const QVariant& each : manager->conversations(path))
                if (each.toMap().value("sessionId").toString() == session)
                    id = each.toMap().value("id").toString();
            return !id.isEmpty();
        }))
        return false;
    SidebarRepositoryList* list = window.sidebar()->sections()->list(machine);
    if (list == nullptr)
        return false;
    emit list->conversationRequested(path, id, machine);
    return QTest::qWaitFor([&] { return manager->activeConversationId(path) == id; });
}

// A turn the user sends from the open conversation, run to its end by the stand-in engine.
bool finishTurn(MainWindow* workbench, FakeDaemon& daemon, const QString& session,
                const QString& path) {
    auto* view = workbench->findChild<AgentWorkspaceView*>(QStringLiteral("agentWorkspaceView"));
    auto* manager = workbench->findChild<AgentSessionManager*>();
    QPointer<QLocalSocket> socket;
    const auto before = daemon.takes;
    daemon.takes = [&socket](QLocalSocket* from, const QJsonObject& request) {
        if (request.value("message_type").toString() == "session.start_turn")
            socket = from;
        return false;
    };
    view->submitConfiguredPrompt(QStringLiteral("Why?"), {});
    const bool sent = QTest::qWaitFor([&] { return socket != nullptr; });
    daemon.takes = before;
    if (!sent)
        return false;
    const auto event = [&](const qint64 cursor, const char* type, const QJsonObject& data) {
        const QByteArray body =
            QJsonDocument(
                QJsonObject{{"message_type", "session.event"},
                            {"session_id", session},
                            {"session_generation", 1},
                            {"turn_sequence", 1},
                            {"cursor", cursor},
                            {"payload", QJsonObject{{"event_type", type}, {"data", data}}}})
                .toJson(QJsonDocument::Compact);
        QByteArray frame(4, Qt::Uninitialized);
        for (int i = 0; i < 4; ++i)
            frame[i] = char((quint32(body.size()) >> (24 - 8 * i)) & 0xffU);
        socket->write(frame + body);
        socket->flush();
    };
    event(2, "turn.started", {});
    if (!QTest::qWaitFor([&] { return manager->isRunning(path); }))
        return false;
    event(3, "turn.completed", {{"status", "completed"}});
    return QTest::qWaitFor([&] { return !manager->isRunning(path); });
}

// Every disk access of this process under a folder named `marker`, while it lives.
class LocalAccess final : public QAbstractFileEngineHandler {
  public:
    explicit LocalAccess(QString marker) : marker_(std::move(marker)) {}

    std::unique_ptr<QAbstractFileEngine> create(const QString& path) const override {
        if (!path.contains(marker_))
            return nullptr;
        return std::make_unique<Engine>(path, *this);
    }
    [[nodiscard]] QStringList seen() const {
        const QMutexLocker lock(&mutex_);
        return seen_;
    }

  private:
    void note(const QString& what) const {
        const QMutexLocker lock(&mutex_);
        seen_.append(what);
    }
    class Engine final : public QFSFileEngine {
      public:
        Engine(const QString& path, const LocalAccess& log)
            : QFSFileEngine(path), path_(path), log_(log) {}
        bool open(QIODevice::OpenMode mode,
                  std::optional<QFile::Permissions> permissions) override {
            log_.note("open " + path_);
            return QFSFileEngine::open(mode, permissions);
        }
        FileFlags fileFlags(FileFlags type) const override {
            log_.note("stat " + path_);
            return QFSFileEngine::fileFlags(type);
        }
        IteratorUniquePtr beginEntryList(const QString& path, QDirListing::IteratorFlags flags,
                                         const QStringList& filters) override {
            log_.note("list " + path);
            return QFSFileEngine::beginEntryList(path, flags, filters);
        }

      private:
        QString path_;
        const LocalAccess& log_;
    };

    QString marker_;
    mutable QMutex mutex_;
    mutable QStringList seen_;
};

QByteArray contentOf(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

bool writeFile(const QString& path, const QByteArray& content) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
}

// The last thing the machine was asked about watching, on its one connection.
QString lastWatch(const FakeDaemon& daemon) {
    for (auto it = daemon.requests.crbegin(); it != daemon.requests.crend(); ++it)
        if (it->startsWith(QStringLiteral("fs.watch")) || *it == QStringLiteral("fs.unwatch"))
            return *it;
    return {};
}

} // namespace

class MachineSidebarWindowTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QVERIFY(settings_.isValid());
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        qputenv("FAIFOCODE_DAEMON_SOCKET", settings_.filePath("no-daemon").toUtf8());
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
    }

    // Saved conversations of one test must not show up in the next.
    void init() { QSettings().clear(); }

    void connectingBuildsWorkbenchesBehindTheFrontOne() {
        Machines fixture;
        fixture.machines.start();
        MainWindow* local = fixture.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        // Offline at launch: a heading each, and no workbench.
        QTRY_COMPARE(window->sidebar()->sections()->sections().size(), 4);
        QCOMPARE(window->workbenches().size(), 1);
        QVERIFY(!fixture.windows.openMachine(window->sidebar()->sections()->sections().at(1).id));

        fixture.connectAll();
        QTRY_VERIFY(fixture.built());
        QCOMPARE(window->workbenches().size(), 4);
        QCOMPARE(window->front(), local);
        int shells = 0;
        for (QWidget* widget : QApplication::topLevelWidgets())
            shells += qobject_cast<DesktopWindow*>(widget) != nullptr ? 1 : 0;
        QCOMPARE(shells, 1);
    }

    void aVerifiedHostKeyKeepsOneSectionAndItsFold() {
        Machines fixture;
        fixture.machines.start();
        MainWindow* local = fixture.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        SidebarSections* sections = window->sidebar()->sections();
        QTRY_COMPARE(sections->sections().size(), 4);
        const QString before = sections->sections().at(1).id;
        sections->header(before)->findChild<QAbstractButton*>("productMachineFold")->click();
        QVERIFY(sections->list(before)->isHidden());

        fixture.connectAll();
        QTRY_VERIFY(fixture.built());
        const QString id = Machines::id("alpha");
        QCOMPARE(sections->sections().size(), 4);
        QCOMPARE(sections->sections().at(1).id, id);
        QVERIFY(sections->list(before) == nullptr);
        QVERIFY(sections->list(id)->isHidden());
        QCOMPARE(window->workbenches().size(), 4);
    }

    void anSshMachineNeverBringsThePickerOrTheConnectRow() {
        Machines fixture;
        fixture.machines.start();
        MainWindow* local = fixture.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        const QString id = Machines::id("alpha");
        // At launch, before any machine connected.
        QTRY_COMPARE(window->sidebar()->sections()->sections().size(), 4);
        QVERIFY(listOnly(*window));
        // Picking one that has no workbench yet opens Connections and picks nothing.
        local->selectMachine(window->sidebar()->sections()->sections().at(1).id);
        QVERIFY(listOnly(*window));

        for (FakeLink* link : fixture.links)
            link->autoConnect = false;
        fixture.connectAll();
        for (FakeLink* link : fixture.links)
            link->setTunnelState(SshTunnel::State::Connecting);
        // Until the host key is verified a section goes by the saved target's id.
        QTRY_COMPARE(window->sidebar()->sections()->sections().at(1).state,
                     SidebarSection::State::Connecting);
        QVERIFY(listOnly(*window)); // connecting
        for (FakeLink* link : fixture.links) {
            link->autoConnect = true;
            link->open();
        }
        QTRY_VERIFY(fixture.built());
        QVERIFY(listOnly(*window)); // connected

        fixture.links[0]->autoConnect = false;
        fixture.links[0]->setTunnelState(SshTunnel::State::Offline);
        QTRY_VERIFY(sectionOf(*window, id).state != SidebarSection::State::Connected);
        QVERIFY(listOnly(*window)); // lost

        QList<LinuxMachine> rows = fixture.machines.model()->machines();
        for (LinuxMachine& row : rows)
            if (row.id == id)
                row.name = QStringLiteral("renamed");
        fixture.machines.model()->setMachines(rows);
        QTRY_COMPARE(sectionOf(*window, id).name, QStringLiteral("renamed"));
        QVERIFY(listOnly(*window));

        // The last machine removed: the row comes back.
        for (const char* name : {"alpha", "bravo", "charlie"})
            fixture.machines.model()->requestRemove(Machines::id(name));
        QTRY_COMPARE(window->sidebar()->sections()->sections().size(), 1);
        QTRY_VERIFY(shownIn(*window, "productConnectMachine"));
    }

    void oneSshMachineMakesAFlatListAndKeepsConnectionsReachable() {
        Machines fixture(1);
        fixture.machines.start();
        MainWindow* local = fixture.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        fixture.connectAll();
        const QString id = Machines::id("alpha");
        QTRY_VERIFY(fixture.windows.machineWindow(id) != nullptr);
        QCOMPARE(window->sidebar()->sections()->sections().size(), 2);
        QVERIFY(listOnly(*window));
        screenshot(*window, fixture.theme);

        auto* button = window->sidebar()->findChild<QAbstractButton*>("sidebarConnections");
        QVERIFY(button != nullptr);
        QVERIFY(button->isVisibleTo(window->sidebar()));
        button->click();
        QAction* menu = actionNamed(local, QStringLiteral("Connections"));
        QVERIFY(menu != nullptr);
        QTRY_VERIFY(menu->isChecked());
        menu->setChecked(false);
        menu->trigger();
        QTRY_VERIFY(menu->isChecked());
    }

    void switchingKeepsEveryWorkbench() {
        Machines fixture;
        const char* names[] = {"alpha", "bravo", "charlie"};
        for (int index = 0; index < 3; ++index) {
            allowTerminals(*fixture.daemons[index]);
            const QString path = QStringLiteral("/home/dev/%1").arg(names[index]);
            serveRepository(*fixture.daemons[index], path);
            fixture.daemons[index]->answers["session.list"] = listing(
                QStringLiteral("s-%1").arg(names[index]), QString::number(4821 + index), path);
        }
        fixture.machines.start();
        MainWindow* local = fixture.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        fixture.connectAll();
        QTRY_VERIFY(fixture.built());

        const QStringList ids{Machines::id("alpha"), Machines::id("bravo"),
                              Machines::id("charlie")};
        const QStringList paths{"/home/dev/alpha", "/home/dev/bravo", "/home/dev/charlie"};
        QList<MainWindow*> first;
        for (const QString& id : ids)
            first.append(fixture.windows.machineWindow(id));
        // Each machine gets its conversation, a running terminal and unsaved, scrolled text.
        QList<TerminalSession*> sessions;
        for (int index = 0; index < 3; ++index) {
            QVERIFY(fixture.windows.openMachine(ids[index]));
            QVERIFY(openListed(*window, first[index], ids[index], paths[index],
                               QStringLiteral("s-%1").arg(names[index])));
            auto* view = first[index]->findChild<AgentWorkspaceView*>("agentWorkspaceView");
            emit view->terminalRequested();
            TerminalPanel* terminal = nullptr;
            QTRY_VERIFY(terminal = first[index]->findChild<TerminalPanel*>());
            TerminalSession* session = nullptr;
            QTRY_VERIFY(session = terminal->findChild<TerminalSession*>());
            QTRY_VERIFY(session->isRunning());
            sessions.append(session);
            // The first machine stays on its conversation, the others on a tab of their own.
            if (index > 0)
                QVERIFY(unsavedTab(first[index], ids[index].toUtf8()) != nullptr);
        }
        const auto state = [&](const int index) {
            auto* manager = first[index]->findChild<AgentSessionManager*>();
            return stateOfWorkbench(first[index]) +
                   QStringLiteral("\nconversation=%1 terminal=%2 running=%3")
                       .arg(manager->activeConversationId(paths[index]))
                       .arg(reinterpret_cast<quintptr>(sessions[index]))
                       .arg(sessions[index]->isRunning());
        };
        QStringList kept;
        for (int index = 0; index < 3; ++index) {
            QVERIFY(fixture.windows.openMachine(ids[index]));
            QTest::qWait(100);
            kept.append(state(index));
        }
        QVERIFY(kept.at(0) != kept.at(1));
        for (int turn = 0; turn < 50; ++turn) {
            const int index = turn % 3;
            QVERIFY(fixture.windows.openMachine(ids[index]));
            QCOMPARE(window->front(), first[index]);
            QVERIFY(window->windowTitle().contains(first[index]->windowMachine().name));
            QCOMPARE(state(index), kept.at(index));
        }
        QCOMPARE(window->workbenches().size(), 4);
        for (const auto& daemon : fixture.daemons) {
            QCOMPARE(daemon->hellos, 1);
            QCOMPARE(daemon->requests.count("pty.open"), 1);
            QCOMPARE(daemon->requests.count("pty.close"), 0);
        }
    }

    void theSectionsOtherRowsBringTheirMachineForward() {
        Machines fixture;
        fixture.machines.start();
        MainWindow* local = fixture.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        fixture.connectAll();
        QTRY_VERIFY(fixture.built());
        const QString id = Machines::id("alpha");
        MainWindow* machine = fixture.windows.machineWindow(id);
        SidebarRepositoryList* list = window->sidebar()->sections()->list(id);
        QVERIFY(list != nullptr);

        QCOMPARE(window->front(), local);
        emit list->teamRequested(QStringLiteral("team"), id);
        QCOMPARE(window->front(), machine);

        window->showWorkbench(local);
        emit list->attentionRequested(QStringLiteral("/home/dev/app"), id);
        QCOMPARE(window->front(), machine);
    }

    void oneMachineAwayLeavesTheOthers() {
#ifndef Q_OS_UNIX
        QSKIP("The Git recorder is a shell script.");
#endif
        // Folders here: this computer's repository, and one at the path the away machine names,
        // so anything of that machine done on this computer would find it.
        QTemporaryDir folder;
        QTemporaryDir tools;
        const QString root = QFileInfo(folder.path()).canonicalFilePath();
        const QString here = root + "/here";
        const QString decoy = root + "/away-repository";
        const QString git = QStandardPaths::findExecutable("git");
        for (const QString& repository : {here, decoy}) {
            QVERIFY(QDir().mkpath(repository));
            QCOMPARE(QProcess::execute(git, {"-C", repository, "init", "-q"}), 0);
            QVERIFY(writeFile(repository + "/notes.txt", "one\n"));
        }
        // Every Git this process starts, with where it ran.
        const QString log = tools.filePath("git.log");
        QVERIFY(writeFile(tools.filePath("git"),
                          QStringLiteral("#!/bin/sh\necho \"$PWD $*\" >>'%1'\nexec '%2' \"$@\"\n")
                              .arg(log, git)
                              .toUtf8()));
        QVERIFY(QFile::setPermissions(tools.filePath("git"), QFileDevice::ReadOwner |
                                                                 QFileDevice::WriteOwner |
                                                                 QFileDevice::ExeOwner));
        // This computer's engine is a stand-in too.
        FakeDaemon engine(
            QStringLiteral("faifocode-sidebar-local-%1").arg(QCoreApplication::applicationPid()));
        engine.answers["session.list"] = listing("s-here", "1111", here);
        engine.answers["session.transcript_window"] = history("s-here");
        const QString token = tools.filePath("local.token");
        QVERIFY(writeFile(token, faifocode::remote::ssh::testing::token));
        QVERIFY(QFile::setPermissions(token, QFileDevice::ReadOwner | QFileDevice::WriteOwner));
        QList<std::pair<QByteArray, QByteArray>> previous;
        const auto set = [&previous](const char* name, const QByteArray& value) {
            previous.append({name, qgetenv(name)});
            qputenv(name, value);
        };
        const auto restore = qScopeGuard([&previous] {
            for (const auto& [name, value] : std::as_const(previous))
                value.isNull() ? qunsetenv(name) : qputenv(name, value);
        });
        set("PATH", tools.path().toUtf8() + ':' + qgetenv("PATH"));
        set("FAIFOCODE_DAEMON_SOCKET", engine.server.fullServerName().toUtf8());
        set("FAIFOCODE_DAEMON_TOKEN_FILE", token.toUtf8());
        set("FAIFOCODE_DAEMON_EXECUTABLE", QCoreApplication::applicationFilePath().toUtf8());

        Machines fixture;
        serveFile(*fixture.daemons[0], "one\n");
        serveFile(*fixture.daemons[1], "one\n");
        fixture.daemons[0]->takes = [&decoy](QLocalSocket* socket, const QJsonObject& request) {
            if (request.value("message_type").toString() != "workspace.list")
                return false;
            FakeDaemon::answer(
                socket, request,
                {{"ok", true},
                 {"workspaces", QJsonArray{QJsonObject{{"path", decoy}, {"available", true}}}}});
            return true;
        };
        const QString theirPath = QStringLiteral("/home/dev/bravo");
        serveRepository(*fixture.daemons[1], theirPath);
        fixture.daemons[1]->answers["session.list"] = listing("s-bravo", "4822", theirPath);
        fixture.daemons[1]->answers["session.transcript_window"] = history("s-bravo");
        fixture.machines.start();
        MainWindow* local = fixture.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        fixture.connectAll();
        QTRY_VERIFY(fixture.built());
        const QPointer<MainWindow> away = fixture.windows.machineWindow(Machines::id("alpha"));
        MainWindow* bravo = fixture.windows.machineWindow(Machines::id("bravo"));

        // Alpha has a file of its own open and changed before the connection is lost.
        QVERIFY(fixture.windows.openMachine(Machines::id("alpha")));
        away->openFolder(decoy);
        away->openFile(decoy + "/notes.txt");
        EditorWidget* theirs = nullptr;
        QTRY_VERIFY(theirs = editorOf(away, "notes.txt"));
        theirs->replaceAllText("changed\n");

        LocalAccess access(QStringLiteral("away-repository"));
        fixture.links[0]->autoConnect = false;
        fixture.links[0]->setTunnelState(SshTunnel::State::Offline);
        QTRY_VERIFY(sectionOf(*window, Machines::id("alpha")).state !=
                    SidebarSection::State::Connected);
        QCOMPARE(sectionOf(*window, Machines::id("bravo")).state, SidebarSection::State::Connected);
        QCOMPARE(fixture.windows.machineWindow(Machines::id("alpha")), away.data());
        QVERIFY(!sectionOf(*window, Machines::id("alpha")).reason.isEmpty());
        auto* agent = away->findChild<AgentWorkspaceView*>(QStringLiteral("agentWorkspaceView"));
        QVERIFY(agent != nullptr);
        QTRY_VERIFY(!agent->agentAvailable());
        QVERIFY(agent->composerHint().contains(QStringLiteral("not connected")));
        const qsizetype sent = fixture.daemons[0]->requests.size();
        {
            // Saving on the away machine fails and keeps the text.
            Answers answers({QMessageBox::Ok});
            QAction* save = actionNamed(away, QStringLiteral("&Save"));
            QVERIFY(save != nullptr);
            save->trigger();
            QTest::qWait(300);
            QVERIFY(theirs->document().isModified());
        }

        // This computer: a turn, a save and a Git refresh.
        QVERIFY(fixture.windows.openMachine(QStringLiteral("local")) ||
                (window->showWorkbench(local), true));
        local->openFolder(here);
        QVERIFY(openListed(*window, local, QStringLiteral("local"), here, "s-here"));
        QVERIFY(finishTurn(local, engine, "s-here", here));
        local->openFile(here + "/notes.txt");
        EditorWidget* mine = nullptr;
        QTRY_VERIFY(mine = editorOf(local, "here/notes.txt"));
        mine->replaceAllText("two\n");
        const qsizetype logged = contentOf(log).size();
        actionNamed(local, QStringLiteral("&Save"))->trigger();
        QTRY_VERIFY(!mine->document().isModified());
        QCOMPARE(contentOf(here + "/notes.txt"), QByteArray("two\n"));
        QTRY_VERIFY(contentOf(log).mid(logged).contains("status"));

        // The second machine: the same, on its own engine.
        QVERIFY(fixture.windows.openMachine(Machines::id("bravo")));
        QVERIFY(openListed(*window, bravo, Machines::id("bravo"), theirPath, "s-bravo"));
        QVERIFY(finishTurn(bravo, *fixture.daemons[1], "s-bravo", theirPath));
        bravo->openFile(theirPath + "/notes.txt");
        EditorWidget* other = nullptr;
        QTRY_VERIFY(other = editorOf(bravo, "notes.txt"));
        other->replaceAllText("two\n");
        const qsizetype refreshed = fixture.daemons[1]->requests.count("git.run");
        actionNamed(bravo, QStringLiteral("&Save"))->trigger();
        QTRY_COMPARE(fixture.daemons[1]->requests.count("fs.write"), 1);
        QTRY_VERIFY(!other->document().isModified());
        QTRY_VERIFY(fixture.daemons[1]->requests.count("git.run") > refreshed);

        // Still opens, on its last rows, and nothing of it was done on this computer.
        QVERIFY(fixture.windows.openMachine(Machines::id("alpha")));
        QCOMPARE(window->front(), away.data());
        QTest::qWait(300);
        QCOMPARE(fixture.daemons[0]->requests.size(), sent);
        QCOMPARE(access.seen(), QStringList{});
        QVERIFY2(!contentOf(log).contains("away-repository"), contentOf(log).constData());
        QCOMPARE(contentOf(decoy + "/notes.txt"), QByteArray("one\n"));
        // The recorder does see an access, so its silence above means something.
        QVERIFY(QFileInfo::exists(decoy + "/notes.txt"));
        QVERIFY(!access.seen().isEmpty());
    }

    void aSecondWindowShowsTheHolderAndTakesOver() {
        Machines fixture;
        for (const auto& daemon : fixture.daemons)
            daemon->features += "fs.watch/1";
        fixture.machines.start();
        const QPointer<DesktopWindow> first =
            faifocode::testing::shellOf(*fixture.windows.showThisMac());
        fixture.connectAll();
        QTRY_VERIFY(fixture.built());
        const QString id = Machines::id("alpha");

        DesktopWindow* second = fixture.open();
        second->show();
        QCOMPARE(sectionOf(*second, id).state, SidebarSection::State::Elsewhere);
        QCOMPARE(second->workbenches().size(), 1);
        emit second->sidebar()->sections()->showWindowRequested(id);
        QCOMPARE(first->front(), fixture.windows.machineWindow(id));

        QVERIFY(unsavedTab(fixture.windows.machineWindow(id), "mine") != nullptr);
        const FakeDaemon& alpha = *fixture.daemons[0];
        QTRY_COMPARE(lastWatch(alpha), QStringLiteral("fs.watch"));
        {
            Answers answers({QMessageBox::Cancel});
            QVERIFY(!first->close());
            QCOMPARE(answers.asked, 1);
        }
        QVERIFY(second->workbench(id) == nullptr);
        {
            Answers answers({QMessageBox::Discard});
            QVERIFY(first->close());
            QCOMPARE(answers.asked, 1);
        }
        QTRY_VERIFY(second->workbench(id) != nullptr);
        QTRY_VERIFY(fixture.built());
        QCOMPARE(sectionOf(*second, id).state, SidebarSection::State::Connected);
        for (const auto& daemon : fixture.daemons)
            QCOMPARE(daemon->hellos, 1);
        // The closed window's watches are replaced by the new one's, not added to or lost.
        QTRY_COMPARE(lastWatch(alpha), QStringLiteral("fs.watch"));
        QTest::qWait(500);
        QCOMPARE(lastWatch(alpha), QStringLiteral("fs.watch"));
        QCOMPARE(fixture.daemons[0]->hellos, 1);
    }

    // The same folder on two machines: each keeps its conversations under its SSH target,
    // which a new host key does not change.
    void aMachinesConversationsAreSavedApartAndGoWithIt() {
        Machines fixture;
        fixture.machines.start();
        MainWindow* local = fixture.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        fixture.connectAll();
        QTRY_VERIFY(fixture.built());
        const QString folder = QStringLiteral("/srv/repo");
        QStringList keys;
        for (const char* name : {"alpha", "bravo"}) {
            const QString id = Machines::id(name);
            MainWindow* workbench = fixture.windows.machineWindow(id);
            workbench->openFolder(folder);
            auto* manager = workbench->findChild<AgentSessionManager*>();
            QVERIFY(manager != nullptr);
            manager->newSession(folder);
            keys.append(
                agent_message::persistedKey(folder, fixture.machines.sshBackend(id)->targetKey()));
            QTRY_VERIFY(QSettings().contains(keys.constLast()));
        }
        QVERIFY(keys.at(0) != keys.at(1));
        QVERIFY(!QSettings().contains(agent_message::persistedKey(folder)));

        const QString id = Machines::id("alpha");
        fixture.machines.model()->requestRemove(id);
        QTRY_VERIFY(window->sidebar()->sections()->list(id) == nullptr);
        QTRY_VERIFY(!QSettings().contains(keys.at(0)));
        QVERIFY(QSettings().contains(keys.at(1)));
    }

    void aRemovedMachineLosesItsSectionAndWorkbench() {
        Machines fixture;
        fixture.machines.start();
        MainWindow* local = fixture.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        fixture.connectAll();
        QTRY_VERIFY(fixture.built());
        const QString id = Machines::id("alpha");
        const QPointer<MainWindow> workbench = fixture.windows.machineWindow(id);
        QVERIFY(fixture.windows.openMachine(id));

        QVERIFY(unsavedTab(workbench, "mine") != nullptr);
        QPointer<QObject> backend = fixture.machines.sshBackend(id);
        QVERIFY(backend != nullptr);
        {
            Answers answers({QMessageBox::Cancel});
            fixture.machines.model()->requestRemove(id);
            QTRY_COMPARE(answers.asked, 1);
        }
        QVERIFY(workbench != nullptr);
        QVERIFY(fixture.machines.sshBackend(id) == backend);
        QCOMPARE(sectionOf(*window, id).state, SidebarSection::State::Connected);

        bool workbenchWentFirst = false;
        connect(backend, &QObject::destroyed, this,
                [&] { workbenchWentFirst = workbench == nullptr; });
        {
            Answers answers({QMessageBox::Discard});
            fixture.machines.model()->requestRemove(id);
            QTRY_COMPARE(answers.asked, 1);
        }
        QTRY_VERIFY(backend == nullptr);
        QVERIFY(workbenchWentFirst);
        QTRY_VERIFY(workbench == nullptr);
        QCOMPARE(window->front(), local);
        QTRY_VERIFY(window->sidebar()->sections()->list(id) == nullptr);
        QCOMPARE(window->workbenches().size(), 3);
    }

    // Closing takes the other machines' workbenches away and defers their deletion.
    void aClosedWindowCanBeDestroyedAtOnce() {
        Machines fixture;
        fixture.machines.start();
        DesktopWindow* window = faifocode::testing::shellOf(*fixture.windows.showThisMac());
        fixture.connectAll();
        QTRY_VERIFY(fixture.built());
        const QPointer<MainWindow> away = fixture.windows.machineWindow(Machines::id("alpha"));
        QVERIFY(window->close());
        QVERIFY(away != nullptr);
        delete window;
        QVERIFY(away == nullptr);
    }

  private:
    QTemporaryDir settings_;
};

QTEST_MAIN(MachineSidebarWindowTest)
#include "MachineSidebarWindowTest.moc"
