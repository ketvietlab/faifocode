// specs/003 as a whole: one window over this computer and two machines reached over SSH, each a
// real faifoengine of its own with a stand-in provider, so no provider quota is used. All three
// name the same repository path. Run with QT_QPA_PLATFORM=offscreen.
#include "LoopbackDaemon.h"
#include "MachineShell.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "daemon/FakeSshLink.h"
#include "editor/EditorWidget.h"
#include "ssh/SshMachineStore.h"
#include "ui/Theme.h"
#include "workspace/SidebarRepositoryList.h"
#include "workspace/SidebarSections.h"

#include <QAction>
#include <QApplication>
#include <QMessageBox>
#include <QQuickItem>
#include <QQuickView>
#include <QScopeGuard>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using namespace faifocode;
using namespace faifocode::remote::ssh;
using namespace faifocode::remote::ssh::testing;

namespace {

const QStringList kNames{QStringLiteral("local"), QStringLiteral("alpha"), QStringLiteral("bravo")};

// One engine and its data, in folders of its own.
struct Engine {
    SshFixture folder;
    LoopbackDaemon daemon{folder};
    [[nodiscard]] QString socket() const { return folder.path("daemon.sock"); }
    [[nodiscard]] QByteArray token() const { return readToken(folder.path("local.token")); }
};

// The app as main() puts it together: one theme, one set of machines, one registry of windows.
struct App {
    App(const QString& saved, Engine& alpha, Engine& bravo) {
        machines.attachSshBackend(
            saved, [this, &alpha, &bravo](const SshTarget& target) -> std::unique_ptr<SshLink> {
                const bool first = target.alias == "alpha";
                Engine& engine = first ? alpha : bravo;
                auto link = std::make_unique<FakeLink>(engine.socket());
                link->credential = engine.token();
                link->hostKey = QStringLiteral("SHA256:%1").arg(target.alias);
                links[first ? 0 : 1] = link.get();
                return link;
            });
        machines.start();
    }
    ~App() {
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
    ThemeManager theme{*qApp};
    LinuxMachines machines;
    MachineWindows windows{machines, [this] { return open(); }};
    FakeLink* links[2]{};
};

// Answers every question the same way, counting them.
class Answers final : public QObject {
  public:
    explicit Answers(const QMessageBox::StandardButton answer) {
        connect(&timer_, &QTimer::timeout, this, [this, answer] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (box == nullptr || !box->isVisible())
                return;
            ++asked;
            if (auto* button = box->button(answer))
                button->click();
            else
                box->reject();
        });
        timer_.start(20);
    }
    int asked{0};

  private:
    QTimer timer_;
};

SidebarSection::State stateOf(const DesktopWindow& window, const QString& id) {
    for (const SidebarSection& section : window.sidebar()->sections()->sections())
        if (section.id == id)
            return section.state;
    return SidebarSection::State::Offline;
}

// The machine of every row marked as the open conversation, across the whole sidebar.
QStringList selectedRows(const DesktopWindow& window) {
    QStringList machines;
    for (const SidebarSection& section : window.sidebar()->sections()->sections())
        if (const auto* list = window.sidebar()->sections()->list(section.id))
            for (const auto* row : list->findChildren<faifo::SidebarRow*>())
                if (row->property("selectedConversation").toBool() && row->isVisibleTo(list))
                    machines.append(section.id);
    return machines;
}

AgentWorkspaceView* agentOf(const MainWindow* workbench) {
    return workbench->findChild<AgentWorkspaceView*>(QStringLiteral("agentWorkspaceView"));
}

QObject* composerOf(const MainWindow* workbench) {
    auto* view = agentOf(workbench);
    if (view == nullptr || view->quickView() == nullptr ||
        view->quickView()->rootObject() == nullptr)
        return nullptr;
    return view->quickView()->rootObject()->findChild<QObject*>(QStringLiteral("agentPrompt"));
}

QString composerText(const MainWindow* workbench) {
    const auto* prompt = composerOf(workbench);
    return prompt != nullptr ? prompt->property("text").toString() : QStringLiteral("<none>");
}

// The one conversation the engine of this workbench has in `repository`.
QString conversationIn(const MainWindow* workbench, const QString& repository,
                       QString* session = nullptr) {
    const auto* manager = workbench->findChild<AgentSessionManager*>();
    if (manager == nullptr)
        return {};
    for (const QVariant& each : manager->conversations(repository)) {
        const QString started = each.toMap().value("sessionId").toString();
        if (started.isEmpty())
            continue;
        if (session != nullptr)
            *session = started;
        return each.toMap().value("id").toString();
    }
    return {};
}

EditorWidget* unsavedTab(const MainWindow* workbench, const QString& text) {
    for (QAction* action : workbench->findChildren<QAction*>())
        if (action->text() == QStringLiteral("&New Tab")) {
            action->trigger();
            break;
        }
    for (EditorWidget* editor : workbench->findChildren<EditorWidget*>())
        if (editor->document().isUntitled() && !editor->document().isModified()) {
            editor->replaceAllText(text.toUtf8());
            return editor;
        }
    return nullptr;
}

bool unsavedHolds(const MainWindow* workbench, const QString& text) {
    for (EditorWidget* editor : workbench->findChildren<EditorWidget*>())
        if (editor->document().isModified() && editor->text() == text.toUtf8())
            return true;
    return false;
}

} // namespace

class OneWindowEndToEndTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QVERIFY(settings_.isValid());
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
        qputenv("FAIFOCODE_CONVERSATION_WORKTREES",
                settings_.filePath("conversation-worktrees.sqlite").toUtf8());
    }

    void oneWindowWorksOnThreeMachinesThroughACutASecondWindowAndARestart() {
#ifndef Q_OS_UNIX
        QSKIP("The engines' fixtures need a Unix shell.");
#endif
        QSettings().clear();
        Engine engines[3];
        for (Engine& engine : engines) {
            QVERIFY(engine.folder.watch());
            QVERIFY(engine.daemon.start());
        }
        // One path, on every machine.
        QTemporaryDir shared;
        const QString repository = QFileInfo(shared.path()).canonicalFilePath();
        QCOMPARE(QProcess::execute("git", {"-C", repository, "init", "-q"}), 0);
        // This computer's engine is the one the app connects to at launch.
        qputenv("FAIFOCODE_DAEMON_SOCKET", engines[0].socket().toUtf8());
        qputenv("FAIFOCODE_DAEMON_TOKEN_FILE", engines[0].folder.path("local.token").toUtf8());
        qputenv("FAIFOCODE_DAEMON_EXECUTABLE", QCoreApplication::applicationFilePath().toUtf8());
        const auto restore = qScopeGuard([] {
            qunsetenv("FAIFOCODE_DAEMON_SOCKET");
            qunsetenv("FAIFOCODE_DAEMON_TOKEN_FILE");
            qunsetenv("FAIFOCODE_DAEMON_EXECUTABLE");
        });
        const QString saved = settings_.filePath("machines.json");
        {
            SshMachineStore store(saved);
            QVERIFY(store.add({QStringLiteral("alpha"), {}, 0}));
            QVERIFY(store.add({QStringLiteral("bravo"), {}, 0}));
        }

        QStringList ids;
        QStringList sessions;
        const auto draft = [](const int index) { return "draft for " + kNames.at(index); };
        const auto unsaved = [](const int index) { return "unsaved on " + kNames.at(index); };
        const auto dump = [](const char* when) {
            QSettings settings;
            for (const QString& key : settings.allKeys())
                if (key.contains("composerDrafts"))
                    qInfo() << when << key << settings.value(key).toMap().value("text").toString();
        };
        {
            App app(saved, engines[1], engines[2]);
            MainWindow* local = app.windows.showThisMac();
            const QPointer<DesktopWindow> window = faifocode::testing::shellOf(*local);
            QList<MainWindow*> benches;
            connectBoth(app, *window, ids, benches);
            if (QTest::currentTestFailed())
                return;

            // Work on each in turn: a conversation, a half-written message and unsaved text.
            for (int index = 0; index < 3; ++index) {
                MainWindow* bench = benches.at(index);
                window->showWorkbench(bench);
                bench->openFolder(repository);
                auto* manager = bench->findChild<AgentSessionManager*>();
                QVERIFY(manager != nullptr);
                QTRY_VERIFY_WITH_TIMEOUT(agentOf(bench)->agentAvailable(), patience);
                manager->newSession(repository);
                agentOf(bench)->submitConfiguredPrompt("asked on " + kNames.at(index), {});
                QString session;
                QTRY_VERIFY_WITH_TIMEOUT(!conversationIn(bench, repository, &session).isEmpty() &&
                                             !manager->isRunning(repository),
                                         patience);
                sessions.append(session);
                QTRY_VERIFY(composerOf(bench) != nullptr);
                QTRY_VERIFY(composerText(bench).isEmpty());
                QVERIFY(composerOf(bench)->setProperty("text", draft(index)));
                QVERIFY(unsavedTab(bench, unsaved(index)) != nullptr);
            }
            QCOMPARE(QSet<QString>(sessions.cbegin(), sessions.cend()).size(), 3);

qInfo("Checking after the work");
            eachKeepsItsOwn(*window, benches, ids, sessions, repository);
            if (QTest::currentTestFailed())
                return;

            // One machine is cut off; the others work on, and it keeps what it had.
            const int hellosBefore = app.links[0]->opens;
            app.links[0]->autoConnect = false;
            app.links[0]->setTunnelState(SshTunnel::State::Offline);
            QTRY_VERIFY(stateOf(*window, ids.at(1)) != SidebarSection::State::Connected);
            QCOMPARE(stateOf(*window, ids.at(2)), SidebarSection::State::Connected);
            QCOMPARE(app.windows.machineWindow(ids.at(1)), benches.at(1));
            window->showWorkbench(benches.at(1));
            QCOMPARE(composerText(benches.at(1)), draft(1));
            QVERIFY(unsavedHolds(benches.at(1), unsaved(1)));
            window->showWorkbench(benches.at(2));
            QVERIFY(agentOf(benches.at(2))->agentAvailable());
            app.links[0]->autoConnect = true;
            if (app.links[0]->opens == hellosBefore)
                app.links[0]->open();
            QTRY_COMPARE_WITH_TIMEOUT(stateOf(*window, ids.at(1)), SidebarSection::State::Connected,
                                      patience);
            QTRY_VERIFY_WITH_TIMEOUT(agentOf(benches.at(1))->agentAvailable(), patience);
qInfo("Checking after the cut");
            eachKeepsItsOwn(*window, benches, ids, sessions, repository);
            if (QTest::currentTestFailed())
                return;

            // A second window shows that the machines are held by the first.
            const QPointer<DesktopWindow> second = app.open();
            second->show();
            QCOMPARE(second->workbenches().size(), 1);
            for (int index = 1; index < 3; ++index)
                QCOMPARE(stateOf(*second, ids.at(index)), SidebarSection::State::Elsewhere);
            emit second->sidebar()->sections()->showWindowRequested(ids.at(2));
            QCOMPARE(window->front(), benches.at(2));
            QVERIFY(second->close());
            delete second.data();

            // Quitting asks about the unsaved text; Cancel keeps everything, Discard quits.
            {
                Answers answers(QMessageBox::Cancel);
                QVERIFY(!window->close());
                QCOMPARE(answers.asked, 1);
            }
qInfo("Checking after cancelling the quit");
            eachKeepsItsOwn(*window, benches, ids, sessions, repository);
            if (QTest::currentTestFailed())
                return;
            {
                dump("before quit");
                Answers answers(QMessageBox::Discard);
                QVERIFY(window->close());
                QCOMPARE(answers.asked, 3);
                dump("after close");
            }
        }

        dump("after quit");
        // Started again: each conversation and its half-written message are where they were.
        App app(saved, engines[1], engines[2]);
        MainWindow* local = app.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        QStringList again;
        QList<MainWindow*> benches;
        connectBoth(app, *window, again, benches);
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(again, ids);
        for (int index = 0; index < 3; ++index) {
            window->showWorkbench(benches.at(index));
            benches.at(index)->openFolder(repository);
        }
qInfo("Checking after the restart");
        eachKeepsItsOwn(*window, benches, ids, sessions, repository);
    }

  private:
    // Connects both machines; `ids` and `benches` are this computer, alpha and bravo in order.
    static void connectBoth(App& app, DesktopWindow& window, QStringList& ids,
                            QList<MainWindow*>& benches) {
        for (const auto& row : app.machines.model()->machines())
            app.machines.model()->requestConnect(row.id);
        QTRY_VERIFY_WITH_TIMEOUT(window.workbenches().size() == 3, patience);
        ids = {QStringLiteral("local"), {}, {}};
        for (const auto& row : app.machines.model()->machines())
            ids[row.sshTarget == "alpha" ? 1 : 2] = row.id;
        benches = {window.workbench(ids.at(0)), app.windows.machineWindow(ids.at(1)),
                   app.windows.machineWindow(ids.at(2))};
        for (MainWindow* bench : std::as_const(benches))
            QVERIFY(bench != nullptr);
    }

    // Opens each machine's conversation from its sidebar row and finds what was left there: its
    // own conversation and message, and one marked row in the whole sidebar.
    static void eachKeepsItsOwn(DesktopWindow& window, const QList<MainWindow*>& benches,
                                const QStringList& ids, const QStringList& sessions,
                                const QString& repository) {
        for (int index = 0; index < 3; ++index) {
            MainWindow* bench = benches.at(index);
            qInfo() << kNames.at(index) << "scope" << agentOf(bench)->composerScope() << "shows"
                    << composerText(bench);
            const auto* manager = bench->findChild<AgentSessionManager*>();
            QString session;
            QString id;
            QTRY_VERIFY_WITH_TIMEOUT(!(id = conversationIn(bench, repository, &session)).isEmpty(),
                                     patience);
            QCOMPARE(session, sessions.at(index));
            auto* list = window.sidebar()->sections()->list(ids.at(index));
            QVERIFY(list != nullptr);
            emit list->conversationRequested(repository, id, ids.at(index));
            QTRY_COMPARE(window.front(), bench);
            QTRY_COMPARE(manager->activeConversationId(repository), id);
            QTRY_COMPARE_WITH_TIMEOUT(composerText(bench), "draft for " + kNames.at(index),
                                      patience);
            QTRY_COMPARE_WITH_TIMEOUT(selectedRows(window), QStringList{ids.at(index)}, patience);
        }
    }

    QTemporaryDir settings_;
};

QTEST_MAIN(OneWindowEndToEndTest)
#include "OneWindowEndToEndTest.moc"
