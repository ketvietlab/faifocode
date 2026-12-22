#include "FaifoDialog.h"
#include "FaifoSegmentedControl.h"
#include "FaifoSelect.h"
#include "FaifoSidebarTree.h"
#include "FaifoTextArea.h"
#include "FaifoTextField.h"
#include "LoopbackDaemon.h"
#include "MachineTranscriptRows.h"
#include "SshFixture.h"
#include "SyntheticRelay.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "app/MachineWindows.h"
#include "app/MainWindow.h"
#include "control/RelayAccess.h"
#include "editor/EditorWidget.h"
#include "git/GitChangesPanel.h"
#include "git/GitDiffView.h"
#include "git/GitService.h"
#include "machine/MachineComposition.h"
#include "machine/MachineSelection.h"
#include "machine/MachineWorkspaceView.h"
#include "remote/LinuxConnectDialog.h"
#include "remote/LinuxMachineModel.h"
#include "remote/LinuxMachines.h"
#include "remote/LinuxMachinesSection.h"
#include "remote/LinuxRelayMachines.h"
#include "remote/LinuxSshMachines.h"
#include "remote/RemoteControlView.h"
#include "ssh/SshMachineBackend.h"
#include "ssh/SshMachineStore.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDialogs.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPage.h"
#include "ui/InterfaceZoom.h"
#include "ui/Theme.h"
#include "workspace/ActivityBar.h"
#include "workspace/ExplorerPanel.h"
#include "workspace/SidebarRepositoryList.h"
#include <QScopeGuard>

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QComboBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTreeView>
#include <QUrlQuery>
#include <QtTest>

#include <algorithm>
#include <functional>
#include <memory>

// #419 end to end (ADR 0119): Connections connects a Linux machine, the picker selects it and
// the window's sidebar, Agent Workspace, worktree picker, composer and approval cards follow its
// MachineBackend. Over SSH this is a real faifoengine behind a loopback sshd, reached through
// SshTunnel; the provider is FakeCodex, so no provider quota is used. Over the Relay it is the
// loopback relay of SyntheticRelay.h with its synthetic host, so no real relay or host is used.
using namespace faifocode;
using faifocode::test::transcriptRows;
using namespace faifocode::remote::ssh;
using namespace faifocode::remote::ssh::testing;
using State = faifocode::remote::MachineBackend::ConnectionState;

namespace {

QStringList sidebarTitles(const MainWindow& window) {
    QStringList titles;
    for (const auto* row : window.findChildren<faifo::SidebarRow*>())
        if (row->isVisibleTo(&window))
            titles.append(row->text());
    return titles;
}

// The names of the team folders the sidebar shows; they are branches, not SidebarRows.
QStringList sidebarTeams(const MainWindow& window) {
    QStringList names;
    for (const auto* name : window.findChildren<QAbstractButton*>("productTeamFolderName"))
        if (name->isVisibleTo(&window))
            names.append(name->text());
    return names;
}

bool shown(const QWidget* widget) { return widget != nullptr && !widget->isHidden(); }

// What came back for one request: nothing in time, a refusal or lost connection, or a result.
struct Reply {
    bool answered{false};
    QString error;
    QJsonObject result;
};

// The daemon's answer to one request, given `timeout` to come. The callback owns where it writes:
// the client keeps a request it could not send, so its answer can come after this returned.
Reply ask(remote::DaemonClient* client, const QString& type, const int timeout = patience) {
    const auto reply = std::make_shared<Reply>();
    client->call(type, {}, {}, -1, [reply](const QJsonObject& result, const QString& error) {
        *reply = {true, error, result};
    });
    (void)QTest::qWaitFor([&reply] { return reply->answered; }, timeout);
    return *reply;
}

// How many entries a list request returned, or -1 when it did not return that list: a refusal is
// never an empty list.
qsizetype countIn(const Reply& reply, const QString& list) {
    const QJsonValue entries = reply.result.value(list);
    if (!reply.answered || !reply.error.isEmpty() || !reply.result.value("ok").toBool() ||
        !entries.isArray())
        return -1;
    return entries.toArray().size();
}

// What a menu run with exec() offered, by the actions' names, and the one to choose in it.
QStringList inMenu(const std::function<void()>& open, const QString& choose = {}) {
    QStringList names;
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, [&] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (menu == nullptr)
            return;
        timer.stop();
        QAction* chosen = nullptr;
        for (QAction* action : menu->actions()) {
            names.append(action->objectName());
            if (!choose.isEmpty() && action->objectName() == choose)
                chosen = action;
        }
        if (chosen == nullptr) {
            menu->close();
            return;
        }
        menu->setActiveAction(chosen);
        QTest::keyClick(menu, Qt::Key_Return);
    });
    timer.start(20);
    open();
    return names;
}

QComboBox* machinePicker(ActivityBar* bar) {
    return bar->findChild<QComboBox*>("productMachineSelect");
}

// The user picks a machine in the activity bar's picker.
bool pick(ActivityBar* bar, const QString& machineId) {
    auto* picker = machinePicker(bar);
    const int index = picker != nullptr ? picker->findData(machineId) : -1;
    if (index < 0)
        return false;
    picker->setCurrentIndex(index);
    return true;
}

// With FAIFOCODE_E2E_SCREENSHOTS set to a folder, saves what the user sees for the PR.
void screenshot(QWidget* widget, const QString& name) {
    const QString folder = qEnvironmentVariable("FAIFOCODE_E2E_SCREENSHOTS");
    if (folder.isEmpty() || widget == nullptr)
        return;
    // A toast names this run's temporary folder; it is not part of the flow.
    for (auto* child : widget->findChildren<QWidget*>())
        if (QByteArray(child->metaObject()->className()).contains("Toast"))
            child->hide();
    QTest::qWait(100);
    widget->grab().save(QDir(folder).filePath(name + ".png"));
}

// The Connections page as the window shows it, with this flow's Linux machine rows.
void screenshotConnections(LinuxMachines* machines, const QString& name) {
    if (qEnvironmentVariable("FAIFOCODE_E2E_SCREENSHOTS").isEmpty())
        return;
    RemoteControlView page;
    page.linuxMachines()->setMachines(machines);
    page.resize(1100, 1400);
    page.show();
    QTest::qWait(300);
    screenshot(&page, name);
}

// The picker's open list, as the user sees it.
void screenshotPicker(ActivityBar* bar, const QString& name) {
    if (qEnvironmentVariable("FAIFOCODE_E2E_SCREENSHOTS").isEmpty())
        return;
    auto* picker = machinePicker(bar);
    picker->showPopup();
    QTest::qWait(200);
    screenshot(picker->view()->window(), name);
    picker->hidePopup();
}

// One listed host's Relay route over the loopback relay, as SystemRelayLink wraps it.
class LoopbackRelayLink final : public LinuxRelayLink {
  public:
    LoopbackRelayLink(ControlV2Client* client, const QString& relayId, const QString& outbox)
        : backend_(new RelayMachineBackend(client, relayId, fastOptions(outbox), this)) {
        connect(backend_, &MachineBackend::connectionStateChanged, this,
                &LinuxRelayLink::pendingChanged);
        connect(backend_, &RelayMachineBackend::commandCompleted, this,
                &LinuxRelayLink::pendingChanged);
    }
    remote::MachineBackend* backend() override { return backend_; }
    void connectToRelay() override { backend_->connectToRelay(); }
    void disconnectFromRelay() override { backend_->disconnectFromRelay(); }
    void endRelayAccess() override { backend_->endRelayAccess(); }
    [[nodiscard]] int pendingCommands() const override {
        return static_cast<int>(backend_->pendingCommands().size());
    }

  private:
    RelayMachineBackend* backend_;
};

} // namespace

class MachineEndToEndTest final : public QObject {
    Q_OBJECT

  private:
    QTemporaryDir settings_;
    QTemporaryDir workspace_;

  private slots:
    void pickerPreservesStateAtDefaultSidebarWidth_data() {
        QTest::addColumn<bool>("dark");
        QTest::newRow("light") << false;
        QTest::newRow("dark") << true;
    }

    void pickerPreservesStateAtDefaultSidebarWidth() {
#if defined(Q_OS_WIN)
        QSKIP("Text metrics with Windows fonts differ from the layout this test was written for; "
              "check on a real Windows desktop");
#endif
        QFETCH(bool, dark);
        QVERIFY(QSettings().fileName().startsWith(settings_.path() + "/"));
        QVERIFY(!QSettings().contains(QStringLiteral("workspace/lastRoot")));
        ThemeManager theme(*qApp);
        const auto restoreTheme = qScopeGuard([&] { theme.setMode(ThemeManager::Mode::Light); });
        theme.setMode(dark ? ThemeManager::Mode::Dark : ThemeManager::Mode::Light);
        ActivityBar bar;
        bar.applyZoom(100);
        bar.resize(ActivityBar::kWidth, 760);
        bar.show();
        QCOMPARE(bar.width(), ActivityBar::kWidth);
        auto* picker = machinePicker(&bar);
        QVERIFY(picker);
        for (auto state : {LinuxMachine::State::Connected, LinuxMachine::State::Connecting,
                           LinuxMachine::State::Reconnecting, LinuxMachine::State::Offline}) {
            LinuxMachine machine;
            machine.name = QStringLiteral("A very long machine name which must be elided");
            machine.route = LinuxMachine::Route::Ssh;
            machine.state = state;
            const QString label = LinuxMachineModel::pickerLabel(machine);
            bar.setMachines({QStringLiteral("fixture")}, {label}, QStringLiteral("fixture"));
            QCoreApplication::processEvents();
            QCOMPARE(picker->currentText(), label); // Popup remains name-first.
            QVERIFY(label.startsWith(machine.name));
            const QString closed = picker->currentData(Qt::UserRole + 1).toString();
            QString stateLabel = LinuxMachineModel::stateText(state);
            while (stateLabel.endsWith(QLatin1Char('.')) || stateLabel.endsWith(QChar(0x2026)))
                stateLabel.chop(1);
            QVERIFY(closed.startsWith(stateLabel + QStringLiteral(" · ")));
            QVERIFY(!closed.contains(QStringLiteral("...")));
            // The closed picker draws the state first, in its width less the gap the mock keeps
            // before the chooser.
            const int text = picker->width() - InterfaceZoomMetrics::geometry(18, 100);
            QVERIFY(picker->fontMetrics().horizontalAdvance(stateLabel) <= text);
            QVERIFY(picker->fontMetrics()
                        .elidedText(closed, Qt::ElideRight, text)
                        .startsWith(stateLabel));
            // The default width holds or widens just enough for the state.
            QVERIFY(bar.width() >= ActivityBar::kWidth);
            QVERIFY(picker->geometry().right() < bar.width());
            QVERIFY(picker->parentWidget()->rect().contains(picker->geometry()));
            if (state == LinuxMachine::State::Reconnecting) {
                screenshot(&bar, QStringLiteral("picker-240-%1").arg(dark ? "dark" : "light"));
                screenshotPicker(&bar,
                                 QStringLiteral("picker-240-open-%1").arg(dark ? "dark" : "light"));
            }
        }
    }

    void initTestCase() {
        QVERIFY(settings_.isValid() && workspace_.isValid());
        // Application data (repository metadata, stores) stays out of the user's folders.
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        // This Mac's daemon is never this user's running one.
        qputenv("FAIFOCODE_DAEMON_DATA_DIR", QDir(settings_.path()).filePath("daemon").toUtf8());
        qputenv("FAIFOCODE_DAEMON_SOCKET", QDir(settings_.path()).filePath("no-daemon").toUtf8());
        qputenv("FAIFOCODE_CONVERSATION_WORKTREES",
                QDir(settings_.path()).filePath("conversation-worktrees.sqlite").toUtf8());
    }

    void aLinuxMachineOverSshDrivesTheWindow() {
        SshFixture fixture;
        if (!fixture.start(true, false))
            QSKIP(qPrintable(fixture.skip));
        fixture.trust(fixture.hostKey);
        const QString worktree = fixture.path("worktree");
        QVERIFY(QDir().mkpath(worktree));
        const QString canonical = QFileInfo(worktree).canonicalFilePath();
        LoopbackDaemon daemon(fixture);
        QVERIFY(daemon.start());

        // Connections: the saved machine, its SSH route over the loopback sshd, and its row.
        const SshTarget target{"fixture", {}, 0};
        {
            SshMachineStore saved(fixture.path("machines.json"));
            QVERIFY(saved.add(target));
        }
        // The app's one set of machines, as main() makes it, over the fixture's sshd.
        LinuxMachines machines;
        machines.attachSshBackend(
            fixture.path("machines.json"), [&fixture](const SshTarget& machine) {
                return std::make_unique<SshTunnelLink>(machine, fixture.options());
            });
        LinuxMachineModel& model = *machines.model();
        LinuxSshMachines& ssh = *machines.ssh_;
        QStringList pickerLabels;
        QStringList listed;
        connect(&machines, &LinuxMachines::machinesChanged, this,
                [&](const QStringList& ids, const QStringList& names) {
                    listed = ids;
                    pickerLabels = names;
                });

        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(workspace_.path());
        window.resize(1100, 760);
        window.show();
        auto* bar = window.findChild<ActivityBar*>();
        QVERIFY(bar != nullptr);
        MachineSelection* selection = window.machineComposition()->selection();
        // The window's own wiring: its Connections, picker and MachineSelection read the set.
        window.useLinuxMachines(&machines);
        auto* connections = window.findChild<LinuxMachinesSection*>();
        QVERIFY(connections != nullptr);

        // The saved row's Connect, as the user presses it: its daemon has not named itself yet.
        QCOMPARE(model.machines().size(), 1);
        model.requestConnect(model.machines().first().id);
        const auto sshState = [&] {
            QString text = "listed=" + listed.join(',') + " picker=" + pickerLabels.join(',');
            for (const auto& id : std::as_const(listed))
                if (const auto* machine = model.machine(id))
                    text += " error=" + LinuxMachineModel::errorMessage(*machine);
            return text;
        };
        QTRY_VERIFY2_WITH_TIMEOUT(!listed.isEmpty() && ssh.backend(listed.first()) != nullptr &&
                                      ssh.backend(listed.first())->connectionState() ==
                                          State::Connected,
                                  qPrintable(sshState()), patience);
        const QString machineId = listed.first();
        // The machine is keyed by the daemon's identity, as ADR 0119 says.
        QCOMPARE(ssh.backend(machineId)->machineId(), machineId);
        SshMachineBackend* backend = ssh.backend(machineId);
        // The Connections row and the picker say SSH and Connected.
        QTRY_VERIFY(pickerLabels.size() == 1 && pickerLabels.first().contains("SSH") &&
                    pickerLabels.first().contains("Connected"));
        const auto rowState = [connections] {
            auto* state = connections->findChild<QLabel*>("linuxMachineState");
            return state != nullptr ? state->text() : QString{};
        };
        QTRY_COMPARE(rowState(), LinuxMachineModel::stateText(LinuxMachine::State::Connected));
        screenshotConnections(&machines, "ssh-connections");

        // A conversation already on the host, started there earlier.
        struct Started {
            bool done{false};
            QString error;
            QJsonObject result;
        } seeded;
        backend->startTurn({}, -1, {{"worktree_path", worktree}, {"prompt", "continue"}},
                           [&seeded](const QJsonObject& result, const QString& error) {
                               seeded = {true, error, result};
                           });
        QTRY_VERIFY_WITH_TIMEOUT(seeded.done, patience);
        QVERIFY2(seeded.error.isEmpty(), qPrintable(seeded.error));
        const QString seededId = seeded.result.value("session_id").toString();

        // The picker selects the machine: its sidebar lists its repository, worktree and
        // conversation, and the Agent Workspace is the machine's.
        QVERIFY(pick(bar, machineId));
        MachineWorkspaceView* view = window.machineComposition()->existingView();
        QVERIFY(shown(view));
        QVERIFY(!shown(window.findChild<AgentWorkspaceView*>("agentWorkspaceView")));
        QTRY_VERIFY_WITH_TIMEOUT(
            [&] {
                for (const auto& repository : window.machineComposition()->sidebarRepositories())
                    for (const auto& conversation : repository.conversations)
                        if (conversation.toMap().value("id").toString() == seededId ||
                            conversation.toMap().value("session_id").toString() == seededId)
                            return true;
                return false;
            }(),
            patience);
        const auto repositories = window.machineComposition()->sidebarRepositories();
        QCOMPARE(repositories.size(), 1);
        // The machine's repositories are listed, so the sidebar does not call them unavailable.
        QTRY_VERIFY(!window.findChild<QLabel*>("productMachineNotice")->isVisibleTo(&window));
        // The execution directory has no Git metadata. Its conversation stays in Other
        // conversations, while the real execution directory remains usable by the picker.
        QVERIFY(repositories.first().path.isEmpty());
        QCOMPARE(repositories.first().name, QObject::tr("Other conversations"));
        QCOMPARE(
            QFileInfo(repositories.first().conversations.first().toMap().value("path").toString())
                .canonicalFilePath(),
            canonical);

        // A new conversation in the remote worktree; it asks for an approval.
        view->startNewConversation(canonical);
        auto* picker = view->findChild<QComboBox*>("machineWorktreePicker");
        QVERIFY(shown(picker));
        QTRY_VERIFY(picker->count() >= 1);
        int index = -1;
        for (int i = 0; i < picker->count(); ++i)
            if (QFileInfo(picker->itemData(i).toString()).canonicalFilePath() == canonical)
                index = i;
        QVERIFY2(index >= 0, "the remote worktree is not in the worktree picker");
        picker->setCurrentIndex(index);
        auto* composer = view->findChild<QPlainTextEdit*>("machineComposer");
        auto* send = view->findChild<QPushButton*>("machineSend");
        QTRY_VERIFY(composer->isEnabled() && send->isEnabled());
        QList<QJsonObject> liveEvents;
        connect(backend, &remote::MachineBackend::eventReceived, this,
                [&liveEvents](const QJsonObject& event) { liveEvents.append(event); });
        composer->setPlainText("approve");
        send->click();
        QTRY_VERIFY_WITH_TIMEOUT(
            !view->openSessionId().isEmpty() && view->openSessionId() != seededId, patience);
        const QString created = view->openSessionId();

        // The approval card answers through the machine's backend; the transcript updates.
        QPushButton* approve = nullptr;
        // On a timeout: the live events of the new conversation and what the view shows.
        const auto approvalState = [&] {
            QStringList seen;
            for (const auto& event : std::as_const(liveEvents))
                if (event.value("session_id").toString() == created)
                    seen.append(event.value("payload").toObject().value("event_type").toString());
            auto* cards = view->findChild<QWidget*>("machineApprovals");
            return "events=" + seen.join(',') + " transcript=" + transcriptRows(*view).join('|') +
                   " cards=" + (cards && cards->isVisibleTo(view) ? "shown" : "hidden");
        };
        QTRY_VERIFY2_WITH_TIMEOUT((approve = view->findChild<QPushButton*>("machineApprove")) !=
                                          nullptr &&
                                      approve->isVisibleTo(view) && approve->isEnabled(),
                                  qPrintable(approvalState()), patience);
        approve->click();
        QTRY_VERIFY2_WITH_TIMEOUT(transcriptRows(*view).join('\n').contains("finished"),
                                  qPrintable(approvalState()), patience);
        screenshot(&window, "ssh-window");
        screenshotPicker(bar, "ssh-picker");
        QTRY_VERIFY_WITH_TIMEOUT(
            view->findChild<QPushButton*>("machineApprove") == nullptr ||
                !view->findChild<QPushButton*>("machineApprove")->isVisibleTo(view),
            patience);
        QCOMPARE(view->openSessionId(), created);

        // Offline mid-session: the daemon stops. The picker, the row and the composer say so,
        // and the window never shows This Mac's lists instead.
        daemon.stop();
        QTRY_VERIFY_WITH_TIMEOUT(backend->connectionState() != State::Connected, patience);
        // ADR 0119: a route that lost its host is Reconnecting, then Offline.
        const auto down = [](const QString& text) {
            return text.contains("Reconnecting") || text.contains("Offline");
        };
        QTRY_VERIFY_WITH_TIMEOUT(pickerLabels.size() == 1 && down(pickerLabels.first()) &&
                                     down(machinePicker(bar)->currentText()),
                                 patience);
        QTRY_VERIFY(down(rowState()));
        QTRY_VERIFY(!composer->isEnabled());
        auto* reason = view->findChild<QLabel*>("machineComposerReason");
        QVERIFY(!reason->text().isEmpty());
        QCOMPARE(selection->machineId(), machineId);
        QVERIFY(shown(view));
        QVERIFY(!shown(window.findChild<AgentWorkspaceView*>("agentWorkspaceView")));

        // The daemon returns: the route recovers by itself and the composer is usable again.
        QVERIFY(daemon.start());
        QTRY_VERIFY_WITH_TIMEOUT(backend->connectionState() == State::Connected, patience);
        QTRY_VERIFY(pickerLabels.size() == 1 && pickerLabels.first().contains("Connected"));
        QTRY_COMPARE(rowState(), LinuxMachineModel::stateText(LinuxMachine::State::Connected));
        QTRY_VERIFY_WITH_TIMEOUT(composer->isEnabled(), patience);
        QCOMPARE(view->openSessionId(), created);

        // This Mac again: the local Agent Workspace and sidebar, none of the machine's rows.
        QVERIFY(pick(bar, "local"));
        QCOMPARE(selection->machineId(), QStringLiteral("local"));
        QVERIFY(!shown(view));
        QVERIFY(shown(window.findChild<AgentWorkspaceView*>("agentWorkspaceView")));
        QVERIFY(window.machineComposition()->sidebarRepositories().isEmpty());
        QTRY_VERIFY(!sidebarTitles(window).join('\n').contains("approve"));
    }

    // ADR 0144: with the app's window registry, picking a machine reached over SSH opens its
    // own window. That window is the same workbench over the machine's daemon: its sidebar lists
    // the machine's conversations, a turn goes to its provider, Files and Git use the
    // SSH-forwarded daemon, and Connections closes the window when it forgets the machine.
    void aLinuxMachineOverSshOpensItsOwnWindow() {
        SshFixture fixture;
        if (!fixture.start(true, false))
            QSKIP(qPrintable(fixture.skip));
        fixture.trust(fixture.hostKey);
        QVERIFY(QDir().mkpath(fixture.path("worktree")));
        const QString worktree = QFileInfo(fixture.path("worktree")).canonicalFilePath();
        QVERIFY(!worktree.isEmpty());
        const auto repositoryGit = [&worktree](const QStringList& args) {
            return QProcess::execute("git", QStringList{"-C", worktree} + args);
        };
        QCOMPARE(repositoryGit({"init", "-q", "-b", "machine-test"}), 0);
        QCOMPARE(repositoryGit({"config", "user.name", "Machine Test"}), 0);
        QCOMPARE(repositoryGit({"config", "user.email", "test@example.invalid"}), 0);
        QCOMPARE(repositoryGit({"commit", "-qm", "Initial state", "--allow-empty"}), 0);
        LoopbackDaemon daemon(fixture);
        QVERIFY(daemon.start());
        const SshTarget target{"fixture", {}, 0};
        {
            SshMachineStore saved(fixture.path("machines.json"));
            QVERIFY(saved.add(target));
        }
        LinuxMachines machines;
        machines.attachSshBackend(
            fixture.path("machines.json"), [&fixture](const SshTarget& machine) {
                return std::make_unique<SshTunnelLink>(machine, fixture.options());
            });
        LinuxMachineModel& model = *machines.model();
        LinuxSshMachines& ssh = *machines.ssh_;
        QStringList listed;
        connect(&machines, &LinuxMachines::machinesChanged, this,
                [&listed](const QStringList& ids, const QStringList&) { listed = ids; });

        ThemeManager theme(*qApp);
        MachineWindows windows(machines, [&](const WindowMachine& machine) {
            auto* window = new MainWindow(theme, machine);
            window->setAttribute(Qt::WA_DeleteOnClose);
            window->useLinuxMachines(&machines);
            window->resize(1100, 760);
            return window;
        });
        const QPointer<MainWindow> mac = windows.showThisMac();
        QVERIFY(mac != nullptr);
        mac->openFolder(workspace_.path());
        auto* macBar = mac->findChild<ActivityBar*>();

        QCOMPARE(model.machines().size(), 1);
        model.requestConnect(model.machines().first().id);
        QTRY_VERIFY_WITH_TIMEOUT(!listed.isEmpty() && ssh.backend(listed.first()) != nullptr &&
                                     ssh.backend(listed.first())->connectionState() ==
                                         State::Connected,
                                 patience);
        const QString machineId = listed.first();
        SshMachineBackend* backend = ssh.backend(machineId);
        struct Started {
            bool done{false};
            QString error;
        } seeded;
        backend->startTurn(
            {}, -1, {{"worktree_path", worktree}, {"prompt", "continue"}},
            [&seeded](const QJsonObject&, const QString& error) { seeded = {true, error}; });
        QTRY_VERIFY_WITH_TIMEOUT(seeded.done, patience);
        QVERIFY2(seeded.error.isEmpty(), qPrintable(seeded.error));
        const auto turns = [&fixture] {
            QFile log(fixture.path("provider.log"));
            if (!log.open(QIODevice::ReadOnly))
                return 0;
            int count = 0;
            for (const QByteArray& line : log.readAll().split('\n'))
                count += line.startsWith("turn:") ? 1 : 0;
            return count;
        };
        QTRY_COMPARE_WITH_TIMEOUT(turns(), 1, patience);
        // The daemon refuses a second turn while this one runs, so the window sends only once the
        // machine reports it over.
        const auto seededState = [&] {
            return ask(backend->daemonClient(), QStringLiteral("session.list"))
                .result.value("sessions")
                .toArray()
                .first()
                .toObject()
                .value("state")
                .toString();
        };
        QTRY_COMPARE_WITH_TIMEOUT(seededState(), QStringLiteral("ready"), patience);

        // The This Mac window's picker opens the machine's window and stays on This Mac.
        QTRY_VERIFY(pick(macBar, machineId));
        const QPointer<MainWindow> remote = windows.machineWindow(machineId);
        QVERIFY(remote != nullptr);
        QVERIFY(remote != mac);
        QCOMPARE(machinePicker(macBar)->currentData().toString(), QStringLiteral("local"));
        QVERIFY(!shown(mac->findChild<MachineWorkspaceView*>()));
        QCOMPARE(remote->windowMachine().id, machineId);
        QVERIFY(remote->windowTitle().contains(remote->windowMachine().name));
        auto* remoteBar = remote->findChild<ActivityBar*>();
        QTRY_COMPARE(machinePicker(remoteBar)->currentData().toString(), machineId);

        // The machine window's Agent Workspace and sidebar are the machine's.
        auto* agent = remote->findChild<AgentWorkspaceView*>("agentWorkspaceView");
        QTRY_VERIFY(shown(agent));
        QTRY_VERIFY(agent->agentAvailable());
        QCOMPARE(agent->hostName(), remote->windowMachine().name);
        QTRY_VERIFY_WITH_TIMEOUT(sidebarTitles(*remote).contains(QStringLiteral("continue")),
                                 patience);
        faifo::SidebarRow* row = nullptr;
        for (auto* candidate : remote->findChildren<faifo::SidebarRow*>())
            if (candidate->isVisibleTo(remote) && candidate->text() == QStringLiteral("continue"))
                row = candidate;
        QVERIFY(row != nullptr);
        QTest::mouseClick(row, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(!agent->activePath().isEmpty(), patience);
        QCOMPARE(QFileInfo(agent->activePath()).canonicalFilePath(),
                 QFileInfo(worktree).canonicalFilePath());
        // A turn from the window reaches the machine's provider (FakeCodex), not This Mac's.
        QStringList messages;
        connect(remote->statusBar(), &QStatusBar::messageChanged, this,
                [&messages](const QString& message) {
                    if (!message.isEmpty())
                        messages.append(message);
                });
        // As the user does: while the machine's history still loads, the window says so and
        // the prompt is sent again once it has.
        const auto send = [&] {
            if (turns() == 2)
                return true;
            if (messages.isEmpty() || messages.constLast().startsWith("Please wait")) {
                messages.clear();
                emit agent->promptSubmitted(QStringLiteral("from the machine window"));
            }
            return false;
        };
        QTRY_VERIFY2_WITH_TIMEOUT(send(), qPrintable(messages.join(" | ")), patience);
        screenshot(remote, "ssh-machine-window");

        // Files list the conversation's worktree through the machine's daemon (phase 3); a file
        // opens in an editor tab and saves back to the machine.
        {
            QFile notes(worktree + "/notes.md");
            QVERIFY(notes.open(QIODevice::WriteOnly) && notes.write("one\n") == 4);
        }
        auto* explorer = remote->findChild<QAction*>(QStringLiteral("explorerAction"));
        QVERIFY(explorer != nullptr && explorer->isEnabled());
        emit remoteBar->modeRequested(ActivityBar::Mode::Explorer);
        auto* files = remote->findChild<ExplorerPanel*>();
        QVERIFY(files != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(files->isVisible(), patience);
        QTRY_COMPARE_WITH_TIMEOUT(QFileInfo(files->rootPath()).canonicalFilePath(),
                                  QFileInfo(worktree).canonicalFilePath(), patience);
        auto* tree = files->findChild<QTreeView*>(QStringLiteral("explorerTree"));
        QVERIFY(tree != nullptr);
        const auto fileRow = [tree](const QString& name) {
            for (int index = 0; index < tree->model()->rowCount(); ++index)
                if (tree->model()->index(index, 0).data().toString() == name)
                    return tree->model()->index(index, 0);
            return QModelIndex{};
        };
        QTRY_VERIFY_WITH_TIMEOUT(fileRow("notes.md").isValid(), patience);
        emit tree->clicked(fileRow("notes.md"));
        const auto editorFor = [&remote](const QString& name) -> EditorWidget* {
            for (auto* editor : remote->findChildren<EditorWidget*>())
                if (QFileInfo(editor->document().filePath()).fileName() == name)
                    return editor;
            return nullptr;
        };
        QTRY_VERIFY_WITH_TIMEOUT(editorFor("notes.md") != nullptr, patience);
        EditorWidget* notesEditor = editorFor("notes.md");
        QCOMPARE(notesEditor->text(), QByteArray("one\n"));
        QVERIFY(notesEditor->document().fileSystem() != nullptr);
        notesEditor->replaceAllText("two\n");
        QVERIFY(notesEditor->document().isModified());
        auto* save = remote->findChild<QAction*>(QStringLiteral("saveAction"));
        QVERIFY(save != nullptr);
        save->trigger();
        QVERIFY(!notesEditor->document().isModified());
        {
            QFile notes(worktree + "/notes.md");
            QVERIFY(notes.open(QIODevice::ReadOnly));
            QCOMPARE(notes.readAll(), QByteArray("two\n"));
        }

        auto* machineFiles = notesEditor->document().fileSystem();
        const auto scratch = worktree + "/scratch";
        QVERIFY(machineFiles->makeDirectory(scratch).ok);
        QVERIFY(machineFiles->write(scratch + "/new.txt", "new\n", {}, true).ok);
        Document copy;
        copy.setFileSystem(machineFiles);
        const auto loaded = copy.load(worktree + "/notes.md");
        QVERIFY(loaded.ok);
        QCOMPARE(loaded.content, QByteArray("two\n"));
        QVERIFY(copy.saveAs(scratch + "/saved-as.md", loaded.content).ok);
        QVERIFY(machineFiles->rename(scratch + "/saved-as.md", scratch + "/renamed.md").ok);
        QCOMPARE(machineFiles->read(scratch + "/renamed.md").bytes, QByteArray("two\n"));
        Document stale;
        stale.setFileSystem(machineFiles);
        QVERIFY(stale.load(scratch + "/renamed.md").ok);
        {
            QFile changed(scratch + "/renamed.md");
            QVERIFY(changed.open(QIODevice::WriteOnly) && changed.write("server edit\n") == 12);
        }
        QVERIFY(!stale.save("stale overwrite\n").ok);
        QCOMPARE(machineFiles->read(scratch + "/renamed.md").bytes, QByteArray("server edit\n"));
        QVERIFY(!machineFiles
                     ->write(scratch + "/large.bin",
                             QByteArray(machineFiles->maximumFileBytes() + 1, 'x'), {}, true)
                     .ok);
        auto* refresh = files->findChild<QAbstractButton*>(QStringLiteral("refreshExplorer"));
        QVERIFY(refresh != nullptr);
        refresh->click();
        QTRY_VERIFY_WITH_TIMEOUT(fileRow("scratch").isValid(), patience);

        auto* gitService = remote->findChild<GitService*>();
        QVERIFY(gitService != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(gitService->snapshot().isRepository(), patience);
        QTRY_VERIFY_WITH_TIMEOUT(
            std::any_of(gitService->snapshot().files.cbegin(), gitService->snapshot().files.cend(),
                        [](const auto& entry) { return entry.path == "notes.md"; }),
            patience);
        QSignalSpy diffs(gitService, &GitService::diffReady);
        QSignalSpy mutations(gitService, &GitService::mutationFinished);
        const auto notesPath = worktree + "/notes.md";
        gitService->requestDiff(notesPath, GitDiffMode::Unstaged);
        QTRY_COMPARE_WITH_TIMEOUT(diffs.size(), 1, patience);
        QVERIFY(diffs.takeFirst().at(2).toString().contains(QStringLiteral("+two")));
        gitService->stageFile(notesPath);
        QTRY_COMPARE_WITH_TIMEOUT(mutations.size(), 1, patience);
        QVERIFY2(mutations.first().at(1).toBool(), qPrintable(mutations.first().at(2).toString()));
        QTRY_VERIFY_WITH_TIMEOUT(
            std::any_of(gitService->snapshot().files.cbegin(), gitService->snapshot().files.cend(),
                        [](const auto& entry) {
                            return entry.path == "notes.md" && entry.hasStagedChange();
                        }),
            patience);
        gitService->requestDiff(notesPath, GitDiffMode::Staged);
        QTRY_COMPARE_WITH_TIMEOUT(diffs.size(), 1, patience);
        QVERIFY(diffs.takeFirst().at(2).toString().contains(QStringLiteral("+two")));
        gitService->commitStaged(QStringLiteral("Save machine notes"));
        QTRY_COMPARE_WITH_TIMEOUT(mutations.size(), 2, patience);
        QVERIFY2(mutations.last().at(1).toBool(), qPrintable(mutations.last().at(2).toString()));

        emit remoteBar->modeRequested(ActivityBar::Mode::SourceControl);
        emit remoteBar->modeRequested(ActivityBar::Mode::AgentWorkspace);
        QTRY_VERIFY_WITH_TIMEOUT(shown(agent), patience);
        QVERIFY(agent->conversationViewsEnabled());
        auto* gitView = remote->findChild<QAction*>(QStringLiteral("gitViewAction"));
        QVERIFY(gitView != nullptr);
        gitView->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(agent->conversationView(), QStringLiteral("git"), patience);

        const auto fromGitPath = worktree + "/from-git.txt";
        QVERIFY(machineFiles->write(fromGitPath, "opened from Git\n", {}, true).ok);
        QTRY_VERIFY_WITH_TIMEOUT(
            std::any_of(gitService->snapshot().files.cbegin(), gitService->snapshot().files.cend(),
                        [](const auto& entry) { return entry.path == "from-git.txt"; }),
            patience);
        auto* changes = remote->findChild<GitChangesPanel*>();
        QVERIFY(changes != nullptr && shown(changes));
        emit changes->diffRequested(fromGitPath, GitDiffMode::Unstaged);
        const auto openFromDiff = [&] {
            for (auto* diff : remote->findChildren<GitDiffView*>()) {
                if (diff->filePath() != fromGitPath)
                    continue;
                for (auto* button : diff->findChildren<QAbstractButton*>()) {
                    if (button->text() == QStringLiteral("Open File") && button->isVisible())
                        return button;
                }
            }
            return static_cast<QAbstractButton*>(nullptr);
        };
        QTRY_VERIFY_WITH_TIMEOUT(openFromDiff() != nullptr, patience);
        QVERIFY(openFromDiff()->isEnabled());
        openFromDiff()->click();
        QTRY_COMPARE_WITH_TIMEOUT(agent->conversationView(), QStringLiteral("editor"), patience);
        QTRY_VERIFY_WITH_TIMEOUT(editorFor("from-git.txt") != nullptr, patience);
        QCOMPARE(editorFor("from-git.txt")->document().fileSystem(), machineFiles);
        QCOMPARE(editorFor("from-git.txt")->text(), QByteArray("opened from Git\n"));

        // Add repository asks for a path on the machine; its daemon registers the checkout
        // and the window opens it. A folder that is not a checkout's root keeps the dialog.
        const QString second = fixture.path("second");
        QVERIFY(QDir().mkpath(second + "/sub"));
        QProcess git;
        git.setWorkingDirectory(second);
        git.start("git", {"init", "-q"});
        QVERIFY(git.waitForFinished(10'000) && git.exitCode() == 0);
        auto* add = remoteBar->findChild<QAbstractButton*>("productAddRepositoryButton");
        QVERIFY(add != nullptr && add->isEnabled());
        add->click();
        QPointer<faifo::Dialog> dialog =
            remote->findChild<faifo::Dialog*>("machineRepositoryDialog");
        QVERIFY(dialog != nullptr);
        auto* path = dialog->findChild<faifo::TextField*>("machineRepositoryPath");
        auto* confirm = dialog->findChild<QAbstractButton*>("machineRepositoryAdd");
        QVERIFY(path != nullptr && confirm != nullptr);
        path->setText(second + "/sub");
        confirm->click();
        QTRY_VERIFY_WITH_TIMEOUT(confirm->isEnabled(), patience);
        QVERIFY(dialog != nullptr);
        path->setText(second);
        confirm->click();
        QTRY_VERIFY_WITH_TIMEOUT(dialog == nullptr, patience);
        QTRY_COMPARE_WITH_TIMEOUT(QFileInfo(agent->activePath()).canonicalFilePath(),
                                  QFileInfo(second).canonicalFilePath(), patience);
        QCOMPARE(agent->repositoryName(), QStringLiteral("second"));

        // Picking the machine again raises the same window; This Mac from there goes back.
        QVERIFY(windows.openMachine(machineId));
        QCOMPARE(windows.machineWindow(machineId), remote.data());
        QVERIFY(pick(remoteBar, QStringLiteral("local")));
        QCOMPARE(machinePicker(remoteBar)->currentData().toString(), machineId);

        // Connections forgets the machine: its window closes before the backend goes away.
        model.requestRemove(machineId);
        QTRY_VERIFY_WITH_TIMEOUT(remote == nullptr, patience);
        QVERIFY(mac != nullptr);
        delete mac.data();
    }

    // T-12 (ADR 0144): the machine window's teams are its daemon's. A team is created there, its
    // leader (FakeCodex, through the daemon's own agent tools) assigns a task and raises a
    // decision, the user answers it, and the page is read-only while the daemon is away.
    void aLinuxMachinesTeamsRunInItsWindow() {
        SshFixture fixture;
        if (!fixture.start(true, false))
            QSKIP(qPrintable(fixture.skip));
        fixture.trust(fixture.hostKey);
        QVERIFY(QDir().mkpath(fixture.path("shop")));
        const QString repository = QFileInfo(fixture.path("shop")).canonicalFilePath();
        for (const QStringList& args : {QStringList{"init", "-q", "-b", "main"},
                                        {"config", "user.name", "Machine Test"},
                                        {"config", "user.email", "test@example.invalid"},
                                        {"commit", "-qm", "Initial state", "--allow-empty"}})
            QCOMPARE(QProcess::execute("git", QStringList{"-C", repository} + args), 0);
        LoopbackDaemon daemon(fixture);
        QVERIFY(daemon.start());
        {
            SshMachineStore saved(fixture.path("machines.json"));
            QVERIFY(saved.add(SshTarget{"fixture", {}, 0}));
        }
        LinuxMachines machines;
        machines.attachSshBackend(
            fixture.path("machines.json"), [&fixture](const SshTarget& machine) {
                return std::make_unique<SshTunnelLink>(machine, fixture.options());
            });
        QStringList listed;
        connect(&machines, &LinuxMachines::machinesChanged, this,
                [&listed](const QStringList& ids, const QStringList&) { listed = ids; });
        ThemeManager theme(*qApp);
        MachineWindows windows(machines, [&](const WindowMachine& machine) {
            auto* window = new MainWindow(theme, machine);
            window->setAttribute(Qt::WA_DeleteOnClose);
            window->useLinuxMachines(&machines);
            window->resize(1280, 900);
            return window;
        });
        const QPointer<MainWindow> mac = windows.showThisMac();
        QVERIFY(mac != nullptr);
        const auto closeWindows = qScopeGuard([&mac] { delete mac.data(); });
        LinuxMachineModel& model = *machines.model();
        model.requestConnect(model.machines().first().id);
        const auto backend = [&]() -> SshMachineBackend* {
            return listed.isEmpty() ? nullptr : machines.ssh_->backend(listed.first());
        };
        QTRY_VERIFY_WITH_TIMEOUT(
            backend() != nullptr && backend()->connectionState() == State::Connected, patience);
        QString seeded = QStringLiteral("no answer");
        backend()->startTurn(
            {}, -1, {{"worktree_path", repository}, {"prompt", "continue"}},
            [&seeded](const QJsonObject&, const QString& error) { seeded = error; });
        QTRY_COMPARE_WITH_TIMEOUT(seeded, QString{}, patience);
        QVERIFY(windows.openMachine(listed.first()));
        const QPointer<MainWindow> remote = windows.machineWindow(listed.first());
        QVERIFY(remote != nullptr);
        const auto closeRemote = qScopeGuard([&remote] { delete remote.data(); });
        auto* teams = remote->findChild<TeamDirectory*>();
        auto* list = remote->findChild<SidebarRepositoryList*>();
        QVERIFY(teams != nullptr && list != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(teams->isAvailable(), patience);
        QTRY_VERIFY_WITH_TIMEOUT(sidebarTitles(*remote).contains(QStringLiteral("continue")),
                                 patience);

        // New team, from the repository's menu.
        emit list->newTeamRequested(repository);
        // A closed card can outlive its closing, as agentDialogOpen() knows.
        const auto teamDialog = [&remote]() -> faifo::Dialog* {
            for (auto* card : remote->findChildren<faifo::Dialog*>("newTeamDialog"))
                if (card->isOpen())
                    return card;
            return nullptr;
        };
        QTRY_VERIFY_WITH_TIMEOUT(teamDialog() != nullptr, patience);
        auto* form = teamDialog()->findChild<NewTeamForm*>("newTeamForm");
        QVERIFY(form != nullptr);
        form->nameField()->setText(QStringLiteral("Shop"));
        form->goalField()->setText(QStringLiteral("Checkout in one page"));
        // Only Codex runs here. The form still offers Claude, whose models the daemon lists without
        // its sidecar, and prefers it for the leader.
        form->findChild<QAbstractButton*>("teamAgent_leader")->click();
        const auto agentDialog = [&remote]() -> faifo::Dialog* {
            for (auto* card : remote->findChildren<faifo::Dialog*>("teamAgentDialog"))
                if (card->isOpen())
                    return card;
            return nullptr;
        };
        QTRY_VERIFY_WITH_TIMEOUT(agentDialog() != nullptr, patience);
        auto* provider = agentDialog()->findChild<faifo::Select*>("teamAgentProvider");
        QVERIFY(provider != nullptr);
        QVERIFY(provider->findData(QStringLiteral("codex")) >= 0);
        provider->setCurrentIndex(provider->findData(QStringLiteral("codex")));
        agentDialog()->findChild<QAbstractButton*>("teamAgentUse")->click();
        QTRY_VERIFY_WITH_TIMEOUT(agentDialog() == nullptr, patience);
        // So the leader reviews, with Full access.
        auto* reviewers = form->findChild<faifo::SegmentedControl*>("teamReviewerCount");
        auto* permissions = form->findChild<faifo::Select*>("teamPermissions");
        QVERIFY(reviewers != nullptr && permissions != nullptr);
        reviewers->setCurrentIndex(0);
        permissions->setCurrentIndex(permissions->findData(QStringLiteral("full")));
        screenshot(remote, "ssh-machine-new-team");
        teamDialog()->findChild<QAbstractButton*>("teamCreateButton")->click();
        const auto refusals = [&] {
            QStringList texts{QStringLiteral("%1 teams, available %2, dialog %3")
                                  .arg(teams->teams().size())
                                  .arg(teams->isAvailable())
                                  .arg(teamDialog() != nullptr)};
            if (teamDialog() != nullptr)
                for (const auto* label : teamDialog()->findChildren<QLabel*>())
                    if (label->isVisible())
                        texts.append(label->text());
            return texts.join(" | ");
        };
        QTRY_VERIFY2_WITH_TIMEOUT(teams->teams().size() == 1 && teamDialog() == nullptr,
                                  qPrintable(refusals()), patience);
        const QString teamId = teams->teams().first().value("id").toString();
        const auto team = [&] { return teams->team(teamId).value_or(QJsonObject{}); };
        QCOMPARE(team().value("repository").toString(), repository);
        QTRY_VERIFY_WITH_TIMEOUT(sidebarTeams(*remote).contains(QStringLiteral("Shop")), patience);
        // This Mac has no team, and never lists the machine's.
        QVERIFY(mac->findChild<TeamDirectory*>()->teams().isEmpty());
        QVERIFY(!sidebarTeams(*mac).contains(QStringLiteral("Shop")));

        const auto member = [&](const QString& role) {
            for (const QJsonValue& value : team().value("members").toArray())
                if (value.toObject().value("role").toString() == role)
                    return value.toObject();
            return QJsonObject{};
        };
        const auto session = [&](const QString& role) {
            return member(role).value("session_id").toString();
        };
        QVERIFY(!session("leader").isEmpty() && !session("developer").isEmpty());
        for (const QJsonValue& value : team().value("members").toArray())
            QCOMPARE(value.toObject().value("provider").toString(), QStringLiteral("codex"));
        const auto teamPage = [&remote] { return remote->findChild<TeamPage*>("teamPage"); };
        emit list->teamRequested(teamId);
        QTRY_VERIFY_WITH_TIMEOUT(shown(teamPage()), patience);

        // The user's turn in the leader's conversation; the leader works with the team's tools.
        const QJsonArray calls{
            QJsonArray{"team_task_create",
                       QJsonObject{{"title", "Build the cart"}, {"criteria", QJsonArray{"Works"}}}},
            QJsonArray{"team_task_assign",
                       QJsonObject{{"task_id", "T-1"},
                                   {"owner", member("developer").value("number").toString()}}},
            QJsonArray{"team_decision_raise", QJsonObject{{"question", "Which currency?"},
                                                          {"choices", QJsonArray{"EUR", "USD"}},
                                                          {"recommended", "EUR"}}}};
        const QString prompt =
            QStringLiteral("use-tools:") +
            QString::fromUtf8(QJsonDocument(calls).toJson(QJsonDocument::Compact));
        const auto providerLog = [&fixture] {
            QFile log(fixture.path("provider.log"));
            return log.open(QIODevice::ReadOnly) ? QString::fromUtf8(log.readAll()) : QString{};
        };
        const auto toolLines = [&] {
            return providerLog()
                .split('\n')
                .filter(QRegularExpression(QStringLiteral("^tool")))
                .join('\n');
        };
        auto* agent = remote->findChild<AgentWorkspaceView*>("agentWorkspaceView");
        // The leader's row while its conversation is the one on screen; empty otherwise.
        const auto leaderRow = [&] {
            auto* manager = remote->findChild<AgentSessionManager*>();
            if (shown(agent) && manager != nullptr) {
                const QString path = agent->activePath();
                for (const QVariant& value : manager->conversations(path)) {
                    const QVariantMap row = value.toMap();
                    if (row.value("sessionId").toString() == session("leader") &&
                        row.value("id").toString() == manager->activeConversationId(path))
                        return row;
                }
            }
            return QVariantMap{};
        };
        const auto leaderOpen = [&] {
            if (!leaderRow().isEmpty())
                return true;
            if (teamPage() != nullptr)
                emit teamPage() -> conversationRequested(session("leader"));
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(leaderOpen(), patience);
        QStringList messages;
        connect(remote->statusBar(), &QStatusBar::messageChanged, this,
                [&messages](const QString& message) {
                    if (!message.isEmpty())
                        messages.append(message);
                });
        // Creating the team started the leader's own first turn; the user's follows it. The status
        // bar tells a repeated refusal only once it was cleared.
        bool submitted = false;
        const auto send = [&] {
            if (providerLog().contains("tool:team_task_create"))
                return true;
            const bool refused =
                std::any_of(messages.cbegin(), messages.cend(), [](const QString& message) {
                    return message.startsWith("Please wait") ||
                           message.contains("already has an active");
                });
            if (!leaderRow().value("running").toBool() && (!submitted || refused)) {
                submitted = true;
                remote->statusBar()->clearMessage();
                messages.clear();
                emit agent->promptSubmitted(prompt);
            }
            return false;
        };
        const auto sendState = [&] {
            return QStringLiteral("submitted %1, running %2, messages [%3], turns %4, %5")
                .arg(submitted)
                .arg(leaderRow().value("running").toBool())
                .arg(messages.join(" | "))
                .arg(providerLog().count("turn-start:"))
                .arg(toolLines());
        };
        QTRY_VERIFY2_WITH_TIMEOUT(send(), qPrintable(sendState()), patience);
        // The changes arrive by themselves, from the daemon's team events; the tasks themselves
        // are read by the page (ADR 0115).
        QTRY_VERIFY2_WITH_TIMEOUT(team().value("open_decisions").toInt() == 1,
                                  qPrintable(toolLines()), patience);

        // The user answers on the team page.
        emit list->teamRequested(teamId);
        QTRY_VERIFY_WITH_TIMEOUT(shown(teamPage()), patience);
        const auto taskNow = [&] { return team().value("tasks").toArray().first().toObject(); };
        QTRY_COMPARE_WITH_TIMEOUT(taskNow().value("owner").toString(), session("developer"),
                                  patience);
        const auto choice = [&]() -> QAbstractButton* {
            for (auto* button : teamPage()->findChildren<QAbstractButton*>("teamDecisionChoice"))
                if (button->property("choice").toString() == QStringLiteral("USD"))
                    return button;
            return nullptr;
        };
        QTRY_VERIFY_WITH_TIMEOUT(choice() != nullptr && choice()->isEnabled(), patience);
        QTest::qWait(300);
        screenshot(remote, "ssh-machine-team-page");

        // Away: the page stays as last known and takes no change.
        const auto part = [&](const char* name) {
            return teamPage()->findChild<QWidget*>(QLatin1String(name));
        };
        daemon.stop();
        QTRY_VERIFY_WITH_TIMEOUT(teams->isReadOnly(), patience);
        QTRY_VERIFY_WITH_TIMEOUT(shown(part("teamReadOnlyBanner")), patience);
        QCOMPARE(teams->teams().size(), 1);
        QVERIFY(choice() != nullptr && !choice()->isEnabled());
        QVERIFY(!part("teamPageAddMember")->isEnabled());
        QVERIFY(!part("teamPageMenu")->isEnabled());
        QVERIFY(sidebarTeams(*remote).contains(QStringLiteral("Shop")));
        emit list->newTeamRequested(repository);
        QVERIFY(teamDialog() == nullptr);
        screenshot(remote, "ssh-machine-team-offline");

        // Back: the same page is live again, without opening it anew.
        QVERIFY(daemon.start());
        QTRY_VERIFY_WITH_TIMEOUT(teams->isAvailable(), patience);
        QTRY_VERIFY_WITH_TIMEOUT(part("teamReadOnlyBanner") == nullptr, patience);
        QTRY_VERIFY_WITH_TIMEOUT(choice() != nullptr && choice()->isEnabled(), patience);
        choice()->click();
        const auto submit = [&] {
            return teamPage()->findChild<QAbstractButton*>("teamDecisionSubmitAll");
        };
        QTRY_VERIFY(submit() != nullptr && submit()->isEnabled());
        submit()->click();
        QTRY_COMPARE_WITH_TIMEOUT(
            team().value("decisions").toArray().first().toObject().value("answer").toString(),
            QStringLiteral("USD"), patience);
        QCOMPARE(taskNow().value("title").toString(), QStringLiteral("Build the cart"));
        QTest::qWait(300);
        screenshot(remote, "ssh-machine-team-answered");
        QVERIFY(mac->findChild<TeamDirectory*>()->teams().isEmpty());

        auto* manager = remote->findChild<AgentSessionManager*>();
        auto* bar = remote->findChild<ActivityBar*>();
        QVERIFY(manager != nullptr && bar != nullptr);
        const auto conversations = [&] {
            QList<QVariantMap> rows;
            for (const QString& path : manager->conversationPaths())
                for (const QVariant& value : manager->conversations(path)) {
                    QVariantMap row = value.toMap();
                    row.insert("path", path);
                    if (!row.value("sessionId").toString().isEmpty())
                        rows.append(row);
                }
            return rows;
        };
        const auto idle = [&] {
            const auto rows = conversations();
            return std::none_of(rows.cbegin(), rows.cend(),
                                [](const auto& row) { return row.value("running").toBool(); });
        };
        QTRY_VERIFY_WITH_TIMEOUT(idle(), patience);

        // The machine's path is a link to another folder on This Mac: the conversation's menu
        // still finds the team of its repository.
        const auto rows = conversations();
        const auto loose = std::find_if(rows.cbegin(), rows.cend(), [](const QVariantMap& row) {
            return row.value("title").toString() == QStringLiteral("continue");
        });
        QVERIFY(loose != rows.cend());
        const QString path = loose->value("path").toString();
        QCOMPARE(path, repository);
        // A conversation in the task's worktree, which the machine lists under the repository.
        const QString worktree = taskNow().value("worktree").toString();
        QVERIFY(!worktree.isEmpty() && QFileInfo(worktree).isDir());
        backend()->startTurn({}, -1, {{"worktree_path", worktree}, {"prompt", "linked"}},
                             [](const QJsonObject&, const QString&) {});
        const auto linked = [&] {
            for (const QVariantMap& row : conversations())
                if (row.value("title").toString() == QStringLiteral("linked") &&
                    !row.value("running").toBool())
                    return row;
            return QVariantMap{};
        };
        QTRY_VERIFY_WITH_TIMEOUT(!linked().isEmpty(), patience);
        QCOMPARE(linked().value("path").toString(), worktree);
        const auto groups = [&list] {
            QStringList paths;
            for (const auto* group : list->findChildren<QWidget*>("productRepositoryGroup"))
                paths.append(group->property("repositoryPath").toString());
            return paths;
        };
        QTRY_COMPARE_WITH_TIMEOUT(groups(), QStringList{repository}, patience);
        emit bar->conversationRequested(worktree, linked().value("id").toString());
        QTRY_COMPARE_WITH_TIMEOUT(agent->activePath(), worktree, patience);

        const QString moved = repository + QStringLiteral("-moved");
        QStringList offered;
        QString afterActivation;
        {
            QVERIFY(QDir().rename(repository, moved));
            const auto restore = qScopeGuard([&] {
                QFile::remove(repository);
                QDir().rename(moved, repository);
            });
            QVERIFY(QFile::link(moved, repository));
            // The repository of the conversation on screen is already open.
            emit bar->repositoryActivationRequested(repository);
            afterActivation = agent->activePath();
            offered = inMenu([&] {
                emit bar->conversationContextMenuRequested(path, loose->value("id").toString());
            });
        }
        QCOMPARE(afterActivation, worktree);
        QVERIFY2(offered.contains(QStringLiteral("joinTeamAction")), qPrintable(offered.join(' ')));

        // Its worktree is on this disk too, recorded as its own: Delete still offers no removal.
        manager->claimConversationWorktree(worktree, linked().value("id").toString(), worktree);
        QCOMPARE(manager->conversationOwnedWorktreePaths(worktree, linked().value("id").toString()),
                 QStringList{worktree});
        inMenu(
            [&] {
                emit bar->conversationContextMenuRequested(worktree,
                                                           linked().value("id").toString());
            },
            QStringLiteral("deleteConversationAction"));
        auto* deletion = remote->findChild<faifo::Dialog*>("conversationDeleteDialogCard");
        QVERIFY(deletion != nullptr);
        QVERIFY(deletion->findChild<QLabel*>("linkedWorktreePaths") == nullptr);
        deletion->reject();

        // A new conversation starts in the repository, without the form that uses this Mac's git.
        emit bar->newConversationRequested(repository);
        QCOMPARE(agent->activePath(), repository);
        QVERIFY(remote->findChild<faifo::Dialog*>("agentConversationDialogCard") == nullptr);

        // Delete was opened while connected and confirmed while away: nothing is deleted, then or
        // once the machine is back.
        const auto daemonSessions = [&] {
            return countIn(ask(backend()->daemonClient(), QStringLiteral("session.list")),
                           QStringLiteral("sessions"));
        };
        const auto bulkDialog = [&remote]() -> faifo::Dialog* {
            for (auto* card : remote->findChildren<faifo::Dialog*>("sidebarBulkActionDialog"))
                if (card->isOpen())
                    return card;
            return nullptr;
        };
        const qsizetype before = daemonSessions();
        QVERIFY(before >= 3);
        (void)inMenu([&] { emit list->selectionContextMenuRequested({*loose}, {teamId}); },
                     QStringLiteral("sidebarSelectionDelete"));
        QTRY_VERIFY_WITH_TIMEOUT(bulkDialog() != nullptr, patience);
        auto* accept = bulkDialog()->findChild<QAbstractButton*>("sidebarBulkActionAccept");
        QVERIFY(accept != nullptr);
        daemon.stop();
        QTRY_VERIFY_WITH_TIMEOUT(teams->isReadOnly(), patience);
        remote->statusBar()->clearMessage(); // the same text again is not told twice
        messages.clear();
        accept->click();
        QTRY_VERIFY_WITH_TIMEOUT(bulkDialog() == nullptr, patience);
        QVERIFY2(messages.join(' ').contains("is not connected."), qPrintable(messages.join(' ')));
        // Nor is a team request kept.
        const auto refused = std::make_shared<QString>();
        teams->commands()->send(
            QStringLiteral("test"), {}, QStringLiteral("team.delete"), {{"team_id", teamId}},
            [refused](const QJsonObject&, const QString& error) { *refused = error; });
        QVERIFY2(refused->contains("is not connected."), qPrintable(*refused));
        // A request the test gave up on is answered after the reconnect, into its own storage.
        QVERIFY(!ask(backend()->daemonClient(), QStringLiteral("session.list"), 50).answered);
        QVERIFY(daemon.start());
        QTRY_VERIFY_WITH_TIMEOUT(teams->isAvailable(), patience);
        // Requests go out in order, so a kept deletion would have been answered before this.
        QCOMPARE(daemonSessions(), before);
        QTRY_COMPARE_WITH_TIMEOUT(teams->teams().size(), 1, patience);

        // The window closes before the daemon answers: the late answer reaches nobody, and the
        // machine did what it was told. The open task's worktree stays.
        QTRY_VERIFY_WITH_TIMEOUT(idle(), patience);
        const QPointer<remote::DaemonClient> client = backend()->daemonClient();
        const auto answered = std::make_shared<bool>(false);
        teams->request(QStringLiteral("team.delete"),
                       {{"team_id", teamId}, {"remove_worktrees", true}},
                       [answered](const QJsonObject&, const QString&) { *answered = true; });
        // No event has run since, so the answer can only come after the window is gone.
        delete remote.data();
        QVERIFY(client != nullptr);
        const auto teamsLeft = [&client] {
            return countIn(ask(client, QStringLiteral("team.list")), QStringLiteral("teams"));
        };
        QTRY_COMPARE_WITH_TIMEOUT(teamsLeft(), 0, patience);
        QVERIFY(!*answered);
        QVERIFY(QFileInfo(worktree).isDir());

        // Only a team list counts as no teams left: not a request this daemon refuses, a lost
        // connection, or an answer without the list.
        const Reply refusal = ask(client, QStringLiteral("team.get"));
        QVERIFY(refusal.answered);
        QVERIFY(!refusal.error.isEmpty());
        const QString key = QStringLiteral("teams");
        QCOMPARE(countIn(refusal, key), -1);
        QCOMPARE(countIn({true, QStringLiteral("disconnected"), {}}, key), -1);
        QCOMPARE(countIn({true, {}, {{"ok", true}}}, key), -1);
        QCOMPARE(countIn({}, key), -1);
    }

    void aLinuxMachineOverTheRelayDrivesTheWindow() {
        r03::resetCredentials();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        FixtureTransport network;
        ControlV2Client client(QUrl{origin});
        EncryptedFixture fixture(client, network);
        SyntheticRelay relay(network, fixture, client);
        RemoteControlTestAccess::restorePoll(client, 10);
        // The host answers transcript reads with a short window and pending approvals, approval
        // answers and session creation in the daemon's result shapes.
        RestoreHost restore(fixture);
        restore.clientSigning = relay.clientSigning;
        restore.pages = [&restore](const QJsonObject&) {
            return QJsonObject{
                {"ok", true},
                {"transcript_window_version", 1},
                {"session_id", restore.session},
                {"session_generation", restore.generation},
                {"snapshot_cursor", 9},
                {"projection_revision", 1},
                {"before_cursor", 3},
                {"has_more_before", false},
                {"events", QJsonArray{restore.event(3, 1, {{"text", "relay history prompt"}},
                                                    "user.message")}}};
        };
        relay.restore = &restore;
        bool approved = false;
        // The host's events for opaque-session follow the restored window (cursor 9).
        int cursor = 9;
        relay.results = [&](const QString& kind, const QJsonObject&) -> QJsonObject {
            if (kind == "session.pending_approvals")
                return {{"pending_approvals",
                         approved ? QJsonArray{}
                                  : QJsonArray{QJsonObject{{"approval_id", "approval-1"},
                                                           {"kind", "command"},
                                                           {"revision", 1},
                                                           {"command", "make test"}}}}};
            if (kind == "approval.resolve") {
                approved = true;
                relay.events.append(
                    fixture.event(++cursor, "approval.resolved", {{"approval_id", "approval-1"}}));
                return {{"accepted", kind}};
            }
            if (kind == "session.start_turn") {
                // A streamed answer names its item, as the daemon's deltas do.
                relay.events.append(fixture.event(
                    ++cursor, "assistant.delta",
                    {{"item_id", "relay-answer"}, {"delta", "private fixture text"}}));
                return {{"turn_sequence", 2}};
            }
            if (kind == "session.create")
                return {{"session_id", "created-session"}, {"generation", 3}, {"turn_sequence", 1}};
            return {};
        };
        // The host is away at first: the worktrees are listed but not yet verified by it.
        relay.hostPaused = true;

        // Connections: the Relay lists the host, the account is entitled, the link runs.
        // The app's one set of machines, as main() makes it: its session is entitled to the
        // Relay, and each listed host's link runs over the loopback relay.
        LinuxMachines machines;
        RemoteControlTestAccess::paired(*machines.client());
        RemoteControlTestAccess::entitle(*machines.client(), QJsonArray{"ketplus.relay"});
        machines.loading_ = true; // the listing comes from this flow, not the network
        machines.attachRelayBackend([&client, &dir](const QString& relayId) {
            return std::make_unique<LoopbackRelayLink>(&client, relayId,
                                                       dir.filePath(relayId + ".outbox.json"));
        });
        LinuxMachineModel& model = *machines.model();
        // As in the window, where SSH and the Relay are attached together.
        model.setBackendsAttached(true);
        QVERIFY(model.relayEntitled());
        LinuxRelayMachines& relayMachines = *machines.relay_;
        QStringList pickerLabels;
        QStringList listed;
        connect(&machines, &LinuxMachines::machinesChanged, this,
                [&](const QStringList& ids, const QStringList& names) {
                    listed = ids;
                    pickerLabels = names;
                });

        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(workspace_.path());
        window.resize(1100, 760);
        window.show();
        auto* bar = window.findChild<ActivityBar*>();
        QVERIFY(bar != nullptr);
        MachineSelection* selection = window.machineComposition()->selection();
        window.useLinuxMachines(&machines);
        auto* connections = window.findChild<LinuxMachinesSection*>();
        QVERIFY(connections != nullptr);

        const QString machineId = CloudCrypto::keyFingerprint(fixture.hostKeys);
        relayMachines.setListed(
            {{"linux-host", machineId, "builder", QDateTime::currentDateTimeUtc()}});
        relayMachines.setEnabled(true);
        QTRY_VERIFY(listed == QStringList{machineId} && relayMachines.backend(machineId) &&
                    relayMachines.backend(machineId)->connectionState() == State::Connected);
        auto* backend = relayMachines.backend(machineId);
        QCOMPARE(backend->machineId(), machineId);
        QTRY_VERIFY(pickerLabels.size() == 1 && pickerLabels.first().contains("Relay") &&
                    pickerLabels.first().contains("Connected"));
        const auto rowState = [connections] {
            auto* state = connections->findChild<QLabel*>("linuxMachineState");
            return state != nullptr ? state->text() : QString{};
        };
        QTRY_COMPARE(rowState(), LinuxMachineModel::stateText(LinuxMachine::State::Connected));
        screenshotConnections(&machines, "relay-connections");

        // The picker selects the machine. Its worktree is pending until the host verifies it.
        QVERIFY(pick(bar, machineId));
        MachineWorkspaceView* view = window.machineComposition()->existingView();
        QVERIFY(shown(view));
        QVERIFY(!shown(window.findChild<AgentWorkspaceView*>("agentWorkspaceView")));
        view->startNewConversation();
        auto* picker = view->findChild<QComboBox*>("machineWorktreePicker");
        QVERIFY(picker != nullptr);
        const auto pickable = [picker](const QString& id) {
            const int index = picker->findData(id);
            auto* items = qobject_cast<QStandardItemModel*>(picker->model());
            return index >= 0 && items != nullptr && items->item(index)->isEnabled();
        };
        const auto pickerItems = [picker] {
            QStringList items;
            for (int i = 0; i < picker->count(); ++i)
                items.append(picker->itemText(i) + "=" + picker->itemData(i).toString());
            return items.join(',');
        };
        QTRY_VERIFY2_WITH_TIMEOUT(pickerItems().contains("verifying"), qPrintable(pickerItems()),
                                  patience);
        // wt-a holds a conversation whose metadata the host sealed; wt-empty is only in the
        // relay's index, so it waits for the host to sign it.
        QVERIFY(!pickable("wt-empty"));
        // The host returns: the verification lands and the worktree becomes selectable.
        relay.hostPaused = false;
        QTRY_VERIFY2_WITH_TIMEOUT(pickable("wt-empty"), qPrintable(pickerItems()), patience);
        QVERIFY(!pickerItems().contains("verifying"));
        QTRY_VERIFY_WITH_TIMEOUT(
            [&] {
                for (const auto& repository : window.machineComposition()->sidebarRepositories())
                    for (const auto& conversation : repository.conversations)
                        if (conversation.toMap().value("id").toString() == "opaque-session")
                            return true;
                return false;
            }(),
            patience);

        // The listed conversation opens with its transcript and its pending approval.
        view->openConversation("opaque-session");
        QTRY_COMPARE(view->openSessionId(), QStringLiteral("opaque-session"));
        QTRY_VERIFY_WITH_TIMEOUT(transcriptRows(*view).join('\n').contains("relay history prompt"),
                                 patience);
        QPushButton* approve = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((approve = view->findChild<QPushButton*>("machineApprove")) !=
                                         nullptr &&
                                     approve->isVisibleTo(view) && approve->isEnabled(),
                                 patience);
        approve->click();
        QTRY_VERIFY_WITH_TIMEOUT(approved, patience);
        QTRY_VERIFY_WITH_TIMEOUT(
            view->findChild<QPushButton*>("machineApprove") == nullptr ||
                !view->findChild<QPushButton*>("machineApprove")->isVisibleTo(view),
            patience);
        // A turn: the host's events reach the transcript through the Relay's event poll.
        auto* composer = view->findChild<QPlainTextEdit*>("machineComposer");
        auto* send = view->findChild<QPushButton*>("machineSend");
        QTRY_VERIFY(composer->isEnabled() && send->isEnabled());
        composer->setPlainText("continue over the relay");
        send->click();
        QTRY_VERIFY_WITH_TIMEOUT(transcriptRows(*view).join('\n').contains("private fixture text"),
                                 patience);
        screenshot(&window, "relay-window");
        screenshotPicker(bar, "relay-picker");
        // The relay only ever saw ciphertext.
        for (const auto& body : std::as_const(network.bodies))
            QVERIFY(!body.contains("continue over the relay"));

        // A new conversation queued while the host is away, across a relay outage.
        relay.hostPaused = true;
        view->startNewConversation();
        QTRY_VERIFY(pickable("wt-a"));
        picker->setCurrentIndex(picker->findData("wt-a"));
        QTRY_VERIFY(composer->isEnabled() && send->isEnabled());
        composer->setPlainText("queued over the relay");
        send->click();
        QTRY_VERIFY_WITH_TIMEOUT(
            [&] {
                const auto pending = qobject_cast<RelayMachineBackend*>(backend)->pendingCommands();
                for (const auto& id : pending)
                    if (relay.commands.value(id).value("kind") == "session.create")
                        return true;
                return false;
            }(),
            patience);
        QVERIFY(view->openSessionId().isEmpty());

        // Offline mid-session: the relay stops answering. The picker, the row and the composer
        // say so, and the window never shows This Mac's lists instead.
        relay.offline = true;
        QTRY_VERIFY_WITH_TIMEOUT(backend->connectionState() != State::Connected, patience);
        // ADR 0119: a route that lost its host is Reconnecting, then Offline.
        const auto down = [](const QString& text) {
            return text.contains("Reconnecting") || text.contains("Offline");
        };
        QTRY_VERIFY_WITH_TIMEOUT(pickerLabels.size() == 1 && down(pickerLabels.first()) &&
                                     down(machinePicker(bar)->currentText()),
                                 patience);
        QTRY_VERIFY(down(rowState()));
        QTRY_VERIFY(!composer->isEnabled());
        auto* reason = view->findChild<QLabel*>("machineComposerReason");
        QVERIFY(!reason->text().isEmpty());
        QCOMPARE(selection->machineId(), machineId);
        QVERIFY(shown(view));
        QVERIFY(!shown(window.findChild<AgentWorkspaceView*>("agentWorkspaceView")));

        // The relay and the host return: the route recovers by itself, and the queued create
        // completes through commandCompleted and opens the new conversation.
        relay.addSession("created-session");
        restore.session = "created-session";
        relay.offline = false;
        relay.hostPaused = false;
        QTRY_VERIFY_WITH_TIMEOUT(backend->connectionState() == State::Connected, patience);
        QTRY_VERIFY(pickerLabels.size() == 1 && pickerLabels.first().contains("Connected"));
        QTRY_COMPARE(rowState(), LinuxMachineModel::stateText(LinuxMachine::State::Connected));
        QTRY_COMPARE_WITH_TIMEOUT(view->openSessionId(), QStringLiteral("created-session"),
                                  patience);
        QTRY_VERIFY(qobject_cast<RelayMachineBackend*>(backend)->pendingCommands().isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(composer->isEnabled(), patience);

        // This Mac again.
        QVERIFY(pick(bar, "local"));
        QCOMPARE(selection->machineId(), QStringLiteral("local"));
        QVERIFY(!shown(view));
        QVERIFY(shown(window.findChild<AgentWorkspaceView*>("agentWorkspaceView")));
        QVERIFY(window.machineComposition()->sidebarRepositories().isEmpty());
    }

    // Relay access ends while a conversation is open, and returns.
    void aRefusedAccountSeesTheUpgradeHintUntilAccessReturns_data() {
        QTest::addColumn<bool>("named");
        QTest::newRow("rotation-names-entitlements") << true;
        QTest::newRow("rotation-names-none") << false;
    }
    void aRefusedAccountSeesTheUpgradeHintUntilAccessReturns() {
        QFETCH(bool, named);
        r03::resetCredentials();
        QTemporaryDir dir;
        FixtureTransport network;
        LinuxMachines machines;
        ControlV2Client& client = *machines.client();
        RemoteControlTestAccess::origin(client, QUrl{origin});
        EncryptedFixture fixture(client, network);
        SyntheticRelay relay(network, fixture, client);
        RemoteControlTestAccess::restorePoll(client, 10);
        RemoteControlTestAccess::entitle(client, {"ketplus.relay"});
        RestoreHost restore(fixture);
        restore.clientSigning = relay.clientSigning;
        restore.pages = [&restore](const QJsonObject&) {
            return QJsonObject{
                {"ok", true},
                {"transcript_window_version", 1},
                {"session_id", restore.session},
                {"session_generation", restore.generation},
                {"snapshot_cursor", 9},
                {"projection_revision", 1},
                {"before_cursor", 3},
                {"has_more_before", false},
                {"events", QJsonArray{restore.event(3, 1, {{"text", "relay history prompt"}},
                                                    "user.message")}}};
        };
        relay.restore = &restore;
        relay.results = [](const QString& kind, const QJsonObject&) -> QJsonObject {
            return kind == "session.pending_approvals"
                       ? QJsonObject{{"pending_approvals", QJsonArray{}}}
                       : QJsonObject{};
        };
        machines.attachRelayBackend([&client, &dir](const QString& relayId) {
            return std::make_unique<LoopbackRelayLink>(&client, relayId,
                                                       dir.filePath(relayId + ".outbox.json"));
        });
        machines.model()->setBackendsAttached(true);
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.openFolder(workspace_.path());
        window.resize(1100, 760);
        window.show();
        window.useLinuxMachines(&machines);
        auto* connections = window.findChild<LinuxMachinesSection*>();
        QVERIFY(connections != nullptr);
        machines.start();
        const QString machineId = CloudCrypto::keyFingerprint(fixture.hostKeys);
        const auto connected = [&] {
            const auto* machine = machines.model()->machine(machineId);
            return machine != nullptr && machine->state == LinuxMachine::State::Connected;
        };
        QTRY_VERIFY_WITH_TIMEOUT(connected(), patience);
        QCOMPARE(relay.refreshes, 0);
        QVERIFY(pick(window.findChild<ActivityBar*>(), machineId));
        MachineWorkspaceView* view = window.machineComposition()->existingView();
        QVERIFY(shown(view));
        // A conversation opens once the host's list names it.
        QTRY_VERIFY_WITH_TIMEOUT(
            [&] {
                for (const auto& repository : window.machineComposition()->sidebarRepositories())
                    for (const auto& conversation : repository.conversations)
                        if (conversation.toMap().value("id").toString() == "opaque-session")
                            return true;
                return false;
            }(),
            patience);
        view->openConversation("opaque-session");
        QTRY_VERIFY_WITH_TIMEOUT(transcriptRows(*view).join('\n').contains("relay history prompt"),
                                 patience);
        auto* composer = view->findChild<QPlainTextEdit*>("machineComposer");
        auto* send = view->findChild<QPushButton*>("machineSend");
        auto* reason = view->findChild<QLabel*>("machineComposerReason");
        QTRY_VERIFY(composer->isEnabled() && send->isEnabled());

        // The grant ends; the session still names it until the relay refuses a message.
        if (named)
            relay.entitlements = QJsonArray{};
        relay.refuseCommands = true;
        composer->setPlainText("refused message");
        send->click();
        QTRY_VERIFY_WITH_TIMEOUT(!machines.model()->relayEntitled(), patience);
        QTRY_COMPARE(reason->text(), relayAccessHint());
        QVERIFY(!composer->isEnabled());
        QTRY_VERIFY(connections->findChild<QLabel*>("linuxMachineState") != nullptr);
        QTRY_COMPARE(connections->findChild<QLabel*>("linuxMachineState")->text(),
                     QStringLiteral("Needs Pro"));
        auto* note = connections->findChild<QLabel*>("linuxMachinePresence");
        QVERIFY(note != nullptr);
        QVERIFY2(note->text().contains(relayAccessHint()), qPrintable(note->text()));
        for (const auto* label : window.findChildren<QLabel*>())
            QVERIFY2(!label->text().contains("entitlement_required"), qPrintable(label->text()));
        QCOMPARE(relay.refreshes, 1);
        screenshotConnections(&machines, "relay-access-ended-connections");
        screenshot(&window, "relay-access-ended-window");
        int submitted = 0;
        for (const auto& times : std::as_const(relay.submissions))
            submitted += times;

        // Access returns: showing Connections finds it, and the machine connects by itself.
        relay.entitlements = QJsonArray{"ketplus.relay"};
        relay.refuseCommands = false;
        machines.accessRefreshed_.invalidate();
        machines.start();
        QTRY_VERIFY_WITH_TIMEOUT(connected(), patience);
        QTRY_VERIFY_WITH_TIMEOUT(composer->isEnabled(), patience);
        QTRY_VERIFY(!reason->text().contains(relayAccessHint()));
        for (auto it = relay.commands.cbegin(); it != relay.commands.cend(); ++it)
            QVERIFY(it.value().value("kind") != "session.start_turn");
        QVERIFY(submitted > 0);
    }

    void pairingWithoutRelayAccessShowsTheUpgradeHint_data() {
        QTest::addColumn<bool>("claimed");
        QTest::newRow("on-claim") << false;
        QTest::newRow("on-approval") << true;
    }
    void pairingWithoutRelayAccessShowsTheUpgradeHint() {
        QFETCH(bool, claimed);
        r03::resetCredentials();
        FixtureTransport network;
        LinuxMachines machines;
        ControlV2Client& client = *machines.client();
        RemoteControlTestAccess::origin(client, QUrl{origin});
        EncryptedFixture fixture(client, network);
        SyntheticRelay relay(network, fixture, client);
        RemoteControlTestAccess::entitle(client, {"ketplus.relay"});
        machines.syncEntitlement();
        QVERIFY(machines.model()->relayEntitled());
        // The session keeps naming the Relay, so the card itself has to say it was refused.
        relay.entitlements = QJsonArray{"ketplus.relay"};
        const auto own = client.identity();
        const auto keys = own.value("keys").toObject();
        const auto digest = QString::fromLatin1(
            QCryptographicHash::hash(CloudCrypto::canonical({"ticket", "remote-client", 1,
                                                             keys.value("agreementPublicKey"),
                                                             keys.value("signingPublicKey")}),
                                     QCryptographicHash::Sha256)
                .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
        const auto ticketPath = prefix + "/v2/mobile/pairing/tickets/ticket";
        network.replies.insert(
            ticketPath + "/claim",
            QJsonObject{
                {"id", "ticket"},
                {"machineId", "linux-host"},
                {"status", "claimed"},
                {"claimDigest", digest},
                {"claimedDevice", QJsonObject{{"id", "remote-client"},
                                              {"installationId", own.value("installationId")},
                                              {"platform", hostPlatform()},
                                              {"keyVersion", 1},
                                              {"status", "pending"}}}});
        relay.refuseCommands = !claimed;
        QWidget window;
        window.resize(900, 700);
        window.show();
        auto* dialog = openLinuxConnectDialog(&window, machines.model(), &client, {});
        auto* link = dialog->findChild<faifo::TextField*>("linuxPairingLink");
        auto* feedback = dialog->findChild<QLabel*>("linuxPairingFeedback");
        QVERIFY(link != nullptr && feedback != nullptr);
        QUrlQuery query;
        query.addQueryItem("ticket", "ticket");
        query.addQueryItem("secret", QString(64, 'A'));
        query.addQueryItem("machine", "linux-host");
        query.addQueryItem("kv", "1");
        query.addQueryItem("fp", CloudCrypto::keyFingerprint(fixture.hostKeys));
        link->setText("ketplus://pair?" + query.toString(QUrl::FullyEncoded));
        if (claimed) {
            QTRY_VERIFY(network.paths.contains(ticketPath + "/claim"));
            relay.refuseCommands = true;
        }
        QTRY_COMPARE_WITH_TIMEOUT(feedback->text(), relayAccessHint(), patience);
        QTRY_COMPARE(relay.refreshes, 1);
        // Nothing keeps asking about a pairing the relay refused.
        const auto requests = network.paths.size();
        QTest::qWait(2300);
        QCOMPARE(network.paths.size(), requests);
        QCOMPARE(relay.refreshes, 1);
        dialog->reject();
    }
};

QTEST_MAIN(MachineEndToEndTest)
#include "MachineEndToEndTest.moc"
