#include "FaifoDialog.h"
#include "FaifoSidebarTree.h"
#include "FakeMachineBackend.h"
#include "FakeRelayLink.h"
#include "MachineHosts.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/McpToolResultMedia.h"
#include "app/MachineWindows.h"
#include "app/MainWindow.h"
#include "app/RepositoryRouter.h"
#include "browser/BrowserTabs.h"
#include "control/ControlV2Client.h"
#include "daemon/FakeSshLink.h"
#include "machine/MachineCatalog.h"
#include "machine/MachineComposition.h"
#include "machine/MachineSelection.h"
#include "machine/MachineWorkspaceView.h"
#include "remote/LinuxMachineModel.h"
#include "remote/LinuxMachines.h"
#include "remote/LinuxMachinesSection.h"
#include "remote/RemoteControlView.h"
#include "ssh/SshMachineBackend.h"
#include "ssh/SshMachineStore.h"
#include "ui/Theme.h"
#include "workspace/ActivityBar.h"

#include <QAction>
#include <QComboBox>
#include <QFrame>
#include <QJsonArray>
#include <QLabel>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>
#include <vector>

namespace faifocode::remote {
class RemoteControlTestAccess {
  public:
    static void signIn(ControlV2Client& client) {
        client.credential_.insert(QStringLiteral("deviceId"), QStringLiteral("test-desktop"));
    }
    static void entitle(ControlV2Client& client, const QJsonArray& entitlements) {
        client.credential_.insert(QStringLiteral("entitlements"), entitlements);
    }
};
} // namespace faifocode::remote

using namespace faifocode;
using namespace faifocode::test;

namespace {

QStringList sidebarTitles(const MainWindow& window) {
    QStringList titles;
    for (const auto* row : window.findChildren<faifo::SidebarRow*>())
        if (row->isVisibleTo(&window))
            titles.append(row->text());
    return titles;
}

bool shown(const QWidget* widget) { return widget != nullptr && !widget->isHidden(); }

QJsonObject refusedListing(const QString& code) {
    return {{"ok", false}, {"error_code", code}, {"error_message", "No worktrees now."}};
}

// The window of a machine whose daemon is a stand-in. It has three conversations, two of them in
// one worktree, and cannot say yet which worktree their agents run in.
struct AskedWindow {
    static constexpr auto app = "/home/dev/app";
    // Longer than the window waits between two questions.
    static constexpr int nextQuestion = 3'500;

    QTemporaryDir directory;
    QString name{
        QStringLiteral("faifocode-asked-window-%1").arg(QCoreApplication::applicationPid())};
    remote::ssh::testing::FakeDaemon daemon{name};
    std::unique_ptr<remote::ssh::SshMachineStore> store;
    std::unique_ptr<remote::ssh::SshMachineBackend> backend;
    ThemeManager theme{*qApp};
    std::unique_ptr<MainWindow> window;

    explicit AskedWindow(const QString& refusal) {
        const auto session = [](const char* id, const char* path) {
            return QJsonObject{{"session_id", id},
                               {"worktree_path", path},
                               {"session_generation", 1},
                               {"state", "ready"},
                               {"last_event_cursor", 1}};
        };
        daemon.answers["session.list"] = {
            {"ok", true},
            {"transcript_window_version", 1},
            {"sessions", QJsonArray{session("one", app), session("two", app),
                                    session("elsewhere", "/home/dev/other")}}};
        // The history itself is not needed, only that reading it is over.
        daemon.answers["session.transcript_window"] = {{"ok", false},
                                                       {"error_message", "The disk is busy."}};
        daemon.answers["session.worktrees"] = refusedListing(refusal);
    }
    bool start() {
        const remote::ssh::SshTarget target{"devbox", "dev", 2222};
        store = std::make_unique<remote::ssh::SshMachineStore>(directory.filePath("machines.json"));
        if (!store->add(target))
            return false;
        backend = std::make_unique<remote::ssh::SshMachineBackend>(
            target, store.get(), std::make_unique<remote::ssh::testing::FakeLink>(name));
        backend->connectToHost();
        if (!QTest::qWaitFor([this] { return backend->connectionState() == State::Connected; }))
            return false;
        window = std::make_unique<MainWindow>(
            theme, WindowMachine{"fp-asked", "devbox", backend->daemonClient()});
        window->show();
        return open("one", app);
    }
    [[nodiscard]] AgentWorkspaceView& view() const {
        return *window->findChild<AgentWorkspaceView*>("agentWorkspaceView");
    }
    // Opens a conversation and restores its history, which asks for the agent's worktree again.
    // Returns once the image slot says why it is empty.
    [[nodiscard]] bool open(const QString& session, const QString& path) const {
        auto* manager = window->findChild<AgentSessionManager*>();
        const auto id = [&] {
            for (const auto& value : manager->conversations(path))
                if (value.toMap().value("sessionId") == session)
                    return value.toMap().value("id").toString();
            return QString{};
        };
        if (!QTest::qWaitFor([&] { return !id().isEmpty(); }))
            return false;
        const QString conversation = id();
        emit window->findChild<ActivityBar*>()->conversationRequested(path, conversation, "local");
        if (!QTest::qWaitFor([&] {
                const auto history = manager->historyState(path);
                return view().activePath() == path &&
                       manager->activeConversationId(path) == conversation &&
                       !history.value("error").toString().isEmpty() &&
                       !history.value("loading").toBool();
            }))
            return false;
        emit manager->messagesReset(path, {});
        return QTest::qWaitFor([this] { return saysWhy(); });
    }
    // The machine can name the worktree again.
    void answerWith(const QString& path, const int revision) {
        daemon.answers["session.worktrees"] = {{"ok", true},
                                               {"context_revision", revision},
                                               {"worktree_path", path},
                                               {"current_branch", "main"}};
    }
    // The shown agent moves from a known worktree while the machine refuses to say where to.
    // Returns once the image slot says why it is empty.
    [[nodiscard]] bool moveAgent(const QString& refusal) {
        answerWith(app, 1);
        if (!QTest::qWaitFor([this] { return view().executionCheckoutKnown(); }))
            return false;
        daemon.answers["session.worktrees"] = refusedListing(refusal);
        reportMove(2);
        return QTest::qWaitFor([this] { return saysWhy(); });
    }
    // The machine reports that the shown agent moved.
    void reportMove(const int revision) const {
        emit backend->daemonClient()->eventReceived(
            {{"session_id", "one"},
             {"cursor", 1'000 + revision},
             {"payload", QJsonObject{{"event_type", "conversation.context_changed"},
                                     {"data", QJsonObject{{"context_revision", revision}}}}}});
    }
    [[nodiscard]] QVariantMap image() const {
        return view().machineImage(mcp_media::machineImageSource(QString(app) + "/shot.png"));
    }
    [[nodiscard]] bool saysWhy() const {
        return image().value("reason").toString().contains("which worktree");
    }
    [[nodiscard]] qsizetype questions() const { return daemon.requests.count("session.worktrees"); }
};

} // namespace

// ADR 0119 in the window: the picker's machine drives the sidebar and the Agent Workspace, every
// way into the Agent Workspace shows that machine, and This Mac comes back as it was.
class MachineWindowTest final : public QObject {
    Q_OBJECT

  private:
    QTemporaryDir settings_;
    QTemporaryDir workspace_;

  private slots:
    void initTestCase() {
        QVERIFY(settings_.isValid() && workspace_.isValid());
        QStandardPaths::setTestModeEnabled(true); // Connections' SSH store stays out of the user's
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        qputenv("FAIFOCODE_CONVERSATION_WORKTREES",
                QDir(settings_.path()).filePath("conversation-worktrees.sqlite").toUtf8());
        // Never the engine this computer may be running.
        qputenv("FAIFOCODE_DAEMON_SOCKET", settings_.filePath("no-daemon").toUtf8());
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
    }

    void thePickedMachineDrivesTheWindow() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(workspace_.path());
        window.resize(1100, 760);
        window.show();
        auto* bar = window.findChild<ActivityBar*>();
        QVERIFY(bar != nullptr);
        FakeMachineBackend ssh("fp-ssh", Route::Ssh);
        ssh.answer = sshHost();
        MachineSelection* selection = window.machineComposition()->selection();
        selection->setBackend("fp-ssh", &ssh);

        emit bar->machineRequested("fp-ssh");
        auto* view = window.machineComposition()->existingView();
        QVERIFY(shown(view));
        QTRY_VERIFY(sidebarTitles(window).contains("Fix the build"));
        QVERIFY(!shown(window.findChild<AgentWorkspaceView*>("agentWorkspaceView")));

        // A sidebar row opens on the machine; its transcript is the machine's.
        emit bar->conversationRequested("/home/dev/app-fix", "linux-1", "local");
        QTRY_COMPARE(transcriptRows(*view), (QStringList{"Build it", "Built on Linux."}));
        QCOMPARE(ssh.calls("transcriptWindow").size(), 1);

        // View > Agent Workspace and the compact window keep the machine's workspace.
        for (auto* action : window.findChildren<QAction*>())
            if (action->text() == QStringLiteral("Agent Workspace")) {
                action->setChecked(false);
                action->setChecked(true);
            }
        QVERIFY(shown(view));
        QVERIFY(!shown(window.findChild<AgentWorkspaceView*>("agentWorkspaceView")));
        emit bar->modeRequested(ActivityBar::Mode::AgentWorkspace);
        QVERIFY(shown(view));
        QVERIFY(!shown(window.findChild<AgentWorkspaceView*>("agentWorkspaceView")));

        // The backend going away keeps the machine picked, Offline, with no local lists.
        ssh.setState(State::Offline, "Host unreachable.");
        QTRY_VERIFY(!sidebarTitles(window).contains("Fix the build"));
        QCOMPARE(selection->machineId(), QStringLiteral("fp-ssh"));
        ssh.setState(State::Connected);
        QTRY_VERIFY(sidebarTitles(window).contains("Fix the build"));

        // This Mac again: the machine's workspace hides and the conversation is let go.
        emit bar->machineRequested("local");
        QCOMPARE(selection->machineId(), QStringLiteral("local"));
        QVERIFY(!shown(view));
        QVERIFY(shown(window.findChild<AgentWorkspaceView*>("agentWorkspaceView")));
        QTRY_VERIFY(!sidebarTitles(window).contains("Fix the build"));
        QCOMPARE(ssh.closed, (QStringList{"linux-1"}));
        // This Mac's agent workspace brings the tabs for its agent's pages (browser_tab.view/1).
        QVERIFY(window.findChild<faifocode::browser::BrowserTabs*>() != nullptr);
    }

    // Git on the machine fails for a moment: the slot says so at once, and the window asks again
    // until there is an answer.
    void theWorktreeIsAskedForUntilItIsKnown() {
        AskedWindow asked("worktree_unavailable");
        QVERIFY(asked.start());
        // A machine's window has its agent workspace and no page tabs: it shows no Show Browser
        // and asks nothing about browser_tab.
        QVERIFY(asked.window->findChild<faifocode::browser::BrowserTabs*>() == nullptr);
        const auto first = asked.questions();
        QTRY_VERIFY(asked.questions() >= first + 2);
        QVERIFY(asked.saysWhy());
        asked.answerWith(AskedWindow::app, 1);
        QTRY_VERIFY(asked.view().executionCheckoutKnown());
        QVERIFY(!asked.saysWhy());
        const auto answered = asked.questions();
        QTest::qWait(AskedWindow::nextQuestion);
        QCOMPARE(asked.questions(), answered);
    }

    // The same while the conversation stays open and its agent moves to another worktree.
    void theWorktreeIsAskedForAfterAMove() {
        AskedWindow asked("worktree_unavailable");
        QVERIFY(asked.start());
        QVERIFY(asked.moveAgent("worktree_unavailable"));
        const auto moved = asked.questions();
        QTRY_VERIFY(asked.questions() >= moved + 2);
        QVERIFY(asked.saysWhy());
        const QString target = QStringLiteral("/home/dev/app-fix");
        asked.answerWith(target, 2);
        QTRY_VERIFY(asked.view().executionCheckoutKnown());
        QCOMPARE(asked.view().executionPath(), target);
        QVERIFY(!asked.saysWhy());
        const auto answered = asked.questions();
        QTest::qWait(AskedWindow::nextQuestion);
        QCOMPARE(asked.questions(), answered);
    }

    // The answer about the second move is slower than the next question about the first.
    void aSecondMoveEndsTheQuestionsAboutTheFirst() {
        AskedWindow asked("worktree_unavailable");
        QVERIFY(asked.start());
        QVERIFY(asked.moveAgent("worktree_unavailable"));
        const auto moved = asked.questions();
        QTRY_VERIFY(asked.questions() > moved);
        // The next question is now about two seconds away.
        asked.daemon.heldOperation = "session.worktrees";
        const auto first = asked.questions();
        asked.reportMove(3);
        QTRY_COMPARE(asked.daemon.held.size(), 1);
        QTest::qWait(AskedWindow::nextQuestion);
        QCOMPARE(asked.questions(), first + 1);
        const QString target = QStringLiteral("/home/dev/app-fix");
        asked.answerWith(target, 3);
        asked.daemon.release();
        QTRY_VERIFY(asked.view().executionCheckoutKnown());
        QCOMPARE(asked.view().executionPath(), target);
    }

    // Every order of answers to the questions that can wait at once. A step is the question
    // (2 and 3: the moves, r: the window's own, asked when the repositories change) and its
    // answer (ok, busy: worktree_unavailable, gone: another error).
    void theNewestQuestionDecides_data() {
        QTest::addColumn<QString>("asked");
        QTest::addColumn<QString>("answers");
        QTest::addColumn<QString>("outcome");
        const QHash<QString, QString> outcomes{
            {"ok", "known"}, {"busy", "asks"}, {"gone", "rests"}};
        const QStringList kinds{"ok", "busy", "gone"};
        for (const auto& first : kinds)
            for (const auto& second : kinds)
                for (const bool reversed : {false, true}) {
                    const QString two = "2" + first;
                    const QString three = "3" + second;
                    const QString order = reversed ? three + " " + two : two + " " + three;
                    QTest::newRow(qPrintable(order)) << "2 3" << order << outcomes.value(second);
                }
        const auto retried = [](const char* asked, const char* answers, const char* outcome) {
            QTest::addRow("asked %s, answered %s", asked, answers) << asked << answers << outcome;
        };
        // Asked after both moves, the window's own question is the newest.
        retried("2 3 r", "2busy 3busy rbusy", "asks");
        retried("2 3 r", "rbusy 3busy 2busy", "asks");
        retried("2 3 r", "rbusy 3gone 2gone", "asks");
        retried("2 3 r", "3gone 2gone rbusy", "asks");
        retried("2 3 r", "3busy 2busy rgone", "rests");
        retried("2 3 r", "rgone 3busy 2busy", "rests");
        retried("2 3 r", "rok 3busy 2gone", "known");
        retried("2 3 r", "3ok rbusy 2busy", "known");
        // Asked between them, it is about where the agent was before the second.
        retried("2 r 3", "3busy rgone 2gone", "asks");
        retried("2 r 3", "rbusy 2busy 3gone", "rests");
        retried("2 r 3", "3gone rbusy 2busy", "rests");
        retried("2 r 3", "3ok rbusy 2busy", "known");
    }

    void theNewestQuestionDecides() {
        QFETCH(QString, asked);
        QFETCH(QString, answers);
        QFETCH(QString, outcome);
        AskedWindow window("worktree_unavailable");
        QVERIFY(window.start());
        // Without an own question the agent moves from a known worktree.
        if (!asked.contains('r')) {
            window.answerWith(AskedWindow::app, 1);
            QTRY_VERIFY(window.view().executionCheckoutKnown());
        }
        auto& held = window.daemon.held;
        window.daemon.heldOperation = "session.worktrees";
        QHash<QChar, std::pair<QPointer<QLocalSocket>, QJsonObject>> waiting;
        for (const auto& question : asked.split(' ')) {
            if (question == "r")
                emit window.backend->daemonClient()->noticeReceived("workspace.repository.changed",
                                                                    {});
            else
                window.reportMove(question.toInt());
            QTRY_COMPARE(held.size(), 1);
            waiting.insert(question.front(), held.takeFirst());
        }

        const QString target = QStringLiteral("/home/dev/app-fix");
        const auto answer = [&](const auto& question, const QJsonObject& reply) {
            QVERIFY(question.first);
            remote::ssh::testing::FakeDaemon::answer(question.first, question.second, reply);
        };
        for (const auto& step : answers.split(' ')) {
            const QString kind = step.sliced(1);
            // The first move's own answer names where the agent no longer is.
            if (kind == "ok")
                window.answerWith(step.front() == '2' ? QString("/home/dev/app-old") : target,
                                  step.front() == '2' ? 2 : 3);
            answer(waiting.value(step.front()),
                   kind == "ok" ? window.daemon.answers.value("session.worktrees")
                                : refusedListing(kind == "busy" ? "worktree_unavailable"
                                                                : "session_not_found"));
            // Each answer is handled before the next one comes.
            QTest::qWait(50);
        }

        if (outcome == "known") {
            QTRY_VERIFY(window.view().executionCheckoutKnown());
            QCOMPARE(window.view().executionPath(), target);
            return;
        }
        QTRY_VERIFY(window.saysWhy());
        if (outcome == "rests") {
            QTest::qWait(AskedWindow::nextQuestion);
            QCOMPARE(held.size(), 0);
            QVERIFY(window.saysWhy());
            return;
        }
        QTRY_COMPARE(held.size(), 1);
        // One question at a time: while this one waits, nothing else asks.
        QTest::qWait(1'000);
        QCOMPARE(held.size(), 1);
        window.answerWith(target, 3);
        window.daemon.release();
        QTRY_VERIFY(window.view().executionCheckoutKnown());
        QCOMPARE(window.view().executionPath(), target);
    }

    void anotherErrorAfterAMoveIsNotAskedAgain() {
        AskedWindow asked("worktree_unavailable");
        QVERIFY(asked.start());
        QVERIFY(asked.moveAgent("session_not_found"));
        const auto refused = asked.questions();
        QTest::qWait(AskedWindow::nextQuestion);
        QCOMPARE(asked.questions(), refused);
        QVERIFY(asked.saysWhy());
    }

    // Any other refusal would be the same the next time.
    void anotherErrorIsNotAskedAgain() {
        AskedWindow asked("session_not_found");
        QVERIFY(asked.start());
        const auto refused = asked.questions();
        QVERIFY(refused > 0);
        QTest::qWait(AskedWindow::nextQuestion);
        QCOMPARE(asked.questions(), refused);
        QVERIFY(asked.saysWhy());
    }

    void anotherConversationEndsTheQuestions_data() {
        QTest::addColumn<QString>("session");
        QTest::addColumn<QString>("path");
        QTest::addColumn<bool>("moved");
        QTest::newRow("same worktree") << "two" << AskedWindow::app << false;
        QTest::newRow("another worktree") << "elsewhere" << "/home/dev/other" << false;
        QTest::newRow("same worktree, after a move") << "two" << AskedWindow::app << true;
        QTest::newRow("another worktree, after a move") << "elsewhere" << "/home/dev/other" << true;
    }

    // The conversation opened next is refused for good, so any later question is the first one's.
    void anotherConversationEndsTheQuestions() {
        QFETCH(QString, session);
        QFETCH(QString, path);
        QFETCH(bool, moved);
        AskedWindow asked("worktree_unavailable");
        QVERIFY(asked.start());
        QVERIFY(!moved || asked.moveAgent("worktree_unavailable"));
        const auto first = asked.questions();
        QTRY_VERIFY(asked.questions() > first);
        // The next question is now about two seconds away.
        QTest::qWait(200);
        asked.daemon.answers["session.worktrees"] = refusedListing("session_not_found");
        const auto before = asked.questions();
        QVERIFY(asked.open(session, path));
        QTRY_VERIFY(asked.questions() > before);
        QTest::qWait(200);
        const auto opened = asked.questions();
        QTest::qWait(AskedWindow::nextQuestion);
        QCOMPARE(asked.questions(), opened);
    }

    void theQuestionsEndWithTheWait_data() {
        QTest::addColumn<bool>("moved");
        QTest::newRow("opened") << false;
        QTest::newRow("moved") << true;
    }

    // The window waits 45 seconds for an answer, then leaves the reason in place.
    void theQuestionsEndWithTheWait() {
        QFETCH(bool, moved);
        AskedWindow asked("worktree_unavailable");
        QVERIFY(asked.start());
        QVERIFY(!moved || asked.moveAgent("worktree_unavailable"));
        QTest::qWait(40'000);
        const auto late = asked.questions();
        QTRY_VERIFY(asked.questions() > late);
        QTest::qWait(6'000);
        const auto last = asked.questions();
        QTest::qWait(AskedWindow::nextQuestion);
        QCOMPARE(asked.questions(), last);
        QVERIFY(asked.saysWhy());
    }

    // The window is busy when the next question is due, until after the 45 seconds.
    void aLateQuestionIsNotAsked() {
        AskedWindow asked("worktree_unavailable");
        QVERIFY(asked.start());
        QTest::qWait(35'000);
        const auto before = asked.questions();
        QTRY_VERIFY(asked.questions() > before);
        // Long enough for the refusal to arrive, which sets the time of the next question.
        QTest::qWait(300);
        const auto last = asked.questions();
        QTest::qSleep(11'000);
        QTest::qWait(AskedWindow::nextQuestion);
        QCOMPARE(asked.questions(), last);
        QVERIFY(asked.saysWhy());
    }

    void aMachineWithoutABackendShowsNoLocalLists() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(workspace_.path());
        window.show();
        FakeMachineBackend ssh("fp-late", Route::Ssh);
        ssh.answer = sshHost();
        MachineSelection* selection = window.machineComposition()->selection();

        // Picked before Connections registers a route: nothing is listed, and the selection
        // does not bounce back to This Mac.
        selection->select("fp-late");
        QCOMPARE(selection->machineId(), QStringLiteral("fp-late"));
        QCOMPARE(selection->backend(), nullptr);
        QVERIFY(!sidebarTitles(window).contains("Fix the build"));

        // The route arriving binds it.
        selection->setBackend("fp-late", &ssh);
        QTRY_COMPARE(ssh.calls("listConversations").size(), 1);
        QVERIFY(shown(window.machineComposition()->existingView()));
        QTRY_VERIFY(sidebarTitles(window).contains("Fix the build"));
    }

    // The app's one set of Linux machines (ADR 0119): main() attaches and starts it once, and
    // every window reads from it. Two windows share one backend per machine (one SSH tunnel, one
    // Relay link and so one outbox writer per host), a prompt opens in one window only, and
    // closing a window leaves the other connected.
    void twoWindowsShareOneSetOfLinuxMachines() {
        QTemporaryDir store;
        const QString socket =
            QStringLiteral("faifocode-machine-shared-%1").arg(QCoreApplication::applicationPid());
        remote::ssh::testing::FakeDaemon daemon(socket);
        int tunnels = 0;
        int relayLinks = 0;
        auto shared = std::make_unique<LinuxMachines>();
        shared->attachSshBackend(
            store.filePath("machines.json"),
            [socket,
             &tunnels](const remote::ssh::SshTarget&) -> std::unique_ptr<remote::ssh::SshLink> {
                ++tunnels;
                return std::make_unique<remote::ssh::testing::FakeLink>(socket);
            });
        shared->attachRelayBackend([&relayLinks](const QString& relayId) {
            ++relayLinks;
            return std::make_unique<testing::FakeRelayLink>(relayId);
        });
        shared->start();

        ThemeManager theme(*qApp);
        auto first = std::make_unique<MainWindow>(theme);
        MainWindow second(theme);
        for (MainWindow* window : {first.get(), &second}) {
            window->openFolder(workspace_.path());
            window->resize(1100, 760);
            window->show();
            window->useLinuxMachines(shared.get());
            auto* connections = window->findChild<RemoteControlView*>();
            QVERIFY(connections != nullptr);
            QVERIFY(!shown(connections)); // the picker lists them before Connections opens
            QCOMPARE(connections->linuxMachines()->model(), shared->model());
        }

        // One SSH tunnel, registered in both windows' MachineSelection.
        shared->model()->requestSshConnect("build-node-01");
        const QString id = daemon.fingerprint;
        MachineSelection* firstSelection = first->machineComposition()->selection();
        MachineSelection* secondSelection = second.machineComposition()->selection();
        QTRY_VERIFY(firstSelection->backendFor(id) != nullptr &&
                    secondSelection->backendFor(id) != nullptr);
        QCOMPARE(firstSelection->backendFor(id), secondSelection->backendFor(id));
        QCOMPARE(firstSelection->backendFor(id), shared->machineBackend(id));
        QCOMPARE(tunnels, 1);

        // One Relay link per host once the account is entitled, in both windows too.
        remote::RemoteControlTestAccess::signIn(*shared->client_);
        remote::RemoteControlTestAccess::entitle(*shared->client_,
                                                 QJsonArray{QStringLiteral("ketplus.relay")});
        shared->loading_ = true; // keeps the Relay list request off the network
        shared->syncEntitlement();
        QVERIFY(shared->model()->relayEntitled());
        shared->relay_->setListed({{QStringLiteral("relay-1"), QStringLiteral("SHA256:relayHost"),
                                    QStringLiteral("builder"), QDateTime::currentDateTimeUtc()}});
        QTRY_VERIFY(secondSelection->backendFor("SHA256:relayHost") != nullptr);
        QCOMPARE(firstSelection->backendFor("SHA256:relayHost"),
                 secondSelection->backendFor("SHA256:relayHost"));
        QCOMPARE(relayLinks, 1);

        // Connections is shown in the second window: a prompt opens its card there, once.
        auto* secondBar = second.findChild<ActivityBar*>();
        emit secondBar->modeRequested(ActivityBar::Mode::Remote);
        shared->model()->promptSshConnect("build-node-01");
        const auto cards = [](MainWindow& window) {
            return window.findChildren<faifo::Dialog*>(QStringLiteral("linuxPairingDialog")).size();
        };
        QTRY_COMPARE(cards(second), 1);
        QCOMPARE(cards(*first), 0);
        delete second.findChild<faifo::Dialog*>(QStringLiteral("linuxPairingDialog"));

        // A Disconnect and a Connect made in the first window show in the second window's rows.
        const auto stateIn = [&id](MainWindow& window) {
            for (auto* row : window.findChildren<QFrame*>(QStringLiteral("linuxMachineRow")))
                if (row->property("machineId").toString() == id)
                    if (auto* state = row->findChild<QLabel*>(QStringLiteral("linuxMachineState")))
                        return state->text();
            return QString();
        };
        first->findChild<RemoteControlView*>()->linuxMachines()->model()->requestDisconnect(id);
        QTRY_VERIFY(stateIn(second).contains(QStringLiteral("Offline")));
        QCOMPARE(stateIn(*first), stateIn(second));
        first->findChild<RemoteControlView*>()->linuxMachines()->model()->requestConnect(id);
        QTRY_VERIFY(stateIn(second).contains(QStringLiteral("Connected")));
        QCOMPARE(tunnels, 1);

        // Closing the first window neither drops nor restarts a connection.
        first.reset();
        QCOMPARE(shared->model()->machine(id)->state, LinuxMachine::State::Connected);
        QCOMPARE(secondSelection->backendFor(id), shared->machineBackend(id));
        QCOMPARE(tunnels, 1);
        QCOMPARE(relayLinks, 1);
        QTest::qWait(50);
        QCOMPARE(shared->model()->machine(id)->state, LinuxMachine::State::Connected);
        emit secondBar->machineRequested("local");

        // Quitting without closing the window first: the set goes before the window, as in
        // main(). The window stays usable, with no machines, until it is destroyed.
        shared.reset();
        auto* section = second.findChild<RemoteControlView*>()->linuxMachines();
        QVERIFY(section->machines() == nullptr);
        QCOMPARE(secondSelection->backendFor(id), nullptr);
        emit secondBar->modeRequested(ActivityBar::Mode::Remote);
        QTest::qWait(20);
    }

    // Connections registers each listed machine's backend (MainWindowRemote's syncBackends call
    // site). A machine picked before its backend exists shows its workspace once Connections
    // registers it; a listed machine without a backend keeps Connections open without bouncing
    // to This Mac; This Mac comes back.
    void connectionsRegistersThePickedMachine() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(workspace_.path());
        window.resize(1100, 760);
        window.show();
        auto* bar = window.findChild<ActivityBar*>();
        emit bar->modeRequested(ActivityBar::Mode::Remote);
        auto* connections = window.findChild<RemoteControlView*>();
        QVERIFY(shown(connections));
        LinuxMachinesSection* section = connections->linuxMachines();
        QTemporaryDir store;
        const QString socket =
            QStringLiteral("faifocode-machine-window-%1").arg(QCoreApplication::applicationPid());
        remote::ssh::testing::FakeDaemon daemon(socket);
        section->attachSshBackend(
            store.filePath("machines.json"),
            [socket](const remote::ssh::SshTarget&) -> std::unique_ptr<remote::ssh::SshLink> {
                return std::make_unique<remote::ssh::testing::FakeLink>(socket);
            });
        MachineSelection* selection = window.machineComposition()->selection();
        section->model()->upsert({.id = "fp-idle", .name = "idle-node"});

        // Picked from the picker with no backend: Connections opens on it, nothing is listed.
        emit bar->machineRequested("fp-idle");
        QCOMPARE(selection->machineId(), QStringLiteral("fp-idle"));
        QCOMPARE(selection->backend(), nullptr);
        QVERIFY(shown(connections));
        QVERIFY(window.machineComposition()->catalog()->repositories().isEmpty());

        // Connecting a machine over SSH registers its backend; picking it shows its workspace.
        section->model()->requestSshConnect("build-node-01");
        const QString id = daemon.fingerprint;
        QTRY_VERIFY(selection->backendFor(id) != nullptr);
        QCOMPARE(selection->machineId(), QStringLiteral("fp-idle")); // not re-picked
        emit bar->machineRequested(id);
        auto* view = window.machineComposition()->existingView();
        QVERIFY(shown(view));
        QVERIFY(!shown(connections));
        QTRY_VERIFY(daemon.requests.contains("workspace.list"));
        QTRY_COMPARE(window.machineComposition()->catalog()->repositories().size(), 1);

        // Back to the machine without a backend, from that remote workspace: Connections opens
        // on it, with no re-entry into This Mac and none of the other machine's lists.
        emit bar->machineRequested("fp-idle");
        QCOMPARE(selection->machineId(), QStringLiteral("fp-idle"));
        QVERIFY(shown(connections));
        QVERIFY(!shown(view));
        QVERIFY(window.machineComposition()->catalog()->repositories().isEmpty());

        // Connections registering its backend later shows its workspace, still not This Mac.
        FakeMachineBackend late("fp-idle", Route::Relay);
        late.answer = sshHost();
        selection->syncBackends({"fp-idle", id}, [&](const QString& machine) {
            return machine == "fp-idle" ? &late : section->machineBackend(machine);
        });
        QVERIFY(shown(view));
        QTRY_COMPARE(late.calls("listConversations").size(), 1);
        QCOMPARE(selection->machineId(), QStringLiteral("fp-idle"));

        emit bar->machineRequested("local");
        QCOMPARE(selection->machineId(), QStringLiteral("local"));
        QVERIFY(shown(window.findChild<AgentWorkspaceView*>("agentWorkspaceView")));
        QVERIFY(!shown(view));
        section->model()->setMachines({}); // no machinesChanged reaches a destroyed fake
    }

    // What a second launch does with a folder, wired as main() wires it.
    // A saved target that was never verified opens its window under the "ssh:" id; the daemon
    // names itself later. The picker still shows that machine, and This Mac can still be picked.
    void aWindowOpenedBeforeItsMachineNamedItselfStillShowsIt() {
        QTemporaryDir store;
        const QString socket =
            QStringLiteral("faifocode-machine-early-%1").arg(QCoreApplication::applicationPid());
        remote::ssh::testing::FakeDaemon daemon(socket);
        remote::ssh::testing::FakeLink* link = nullptr;
        QVERIFY(remote::ssh::SshMachineStore(store.filePath("machines.json"))
                    .add({QStringLiteral("build-node-01"), {}, 0}));
        LinuxMachines machines;
        machines.attachSshBackend(
            store.filePath("machines.json"),
            [socket,
             &link](const remote::ssh::SshTarget&) -> std::unique_ptr<remote::ssh::SshLink> {
                auto held = std::make_unique<remote::ssh::testing::FakeLink>(socket);
                held->autoConnect = false;
                link = held.get();
                return held;
            });

        ThemeManager theme(*qApp);
        std::vector<std::unique_ptr<MainWindow>> opened;
        MachineWindows windows(machines, [&](const WindowMachine& machine) {
            opened.push_back(std::make_unique<MainWindow>(theme, machine));
            opened.back()->useLinuxMachines(&machines);
            return opened.back().get();
        });
        machines.start();
        QTRY_VERIFY(!machines.model()->machines().isEmpty());
        const QString early = machines.model()->machines().first().id;
        QVERIFY(early.startsWith(QStringLiteral("ssh:")));
        machines.model()->requestConnect(early);
        QTRY_VERIFY(windows.openMachine(early));

        QVERIFY(link != nullptr);
        link->autoConnect = true;
        link->open();
        QTRY_COMPARE(machines.model()->machines().first().id, daemon.fingerprint);
        auto* picker = opened.front()->findChild<QComboBox*>("productMachineSelect");
        QVERIFY(picker != nullptr);
        QTRY_COMPARE(picker->currentData().toString(), early);
        QCOMPARE(picker->count(), 2);
        QSignalSpy thisMac(opened.front().get(), &MainWindow::thisMacWindowRequested);
        picker->setCurrentIndex(picker->findData(QStringLiteral("local")));
        QCOMPARE(thisMac.size(), 1);
        QCOMPARE(picker->currentData().toString(), early);
    }

    void aLaunchedFolderOpensAsItself() {
        const QString root = RepositoryRouter::canonicalPath(workspace_.path()) + "/launched";
        const QString source = root + "/src";
        QVERIFY(QDir().mkpath(source));
        QCOMPARE(QProcess::execute("git", {"init", "-q", root}), 0);

        ThemeManager theme(*qApp);
        LinuxMachines machines;
        RepositoryRouter repositories;
        std::vector<std::unique_ptr<MainWindow>> opened;
        MachineWindows windows(machines, [&](const WindowMachine& machine) {
            opened.push_back(std::make_unique<MainWindow>(theme, machine));
            auto* window = opened.back().get();
            connect(window, &MainWindow::repositoryOpened, &repositories,
                    [&repositories, window](const QString& path) {
                        repositories.registerWindow(path, window);
                    });
            return window;
        });
        connect(&repositories, &RepositoryRouter::openRequested, this, [&](const QString& path) {
            opened.push_back(std::make_unique<MainWindow>(theme));
            auto* window = opened.back().get();
            windows.adopt(window);
            window->openFolder(path);
            window->show();
        });
        connect(&repositories, &RepositoryRouter::worktreeRequested, this,
                [](QWidget* window, const QString& path) {
                    qobject_cast<MainWindow*>(window)->switchToWorktree(path);
                });
        const auto launch = [&](const QString& path) {
            if (!windows.raiseFolder(path))
                repositories.openFolder(path);
        };

        windows.showThisMac()->openFolder(root);
        QCOMPARE(opened.size(), 1);
        launch(source);
        QCOMPARE(opened.size(), 2);
        QCOMPARE(opened[0]->workspaceRoot(), root);
        QCOMPARE(opened[1]->workspaceRoot(), source);
        // Each is found again, by its own folder.
        launch(source);
        launch(root);
        QCOMPARE(opened.size(), 2);
        QCOMPARE(opened[0]->workspaceRoot(), root);
        QCOMPARE(opened[1]->workspaceRoot(), source);

        // The repository's window went on to the folder inside: the checkout still opens.
        opened[0]->openFolder(source);
        launch(root);
        QCOMPARE(opened.size(), 2);
        QCOMPARE(opened[0]->workspaceRoot(), root);
    }
};

QTEST_MAIN(MachineWindowTest)
#include "MachineWindowTest.moc"
