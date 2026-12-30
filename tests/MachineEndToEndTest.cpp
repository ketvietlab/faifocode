#include "DaemonClient.h"
#include "FaifoCommandPalette.h"
#include "FaifoDialog.h"
#include "FaifoSelect.h"
#include "FaifoSidebarTree.h"
#include "FaifoTextArea.h"
#include "FaifoTextField.h"
#include "FileEventHealth.h"
#include "LoopbackDaemon.h"
#include "MachineShell.h"
#include "MachineTranscriptRows.h"
#include "SshFixture.h"
#include "SyntheticRelay.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/McpToolResultMedia.h"
#include "app/AgentWorktreeDialog.h"
#include "app/MachineSearch.h"
#include "app/MachineWindows.h"
#include "app/MainWindow.h"
#include "app/SpotlightDialog.h"
#include "control/RelayAccess.h"
#include "editor/EditorWidget.h"
#include "editor/ImageView.h"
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
#include "workspace/AtlasIndex.h"
#include "workspace/ExplorerPanel.h"
#include "workspace/SearchPanel.h"
#include "workspace/SidebarRepositoryList.h"
#include "workspace/SidebarSections.h"
#include <QScopeGuard>

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QComboBox>
#include <QElapsedTimer>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QQuickItem>
#include <QQuickView>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QTreeView>
#include <QUrlQuery>
#include <QtTest>

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>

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
    // In the app's window the sidebar is beside the workbench, one section for each machine.
    if (faifocode::testing::shellOf(window) != nullptr) {
        for (const auto* row : faifocode::testing::sidebarRows(window))
            titles.append(row->text());
        return titles;
    }
    for (const auto* row : window.findChildren<faifo::SidebarRow*>())
        if (row->isVisibleTo(&window))
            titles.append(row->text());
    return titles;
}

// The names of the team folders the sidebar shows; they are branches, not SidebarRows.
QStringList sidebarTeams(const MainWindow& window) {
    QStringList names;
    const QWidget* root = &window;
    const QWidget* shell = &window;
    if (faifocode::testing::shellOf(window) != nullptr) {
        root = faifocode::testing::sidebarListOf(window);
        shell = window.window();
    }
    if (root == nullptr)
        return names;
    for (const auto* name : root->findChildren<QAbstractButton*>("productTeamFolderName"))
        if (name->isVisibleTo(shell))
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
        // The selected theme is a file every running copy of these tests would share and follow.
        ThemeManager theme(*qApp, nullptr, QDir(settings_.path()).filePath("color-schemes"));
        const auto restoreTheme = qScopeGuard([&] { theme.setMode(ThemeManager::Mode::Light); });
        theme.setMode(dark ? ThemeManager::Mode::Dark : ThemeManager::Mode::Light);
        ActivityBar bar;
        bar.applyZoom(100);
        // As the window does: the application's style sheet, applied again, takes the picker's
        // height, and the theme's folder can report the selection above only later.
        connect(&theme, &ThemeManager::themeChanged, &bar, [&bar] { bar.applyZoom(100); });
        bar.resize(ActivityBar::kWidth, 760);
        bar.show();
        // The default width, or what the top band needs with the Attention bell.
        QCOMPARE(bar.width(), qMax(ActivityBar::kWidth, bar.narrowestSidebarWidth()));
        auto* picker = machinePicker(&bar);
        QVERIFY(picker);
        for (auto state : {LinuxMachine::State::Connected, LinuxMachine::State::Connecting,
                           LinuxMachine::State::Reconnecting, LinuxMachine::State::Offline}) {
            LinuxMachine machine;
            machine.name = QStringLiteral("A very long machine name which must be elided");
            machine.route = LinuxMachine::Route::Ssh;
            machine.state = state;
            const QString label = LinuxMachineModel::pickerLabel(machine);
            // This computer is always listed first: alone, it leaves no picker.
            bar.setMachines({QStringLiteral("local"), QStringLiteral("fixture")},
                            {QStringLiteral("This computer"), label}, QStringLiteral("fixture"));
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
        QAbstractButton* approve = nullptr;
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
        QTRY_VERIFY2_WITH_TIMEOUT((approve = view->findChild<QAbstractButton*>("machineApprove")) !=
                                          nullptr &&
                                      approve->isVisibleTo(view) && approve->isEnabled(),
                                  qPrintable(approvalState()), patience);
        approve->click();
        QTRY_VERIFY2_WITH_TIMEOUT(transcriptRows(*view).join('\n').contains("finished"),
                                  qPrintable(approvalState()), patience);
        screenshot(&window, "ssh-window");
        screenshotPicker(bar, "ssh-picker");
        QTRY_VERIFY_WITH_TIMEOUT(
            view->findChild<QAbstractButton*>("machineApprove") == nullptr ||
                !view->findChild<QAbstractButton*>("machineApprove")->isVisibleTo(view),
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
        std::unique_ptr<MachineWindows> registry;
        registry = std::make_unique<MachineWindows>(machines, [&] {
            return faifocode::testing::makeShell(theme, machines, *registry, {1100, 760});
        });
        MachineWindows& windows = *registry;
        const QPointer<MainWindow> mac = windows.showThisMac();
        QVERIFY(mac != nullptr);
        mac->openFolder(workspace_.path());
        auto* macBar = faifocode::testing::shellOf(*mac)->sidebar();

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

        // The connected machine has its workbench in the same window, behind This Mac's, under its
        // own section; the picker no longer lists it.
        QTRY_VERIFY_WITH_TIMEOUT(windows.machineWindow(machineId) != nullptr, patience);
        const QPointer<MainWindow> remote = windows.machineWindow(machineId);
        QVERIFY(remote != mac);
        QCOMPARE(remote->window(), mac->window());
        QCOMPARE(faifocode::testing::shellOf(*mac)->front(), mac.data());
        QCOMPARE(machinePicker(macBar)->findData(machineId), -1);
        QVERIFY(windows.openMachine(machineId));
        QCOMPARE(faifocode::testing::shellOf(*mac)->front(), remote.data());
        QVERIFY(!shown(mac->findChild<MachineWorkspaceView*>()));
        QCOMPARE(remote->windowMachine().id, machineId);
        QVERIFY(remote->window()->windowTitle().contains(remote->windowMachine().name));
        auto* remoteBar = faifocode::testing::shellOf(*remote)->sidebar();

        // The machine window's Agent Workspace and sidebar are the machine's.
        auto* agent = remote->findChild<AgentWorkspaceView*>("agentWorkspaceView");
        QTRY_VERIFY(shown(agent));
        QTRY_VERIFY(agent->agentAvailable());
        QCOMPARE(agent->hostName(), remote->windowMachine().name);
        QTRY_VERIFY_WITH_TIMEOUT(sidebarTitles(*remote).contains(QStringLiteral("continue")),
                                 patience);
        faifo::SidebarRow* row = nullptr;
        for (auto* candidate : faifocode::testing::sidebarRows(*remote))
            if (candidate->text() == QStringLiteral("continue"))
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
        screenshot(remote->window(), "ssh-machine-window");

        // An image from the composer reaches the machine's provider and leaves the draft empty.
        {
            QTRY_VERIFY_WITH_TIMEOUT(!agent->sessionRunning(), patience);
            QImage image(16, 16, QImage::Format_RGB32);
            image.fill(Qt::red);
            const QString path = fixture.path("composer.png");
            QVERIFY(image.save(path));
            agent->addAttachments({path});
            auto* composer = agent->quickView()->rootObject();
            auto* prompt = composer->findChild<QQuickItem*>("agentPrompt");
            QVERIFY(prompt != nullptr);
            prompt->setProperty("text", "match this image");
            QVERIFY(QMetaObject::invokeMethod(composer, "submitCurrentPrompt"));
            QTRY_COMPARE_WITH_TIMEOUT(turns(), 3, patience);
            QTRY_VERIFY2_WITH_TIMEOUT(agent->attachments().isEmpty(),
                                      qPrintable(agent->imageSend().value("error").toString()),
                                      patience);
            QCOMPARE(prompt->property("text").toString(), QString());
            QVERIFY(agent->imageSend().isEmpty());
        }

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

        // A shell on the machine changes the worktree; the window follows without Refresh.
        const auto shellWrite = [&worktree](const QString& name, const QByteArray& bytes) {
            QFile file(worktree + '/' + name);
            return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
        };
        const auto changed = [gitService](const QString& name) {
            const auto entries = gitService->snapshot().files;
            return std::any_of(entries.cbegin(), entries.cend(),
                               [&name](const auto& entry) { return entry.path == name; });
        };
#if defined(Q_OS_MACOS)
        // The machine here is this Mac: its daemon learns of these changes from fseventsd.
        QVERIFY(QDir().mkpath(fixture.path("file-events")));
        const auto lateReports = faifocode::test::lateFileEvents(faifocode::test::measureFileEvents(
            QFileInfo(fixture.path("file-events")).canonicalFilePath()));
        if (!lateReports.isEmpty())
            QSKIP(qPrintable(lateReports));
#endif
        QVERIFY(shellWrite("draft.md", "draft\n"));
        QTRY_VERIFY_WITH_TIMEOUT(fileRow("draft.md").isValid(), patience);
        QTRY_VERIFY_WITH_TIMEOUT(changed("draft.md"), patience);
        emit tree->clicked(fileRow("draft.md"));
        QTRY_VERIFY_WITH_TIMEOUT(editorFor("draft.md") != nullptr, patience);
        editorFor("draft.md")->replaceAllText("not saved yet\n");
        tree->setCurrentIndex(fileRow("notes.md"));
        QVERIFY(shellWrite("notes.md", "three\n"));
        QTRY_COMPARE_WITH_TIMEOUT(editorFor("notes.md")->text(), QByteArray("three\n"), patience);
        QVERIFY(!editorFor("notes.md")->document().isModified());
        QTRY_VERIFY_WITH_TIMEOUT(changed("notes.md"), patience);
        QVERIFY(shellWrite("draft.md", "from the shell\n"));
        QVERIFY(QFile::rename(worktree + "/scratch", worktree + "/moved"));
        QTRY_VERIFY_WITH_TIMEOUT(fileRow("moved").isValid() && !fileRow("scratch").isValid(),
                                 patience);
        QCOMPARE(editorFor("draft.md")->text(), QByteArray("not saved yet\n"));
        QVERIFY(editorFor("draft.md")->document().isModified());
        QCOMPARE(tree->currentIndex().data().toString(), QStringLiteral("notes.md"));
        QVERIFY(QDir(worktree + "/moved").removeRecursively());
        QTRY_VERIFY_WITH_TIMEOUT(!fileRow("moved").isValid(), patience);

        QCOMPARE(repositoryGit({"add", "."}), 0);
        QCOMPARE(repositoryGit({"commit", "-qm", "From a shell"}), 0);
        QTRY_VERIFY_WITH_TIMEOUT(gitService->snapshot().files.isEmpty(), patience);
        QCOMPARE(repositoryGit({"switch", "-qc", "shell-topic"}), 0);
        QTRY_COMPARE_WITH_TIMEOUT(gitService->snapshot().branch, QStringLiteral("shell-topic"),
                                  patience);

        // Once nothing changes, the window's own reads do not start another refresh.
        QTest::qWait(2'000);
        QSignalSpy refreshes(gitService, &GitService::snapshotChanged);
        QTest::qWait(3'000);
        QCOMPARE(refreshes.size(), 0);

        // The same file open in Agent Workspace too: both tabs follow the machine, and a tab
        // with unsaved text keeps it.
        const auto notesTabs = [&remote] {
            QList<EditorWidget*> editors;
            for (auto* editor : remote->findChildren<EditorWidget*>())
                if (QFileInfo(editor->document().filePath()).fileName() == "notes.md")
                    editors.append(editor);
            return editors;
        };
        const auto notesRead = [&notesTabs](const QByteArray& text) {
            const auto editors = notesTabs();
            return std::all_of(editors.cbegin(), editors.cend(),
                               [&text](const auto* editor) { return editor->text() == text; });
        };
        emit remoteBar->modeRequested(ActivityBar::Mode::AgentWorkspace);
        QTRY_VERIFY_WITH_TIMEOUT(shown(agent), patience);
        remote->openFile(worktree + "/notes.md");
        QTRY_COMPARE_WITH_TIMEOUT(notesTabs().size(), 2, patience);
        emit remoteBar->modeRequested(ActivityBar::Mode::Explorer);
        QTRY_VERIFY_WITH_TIMEOUT(files->isVisible(), patience);
        QVERIFY(shellWrite("notes.md", "in both tabs\n"));
        QTRY_VERIFY_WITH_TIMEOUT(notesRead("in both tabs\n"), patience);
        auto* edited = notesTabs().last();
        auto* clean = notesTabs().first();
        edited->replaceAllText("mine\n");
        QVERIFY(shellWrite("notes.md", "in the clean tab\n"));
        QTRY_COMPARE_WITH_TIMEOUT(clean->text(), QByteArray("in the clean tab\n"), patience);
        QCOMPARE(edited->text(), QByteArray("mine\n"));
        QVERIFY(edited->document().isModified());
        QVERIFY(edited->reloadFromDisk().ok);
        QTest::qWait(2'000);

        // What changed while the connection was away is read once it is back, and the window
        // keeps following after that.
        daemon.stop();
        QTRY_VERIFY_WITH_TIMEOUT(backend->connectionState() != State::Connected, patience);
        QVERIFY(shellWrite("notes.md", "four\n"));
        QVERIFY(shellWrite("while-away.txt", "\n"));
        // However long connecting takes, these count as written just before it.
        QCOMPARE(
            QProcess::execute(
                "touch", {"-t", QDateTime::currentDateTime().addDays(2).toString("yyyyMMddHHmm"),
                          worktree + "/notes.md", worktree}),
            0);
        QSignalSpy reads(machineFiles, SIGNAL(fileUsed()));
        QSignalSpy listings(tree->model(), SIGNAL(directoryLoaded(QString)));
        QVERIFY(reads.isValid() && listings.isValid());
        QVERIFY(daemon.start());
        QTRY_VERIFY_WITH_TIMEOUT(backend->connectionState() == State::Connected, patience);
        QTRY_VERIFY_WITH_TIMEOUT(fileRow("while-away.txt").isValid(), patience);
        QTRY_VERIFY_WITH_TIMEOUT(notesRead("four\n"), patience);
        QTRY_VERIFY_WITH_TIMEOUT(changed("while-away.txt"), patience);
        // Each tab without unsaved text and each listed folder was read once, not once for the
        // new connection and again for the recent change.
        QTest::qWait(3'000);
        QCOMPARE(reads.size(), 2);
        QStringList folders;
        for (const auto& listing : std::as_const(listings))
            folders.append(listing.at(0).toString());
        QCOMPARE(folders.count(files->rootPath()), 1);
        QCOMPARE(QSet<QString>(folders.cbegin(), folders.cend()).size(), folders.size());
        QCOMPARE(editorFor("draft.md")->text(), QByteArray("not saved yet\n"));
        QVERIFY(shellWrite("after.txt", "\n"));
        QTRY_VERIFY_WITH_TIMEOUT(fileRow("after.txt").isValid(), patience);
        QTRY_VERIFY_WITH_TIMEOUT(changed("after.txt"), patience);
        // The tab's unsaved text would ask when the window closes.
        QVERIFY(editorFor("draft.md")->reloadFromDisk().ok);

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
                    // By name: in a narrow pane the button shows only its icon.
                    if (button->objectName() == QStringLiteral("diffOpen") && button->isVisible())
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

        // Discard Changes goes through the machine's daemon, for the version that was shown.
        const auto shownRevision = [gitService](const QString& name) {
            for (const auto& entry : gitService->snapshot().files)
                if (entry.path == name && entry.hasUnstagedChange())
                    return entry.revision;
            return QString{};
        };
        // Replaced in one step: the window refreshes on its own, and a status read between
        // emptying the file and writing it would show a version that is gone a moment later.
        const auto editNotes = [&notesPath](const QByteArray& text) {
            QSaveFile notes(notesPath);
            return notes.open(QIODevice::WriteOnly) && notes.write(text) == text.size() &&
                   notes.commit();
        };
        const auto readNotes = [&notesPath] {
            QFile notes(notesPath);
            return notes.open(QIODevice::ReadOnly) ? notes.readAll() : QByteArray{};
        };
        // notes.md is listed as changed already, so each edit is waited for by its own revision.
        const QString earlierRevision = shownRevision("notes.md");
        QVERIFY(editNotes("discard me\n"));
        gitService->refresh();
        QTRY_VERIFY_WITH_TIMEOUT(!shownRevision("notes.md").isEmpty() &&
                                     shownRevision("notes.md") != earlierRevision,
                                 patience);
        const QString staleRevision = shownRevision("notes.md");
        QTest::qWait(20);
        QVERIFY(editNotes("newer edit\n"));
        mutations.clear();
        emit changes->discardRequested(notesPath, staleRevision);
        QTRY_COMPARE_WITH_TIMEOUT(mutations.size(), 1, patience);
        QVERIFY(!mutations.first().at(1).toBool());
        QCOMPARE(readNotes(), QByteArray("newer edit\n"));
        QTRY_VERIFY_WITH_TIMEOUT(!shownRevision("notes.md").isEmpty() &&
                                     shownRevision("notes.md") != staleRevision,
                                 patience);
        mutations.clear();
        emit changes->discardRequested(notesPath, shownRevision("notes.md"));
        QTRY_COMPARE_WITH_TIMEOUT(mutations.size(), 1, patience);
        QVERIFY2(mutations.first().at(1).toBool(), qPrintable(mutations.first().at(2).toString()));
        QCOMPARE(readNotes(), QByteArray("three\n"));

        // ADR 0144: an image opens in the image view from the bytes the machine sent.
        {
            QImage picture(12, 8, QImage::Format_RGB32);
            picture.fill(Qt::red);
            QVERIFY(picture.save(worktree + "/shot.png"));
            QFile broken(worktree + "/broken.png");
            QVERIFY(broken.open(QIODevice::WriteOnly) && broken.write("not a picture") > 0);
            QFile binary(worktree + "/tool.bin");
            QVERIFY(binary.open(QIODevice::WriteOnly) && binary.write(QByteArray("\x7f"
                                                                                 "ELF\0\1\2\3",
                                                                                 8)) == 8);
        }
        emit remoteBar->modeRequested(ActivityBar::Mode::Explorer);
        QTRY_VERIFY_WITH_TIMEOUT(fileRow("shot.png").isValid(), patience);
        emit tree->clicked(fileRow("shot.png"));
        QTRY_VERIFY_WITH_TIMEOUT(remote->findChild<ImageView*>() != nullptr, patience);
        QCOMPARE(remote->findChild<ImageView*>()->imageSize(), QSize(12, 8));
        // Its tab follows the file, as the text tabs do.
        {
            QImage larger(20, 10, QImage::Format_RGB32);
            larger.fill(Qt::blue);
            QVERIFY(larger.save(worktree + "/shot.png"));
        }
        QTRY_COMPARE_WITH_TIMEOUT(remote->findChild<ImageView*>()->imageSize(), QSize(20, 10),
                                  patience);

        // Links in the transcript open the machine's file at its line; the others say why not.
        emit remoteBar->modeRequested(ActivityBar::Mode::AgentWorkspace);
        QTRY_VERIFY_WITH_TIMEOUT(shown(agent), patience);
        QVERIFY(machineFiles->write(worktree + "/lines.txt", "a\nb\nc\nd\n", {}, true).ok);
        agent->openRelativeFile("lines.txt:3");
        QTRY_VERIFY_WITH_TIMEOUT(editorFor("lines.txt") != nullptr, patience);
        QCOMPARE(editorFor("lines.txt")->document().fileSystem(), machineFiles);
        QTRY_COMPARE_WITH_TIMEOUT(editorFor("lines.txt")->currentLine(), 3, patience);
        const auto refusedLink = [&](const QString& link, const QString& reason) {
            messages.clear();
            agent->openRelativeFile(link);
            return QTest::qWaitFor(
                [&] {
                    return std::any_of(
                        messages.cbegin(), messages.cend(),
                        [&](const QString& message) { return message.contains(reason); });
                },
                patience);
        };
        QVERIFY2(refusedLink("/etc/hosts", "outside the worktrees"),
                 qPrintable(messages.join(" | ")));
        QVERIFY2(refusedLink("tool.bin", "not text or an image"), qPrintable(messages.join(" | ")));
        QVERIFY2(refusedLink("gone.txt", "not found"), qPrintable(messages.join(" | ")));
        QTRY_VERIFY_WITH_TIMEOUT(
            std::any_of(gitService->snapshot().files.cbegin(), gitService->snapshot().files.cend(),
                        [](const auto& entry) { return entry.path == "lines.txt"; }),
            patience);
        agent->requestFileDiff("lines.txt");
        QTRY_VERIFY_WITH_TIMEOUT(
            [&] {
                const auto views = remote->findChildren<GitDiffView*>();
                return std::any_of(views.cbegin(), views.cend(), [&](const auto* diff) {
                    return diff->filePath() == worktree + "/lines.txt";
                });
            }(),
            patience);
        // Discarded above, so it has no diff: the file opens, as it does for This Mac.
        QTRY_VERIFY_WITH_TIMEOUT(!changed("notes.md"), patience);
        const auto notesVisible = [&notesTabs] {
            const auto editors = notesTabs();
            return std::any_of(editors.cbegin(), editors.cend(),
                               [](const auto* editor) { return editor->isVisible(); });
        };
        QVERIFY(!notesVisible());
        agent->requestFileDiff("notes.md");
        QTRY_VERIFY_WITH_TIMEOUT(notesVisible(), patience);

        // Transcript images come through session.media.read of the real daemon.
        const auto transcriptImage = [&](const QString& name) {
            return agent->machineImage(mcp_media::machineImageSource(worktree + '/' + name));
        };
        QTRY_VERIFY2_WITH_TIMEOUT(
            !transcriptImage("shot.png").value("source").toUrl().isEmpty(),
            qPrintable(transcriptImage("shot.png").value("reason").toString()), patience);
        QTRY_VERIFY_WITH_TIMEOUT(
            !transcriptImage("broken.png").value("reason").toString().isEmpty(), patience);

        // The history is restored while the machine cannot read the worktree: the slot says so,
        // and the image is back once the machine answers again.
        auto* restored = remote->findChild<AgentSessionManager*>();
        QVERIFY(restored != nullptr);
        QVERIFY(QDir(worktree).rename(".git", ".git-away"));
        emit restored->messagesReset(worktree, {});
        QTRY_VERIFY2_WITH_TIMEOUT(
            transcriptImage("shot.png").value("reason").toString().contains("which worktree"),
            qPrintable(transcriptImage("shot.png").value("reason").toString()), patience);
        QVERIFY(QDir(worktree).rename(".git-away", ".git"));
        auto* client = remote->windowMachine().daemon.data();
        QVERIFY(client != nullptr);
        emit client->readyChanged(false);
        emit client->readyChanged(true);
        QTRY_VERIFY2_WITH_TIMEOUT(
            !transcriptImage("shot.png").value("source").toUrl().isEmpty(),
            qPrintable(transcriptImage("shot.png").value("reason").toString()), patience);
        QTRY_VERIFY_WITH_TIMEOUT(gitService->snapshot().isRepository() && changed("lines.txt"),
                                 patience);

        // Search runs on the machine: its ignore rules hold, and a tab's unsaved text counts
        // instead of the file.
        const auto writeHere = [&worktree](const QString& name, const QByteArray& bytes) {
            QFile file(worktree + "/" + name);
            return QDir().mkpath(QFileInfo(file).path()) && file.open(QIODevice::WriteOnly) &&
                   file.write(bytes) == bytes.size();
        };
        const auto readHere = [&worktree](const QString& name) {
            QFile file(worktree + "/" + name);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
        };
        QVERIFY(writeHere(".gitignore", "ignored/\n"));
        QVERIFY(writeHere("ignored/no.txt", "needle\n"));
        QVERIFY(writeHere("found/a.txt", "one\nsome Needle here\n"));
        QVERIFY(writeHere("found/b.txt", "needle needles\n"));
        QVERIFY(writeHere("found/c.log", "needle\n"));
        QVERIFY(writeHere("found/large.txt", "needle\n" + QByteArray(600 * 1024, 'x') + "\n"));
        notesEditor->replaceAllText("needle in a tab\n");
        emit remoteBar->modeRequested(ActivityBar::Mode::Search);
        auto* search = remote->findChild<SearchPanel*>(QStringLiteral("searchPanel"));
        QVERIFY(search != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(search->isVisible(), patience);
        const auto names = [search, &worktree] {
            QStringList paths;
            for (const auto& path : search->resultPaths())
                paths.append(QDir(worktree).relativeFilePath(path));
            return paths;
        };
        const auto lookFor = [&](const WorkspaceSearchOptions& options) {
            search->setOptions(options);
            emit search->searchRequested();
            return QTest::qWaitFor([search] { return !search->isSearching(); }, patience);
        };
        QVERIFY(lookFor({.query = "needle"}));
        QCOMPARE(names(), QStringList({"found/a.txt", "found/b.txt", "found/c.log",
                                       "found/large.txt", "notes.md"}));
        QCOMPARE(search->resultMatchCount(), 6);
        screenshot(remote->window(), "ssh-machine-search");
        // notes.md is open in two tabs. The one with unsaved text counts, whichever it is.
        QCOMPARE(notesTabs().size(), 2);
        auto* otherNotes =
            notesTabs().first() == notesEditor ? notesTabs().last() : notesTabs().first();
        QVERIFY(notesEditor->reloadFromDisk().ok);
        otherNotes->replaceAllText("needle in the other tab\n");
        QVERIFY(lookFor({.query = "needle", .includePatterns = "notes.md"}));
        QCOMPARE(names(), QStringList{"notes.md"});
        QVERIFY(otherNotes->reloadFromDisk().ok);
        notesEditor->replaceAllText("needle in a tab\n");
        QVERIFY(lookFor({.query = "needle",
                         .matchCase = true,
                         .wholeWord = true,
                         .includePatterns = "!*.log, !notes.md"}));
        QCOMPARE(names(), QStringList({"found/b.txt", "found/large.txt"}));
        QCOMPARE(search->resultMatchCount(), 2);
        QVERIFY(lookFor({.query = "^some n\\w+", .regex = true}));
        QCOMPARE(names(), QStringList{"found/a.txt"});
        emit search->matchActivated(worktree + "/found/a.txt", 2, 5, 6);
        QTRY_VERIFY_WITH_TIMEOUT(editorFor("a.txt") != nullptr, patience);
        QCOMPARE(editorFor("a.txt")->document().fileSystem(), machineFiles);
        QCOMPARE(editorFor("a.txt")->selectedText(), QStringLiteral("Needle"));

        // Replace All needs every result: a tab with one more match than a search lists, and a
        // search cancelled between two pages, keep it off.
        auto* replaceAll =
            search->findChild<QAbstractButton*>(QStringLiteral("searchReplaceAllButton"));
        QVERIFY(replaceAll != nullptr);
        const auto tabWith = [notesEditor](const int lines) {
            notesEditor->replaceAllText(QByteArray("needle\n").repeated(lines));
        };
        tabWith(10'001);
        QVERIFY(lookFor({.query = "needle", .includePatterns = "notes.md"}));
        QCOMPARE(search->resultMatchCount(), 10'000);
        QVERIFY(search->resultsTruncated());
        QVERIFY(!replaceAll->isEnabled());
        tabWith(10'000);
        QVERIFY(lookFor({.query = "needle", .includePatterns = "notes.md"}));
        QCOMPARE(search->resultMatchCount(), 10'000);
        QVERIFY(replaceAll->isEnabled());

        // The first files fill pages of their own; the tab after them takes the expression very
        // long, which must not hold up the window or Cancel.
        const QByteArray full = ("needle " + QByteArray(250, 'x') + "\n").repeated(2000);
        QVERIFY(writeHere("found/pages-1.txt", full));
        QVERIFY(writeHere("found/pages-2.txt", full));
        notesEditor->replaceAllText((QByteArray(64, 'a') + "b\n").repeated(20'000));
        search->setOptions({.query = "needle|(?:a+)+$",
                            .regex = true,
                            .includePatterns = "found/pages-*, notes.md"});
        emit search->searchRequested();
        QTRY_VERIFY_WITH_TIMEOUT(names().contains("found/pages-1.txt"), patience);
        QElapsedTimer beat;
        qint64 longest = 0;
        QTimer beats;
        connect(&beats, &QTimer::timeout, this,
                [&] { longest = std::max(longest, beat.restart()); });
        QTest::qWait(1'000);
        beat.start();
        beats.start(10);
        QTest::qWait(1'000);
        beats.stop();
        QVERIFY(search->isSearching());
        QVERIFY2(longest < 500, qPrintable(QString::number(longest)));
        QVERIFY(!replaceAll->isEnabled());
        beat.restart();
        emit search->cancelRequested();
        QVERIFY2(beat.elapsed() < 500, qPrintable(QString::number(beat.elapsed())));
        QVERIFY(!search->isSearching());
        QVERIFY(search->resultMatchCount() > 0);
        QVERIFY(search->resultsTruncated());
        QVERIFY(!replaceAll->isEnabled());
        QVERIFY(QFile::remove(worktree + "/found/pages-1.txt"));
        QVERIFY(QFile::remove(worktree + "/found/pages-2.txt"));
        notesEditor->replaceAllText("needle in a tab\n");

        // Replace changes a tab in the editor and saves the other files on the machine; one that
        // cannot be saved there is named with the reason and left alone.
        QVERIFY(lookFor({.query = "needle", .includePatterns = "found/**, !*.log"}));
        QCOMPARE(names(), QStringList({"found/a.txt", "found/b.txt", "found/large.txt"}));
        auto* replacement = search->findChild<QLineEdit*>(QStringLiteral("searchReplaceEdit"));
        QVERIFY(replacement != nullptr);
        replacement->setText("pin");
        QStringList dialogs;
        // A file that outgrew the limit since the search. Search itself stops at 5 MiB.
        QVERIFY(writeHere("found/large.txt",
                          "needle\n" + QByteArray(machineFiles->maximumFileBytes(), 'x')));
        QTimer answers;
        connect(&answers, &QTimer::timeout, this, [&dialogs] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (box == nullptr)
                return;
            dialogs.append(box->text());
            // QMessageBox::question reads the clicked button, not the result code.
            box->button(box->standardButtons().testFlag(QMessageBox::Yes) ? QMessageBox::Yes
                                                                          : QMessageBox::Ok)
                ->click();
        });
        answers.start(50);
        emit search->replaceAllRequested();
        answers.stop();
        QCOMPARE(dialogs.size(), 2);
        QVERIFY2(dialogs.first().contains(remote->windowMachine().name),
                 qPrintable(dialogs.first()));
        QVERIFY2(dialogs.last().contains("found/large.txt: "), qPrintable(dialogs.last()));
        QVERIFY(!dialogs.last().contains("b.txt"));
        QCOMPARE(readHere("found/b.txt"), QByteArray("pin pins\n"));
        QCOMPARE(readHere("found/a.txt"), QByteArray("one\nsome Needle here\n"));
        QCOMPARE(editorFor("a.txt")->text(), QByteArray("one\nsome pin here\n"));
        QVERIFY(readHere("found/large.txt").startsWith("needle\n"));
        QTRY_VERIFY_WITH_TIMEOUT(!search->isSearching(), patience);
        // Past one frame, but inside the limit, a file is read and saved in parts.
        const QByteArray filler = QByteArray(600 * 1024, 'x') + "\n";
        QVERIFY(writeHere("found/large.txt", "needle\n" + filler));
        QVERIFY(lookFor({.query = "needle", .includePatterns = "found/large.txt"}));
        QCOMPARE(names(), QStringList{"found/large.txt"});
        dialogs.clear();
        answers.start(50);
        emit search->replaceAllRequested();
        answers.stop();
        QCOMPARE(dialogs.size(), 1);
        QCOMPARE(readHere("found/large.txt"), "pin\n" + filler);
        QTRY_VERIFY_WITH_TIMEOUT(!search->isSearching(), patience);
        // With notes.md in two tabs, Replace All changes the tab that was searched. The text of
        // the other tab stays, whichever of them has unsaved text, and so does the file.
        const QByteArray savedNotes = readNotes();
        const auto replaceNotes = [&] {
            if (!lookFor({.query = "needle", .includePatterns = "notes.md"}) ||
                names() != QStringList{"notes.md"})
                return false;
            dialogs.clear();
            answers.start(50);
            emit search->replaceAllRequested();
            answers.stop();
            return dialogs.size() == 1 &&
                   QTest::qWaitFor([search] { return !search->isSearching(); }, patience);
        };
        for (auto [unsaved, clean] :
             {std::pair{notesEditor, otherNotes}, std::pair{otherNotes, notesEditor}}) {
            QVERIFY(clean->reloadFromDisk().ok);
            unsaved->replaceAllText("needle, unsaved\n");
            QVERIFY(replaceNotes());
            QCOMPARE(unsaved->text(), QByteArray("pin, unsaved\n"));
            QCOMPARE(clean->text(), savedNotes);
            QVERIFY(!clean->document().isModified());
            QCOMPARE(readNotes(), savedNotes);
        }
        // Both tabs have unsaved text, and it differs: only one is changed, the one searched.
        for (const bool swapped : {false, true}) {
            auto* once = swapped ? otherNotes : notesEditor;
            auto* twice = swapped ? notesEditor : otherNotes;
            once->replaceAllText("needle once\n");
            twice->replaceAllText("needle needle twice\n");
            QVERIFY(replaceNotes());
            const bool changedOnce = once->text() == "pin once\n";
            QCOMPARE(once->text(), QByteArray(changedOnce ? "pin once\n" : "needle once\n"));
            QCOMPARE(twice->text(),
                     QByteArray(changedOnce ? "needle needle twice\n" : "pin pin twice\n"));
            QVERIFY2(dialogs.first().contains(changedOnce ? "Replace 1 " : "Replace 2 "),
                     qPrintable(dialogs.first()));
            QVERIFY(once->document().isModified() && twice->document().isModified());
            QCOMPARE(readNotes(), savedNotes);
        }
        QVERIFY(otherNotes->reloadFromDisk().ok);
        notesEditor->replaceAllText("needle in a tab\n");

        // Quick Open lists the machine's files and opens one in a tab.
        auto* spotlight = remote->findChild<QAction*>(QStringLiteral("spotlightAction"));
        QVERIFY(spotlight != nullptr);
        spotlight->trigger();
        QPointer<SpotlightDialog> quickOpen =
            remote->window()->findChild<SpotlightDialog*>("spotlightDialog");
        QVERIFY(quickOpen != nullptr);
        const auto offers = [&worktree](SpotlightDialog* dialog, const QString& name) {
            dialog->setQuery(QFileInfo(name).fileName());
            for (const auto& group : dialog->commandPalette()->groups())
                for (const auto& item : group.items)
                    if (item.id == "file:" + worktree + "/" + name)
                        return true;
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(offers(quickOpen, "found/c.log"), patience);
        QVERIFY(!offers(quickOpen, "ignored/no.txt"));
        // Its Atlases are the machine's too, though this path also exists here.
        auto* atlases = remote->findChild<AtlasIndex*>();
        QVERIFY(atlases != nullptr);
        QVERIFY(atlases->onMachine());
        QCOMPARE(atlases->workspaceRoot(), worktree);
        quickOpen->setQuery("c.log");
        screenshot(quickOpen, "ssh-machine-quick-open");
        emit quickOpen->entryActivated("file:" + worktree + "/found/c.log");
        QTRY_VERIFY_WITH_TIMEOUT(editorFor("c.log") != nullptr, patience);
        QCOMPARE(editorFor("c.log")->document().fileSystem(), machineFiles);
        if (quickOpen)
            quickOpen->close();

        // A new conversation in a new worktree, cut from a branch the machine lists.
        emit remoteBar->modeRequested(ActivityBar::Mode::AgentWorkspace);
        QCOMPARE(repositoryGit({"branch", "machine-base"}), 0);
        emit remoteBar->newConversationRequested(worktree, machineId);
        QPointer<AgentWorktreeDialog> form;
        QTRY_VERIFY_WITH_TIMEOUT(
            (form = remote->window()->findChild<AgentWorktreeDialog*>()) != nullptr, patience);
        form->findChild<QAbstractButton*>("createNewWorktreeRadio")->click();
        auto* bases = form->findChild<QComboBox*>("worktreeBaseBranch");
        QVERIFY(bases != nullptr);
        // The field opens once the machine has answered with its branches.
        QTRY_VERIFY_WITH_TIMEOUT(bases->isEnabled(), patience);
        QVERIFY(bases->findData("refs/heads/machine-base") >= 0);
        bases->setCurrentIndex(bases->findData("refs/heads/machine-base"));
        form->findChild<QLineEdit*>("worktreeBranchName")->setText("topic/ssh");
        auto* start = remote->window()->findChild<QAbstractButton*>("worktreeDialogConfirm");
        QVERIFY(start != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(start->isEnabled(), patience);
        start->click();
        const QString topic = worktree + "-topic-ssh";
        QTRY_COMPARE_WITH_TIMEOUT(agent->activePath(), topic, patience);
        QVERIFY(QFileInfo(topic + "/.git").isFile());
        QCOMPARE(QProcess::execute("git", {"-C", topic, "show-ref", "--verify", "--quiet",
                                           "refs/heads/topic/ssh"}),
                 0);

        // An existing conversation, named by its last prompt, moves to it from the picker.
        row = nullptr;
        const auto conversationRow = [&] {
            for (auto* candidate : remote->findChildren<faifo::SidebarRow*>())
                if (candidate->isVisibleTo(remote) &&
                    candidate->text() == QStringLiteral("match this image"))
                    row = candidate;
            return row != nullptr;
        };
        QTRY_VERIFY2_WITH_TIMEOUT(conversationRow(),
                                  qPrintable("Sidebar: " + sidebarTitles(*remote).join(" | ") +
                                             "\nStatus: " + messages.join(" | ")),
                                  patience);
        QTest::mouseClick(row, Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(agent->activePath(), worktree, patience);
        QPointer<faifo::Dialog> picker;
        QListWidget* choices = nullptr;
        const auto choose = [&](const QString& path) {
            for (int index = 0; choices != nullptr && index < choices->count(); ++index)
                if (choices->item(index)->data(Qt::UserRole).toString() == path) {
                    choices->setCurrentItem(choices->item(index));
                    return true;
                }
            return false;
        };
        emit agent->executionWorktreeRequested();
        QTRY_VERIFY_WITH_TIMEOUT((picker = remote->window()->findChild<faifo::Dialog*>(
                                      "executionWorktreeDialog")) != nullptr,
                                 patience);
        choices = picker->findChild<QListWidget*>("executionWorktreeList");
        auto* repositories = picker->findChild<QListWidget*>("executionRepositoryList");
        QVERIFY(choices != nullptr && repositories != nullptr);
        // The machine's repositories only: the folder open on This Mac is not offered.
        for (int index = 0; index < repositories->count(); ++index)
            QVERIFY(repositories->item(index)->data(Qt::UserRole).toString() != workspace_.path());
        QTRY_VERIFY_WITH_TIMEOUT(choose(topic), patience);
        auto* use = picker->findChild<QAbstractButton*>("useRepositoryButton");
        QTRY_VERIFY_WITH_TIMEOUT(use->isEnabled(), patience);
        use->click();
        QTRY_COMPARE_WITH_TIMEOUT(agent->executionPath(), topic, patience);
        screenshot(remote->window(), "ssh-machine-worktree");

        // Search follows the conversation there: the other worktree's results are gone.
        QCOMPARE(search->resultPaths(), QStringList{});
        QVERIFY(writeHere("../" + QFileInfo(topic).fileName() + "/moved.txt", "needle\n"));
        QVERIFY(lookFor({.query = "needle"}));
        QCOMPARE(search->resultPaths(), QStringList{topic + "/moved.txt"});

        // Another folder drops the results and an answer still on its way.
        emit search->searchRequested();
        QVERIFY(search->isSearching());

        // Add repository asks for a path on the machine; its daemon registers the checkout
        // and the window opens it. A folder that is not a checkout's root keeps the dialog.
        const QString second = fixture.path("second");
        QVERIFY(QDir().mkpath(second + "/sub"));
        QProcess git;
        git.setWorkingDirectory(second);
        git.start("git", {"init", "-q"});
        QVERIFY(git.waitForFinished(10'000) && git.exitCode() == 0);
        emit remoteBar->sections()->addRepositoryRequested(machineId);
        QPointer<faifo::Dialog> dialog =
            remote->window()->findChild<faifo::Dialog*>("machineRepositoryDialog");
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
        QVERIFY(!search->isSearching());
        QCOMPARE(search->resultPaths(), QStringList{});

        // Removing it changes the machine's list only. This Mac keeps its own entries for the same
        // path, and every file stays; adding it again restores it.
        const QString secondRepository = QFileInfo(second).canonicalFilePath();
        QSettings settings;
        const auto savedKeys = settings.allKeys();
        settings.setValue("sidebar/pinnedRepositories", QStringList{secondRepository});
        QHash<QString, QVariant> saved;
        for (const auto& key : settings.allKeys())
            if (key.startsWith("sidebar/"))
                saved.insert(key, settings.value(key));
        const auto restorePins = qScopeGuard([&savedKeys] {
            if (!savedKeys.contains("sidebar/pinnedRepositories"))
                QSettings().remove("sidebar/pinnedRepositories");
        });
        auto* repositoryList = faifocode::testing::sidebarListOf(*remote);
        QVERIFY(repositoryList != nullptr);
        QPointer<QMenu> menu; // The window owns it and can close first.
        QAction* removeAction = nullptr;
        const auto removable = [&](const QString& repository) {
            delete menu.data();
            menu = repositoryList->createRepositoryMenu(repository, remote);
            removeAction =
                menu ? menu->findChild<QAction*>("productRepositoryRemoveAction") : nullptr;
            return removeAction != nullptr;
        };
        const auto offered = [&] { return removable(secondRepository); };
        QTRY_VERIFY_WITH_TIMEOUT(offered(), patience);
        QVERIFY(menu->findChild<QAction*>("productRepositoryPinAction") == nullptr);
        removeAction->trigger();
        QPointer<faifo::Dialog> removal;
        QTRY_VERIFY_WITH_TIMEOUT((removal = remote->window()->findChild<faifo::Dialog*>(
                                      "repositoryRemovalDialog")) != nullptr &&
                                     removal->isOpen(),
                                 patience);
        const auto details = removal->findChild<QLabel*>("repositoryRemovalDetails")->text();
        QVERIFY2(details.contains("No file is deleted on"), qPrintable(details));
        removal->findChild<QAbstractButton*>("repositoryRemovalConfirm")->click();
        QTRY_VERIFY_WITH_TIMEOUT(!offered(), patience);
        QTRY_VERIFY_WITH_TIMEOUT(agent->activePath() != secondRepository, patience);
        QVERIFY(QFileInfo(second + "/.git").isDir());
        QVERIFY(QFileInfo(second + "/sub").isDir());
        QSettings after;
        for (auto it = saved.cbegin(); it != saved.cend(); ++it)
            QCOMPARE(after.value(it.key()), it.value());

        const auto addRepository = [&](const QString& repository) {
            const auto closed = [&] {
                return remote->window()->findChild<faifo::Dialog*>("machineRepositoryDialog") ==
                       nullptr;
            };
            if (!QTest::qWaitFor(closed, patience))
                return false;
            emit remoteBar->sections()->addRepositoryRequested(machineId);
            dialog = remote->window()->findChild<faifo::Dialog*>("machineRepositoryDialog");
            if (dialog == nullptr)
                return false;
            dialog->findChild<faifo::TextField*>("machineRepositoryPath")->setText(repository);
            dialog->findChild<QAbstractButton*>("machineRepositoryAdd")->click();
            return QTest::qWaitFor([&] { return dialog == nullptr && removable(repository); },
                                   patience);
        };
        const auto addSecond = [&] { return addRepository(secondRepository); };
        QVERIFY(addSecond());

        // Removing the last repository leaves no folder open, so its results and its files in
        // Quick Open go too.
        const auto removeFromList = [&](const QString& repository) {
            const auto asked = [&] {
                removal = remote->window()->findChild<faifo::Dialog*>("repositoryRemovalDialog");
                return removal != nullptr && removal->isOpen();
            };
            const auto gone = [&] {
                return remote->window()->findChild<faifo::Dialog*>("repositoryRemovalDialog") ==
                       nullptr;
            };
            if (!QTest::qWaitFor(gone, patience) || !removable(repository))
                return false;
            removeAction->trigger();
            if (!QTest::qWaitFor(asked, patience))
                return false;
            removal->findChild<QAbstractButton*>("repositoryRemovalConfirm")->click();
            return QTest::qWaitFor([&] { return !removable(repository); }, patience);
        };
        QVERIFY(writeHere("../second/listed.txt", "needle\n"));

        // The conversation of this repository works in a worktree of the other one, and another
        // connection removes that one from the machine's list: Files, Source Control, Search and
        // an open Quick Open come back to the window's own repository.
        const auto removeElsewhere = [&](const QString& repository) {
            auto* client = remote->windowMachine().daemon.data();
            QJsonObject request{{"path", repository}, {"keep_worktrees", true}};
            QString failure;
            bool answered = false;
            const auto call = [&](const QString& type) {
                answered = false;
                client->call(type, request, {}, -1,
                             [&](const QJsonObject& result, const QString& error) {
                                 request.insert("plan", result.value("plan"));
                                 failure = error;
                                 answered = true;
                             });
                return QTest::qWaitFor([&] { return answered; }, patience) && failure.isEmpty();
            };
            return call("workspace.repository.preview") && call("workspace.repository.remove") &&
                   QTest::qWaitFor([&] { return !removable(repository); }, patience);
        };
        const auto openQuickOpen = [&] {
            delete quickOpen.data();
            spotlight->trigger();
            quickOpen = remote->window()->findChild<SpotlightDialog*>("spotlightDialog");
            return quickOpen != nullptr;
        };
        const auto quickOpenShows = [&](const QString& file) {
            if (quickOpen == nullptr || !quickOpen->isVisible())
                return false;
            const auto groups = quickOpen->commandPalette()->groups();
            for (const auto& group : groups)
                for (const auto& item : group.items)
                    if (item.id == "file:" + file)
                        return true;
            return false;
        };
        auto* manager = remote->findChild<AgentSessionManager*>();
        QVERIFY(manager != nullptr);
        const auto conversationWorksIn = [&](const QString& folder) {
            const QString active = agent->activePath();
            emit manager->executionContextChanged(active, manager->activeConversationId(active),
                                                  "topic/ssh", folder, 1'000);
        };
        const auto shownFolder = [&] { return QFileInfo(files->rootPath()).canonicalFilePath(); };
        // The folders the Explorer asks the machine to watch, and those it reports changes of.
        // A hidden Explorer changes folder when it is shown again.
        emit remoteBar->modeRequested(ActivityBar::Mode::Explorer);
        QTRY_VERIFY_WITH_TIMEOUT(files->isVisible(), patience);
        QSignalSpy watched(machineFiles, SIGNAL(directoriesShown(QStringList)));
        QVERIFY(watched.isValid());
        const auto watchedFolders = [&watched] {
            return watched.isEmpty() ? QStringList{"none reported"}
                                     : watched.last().first().toStringList();
        };
        QSignalSpy notices(remote->windowMachine().daemon.data(),
                           &remote::DaemonClient::noticeReceived);
        const auto reported = [&notices](const QString& folder) {
            for (const auto& notice : notices)
                if (notice.at(0).toString() == "fs.changed" &&
                    notice.at(1).toJsonObject().value("directories").toArray().contains(folder))
                    return true;
            return false;
        };
        conversationWorksIn(topic);
        QCOMPARE(shownFolder(), topic);
        QTRY_VERIFY_WITH_TIMEOUT(watchedFolders().contains(topic), patience);
        QVERIFY(lookFor({.query = "needle"}));
        QCOMPARE(search->resultPaths(), QStringList{topic + "/moved.txt"});
        QVERIFY(openQuickOpen());
        quickOpen->setQuery("moved");
        QTRY_VERIFY_WITH_TIMEOUT(quickOpenShows(topic + "/moved.txt"), patience);
        QVERIFY(removeElsewhere(worktree));
        QTRY_COMPARE_WITH_TIMEOUT(shownFolder(), secondRepository, patience);
        QCOMPARE(search->resultPaths(), QStringList{});
        QVERIFY(quickOpen != nullptr && !quickOpenShows(topic + "/moved.txt"));
        quickOpen->setQuery("listed");
        QTRY_VERIFY_WITH_TIMEOUT(quickOpenShows(secondRepository + "/listed.txt"), patience);
        delete quickOpen.data();
        QTRY_COMPARE_WITH_TIMEOUT(
            QFileInfo(gitService->snapshot().repositoryRoot).canonicalFilePath(), secondRepository,
            patience);
        QTRY_COMPARE_WITH_TIMEOUT(watchedFolders(), QStringList{secondRepository}, patience);
        // Once the machine reports this folder, a write in both is reported for this one only.
        notices.clear();
        QVERIFY(writeHere("../second/watched.txt", "x\n"));
        QTRY_VERIFY_WITH_TIMEOUT(reported(secondRepository), patience);
        QTest::qWait(500);
        notices.clear();
        QVERIFY(writeHere("../" + QFileInfo(topic).fileName() + "/unwatched.txt", "x\n"));
        QVERIFY(writeHere("../second/watched-too.txt", "x\n"));
        QTRY_VERIFY_WITH_TIMEOUT(reported(secondRepository), patience);
        QVERIFY(!reported(topic));
        QVERIFY(QFile::remove(second + "/watched-too.txt"));
        QVERIFY(QFile::remove(topic + "/unwatched.txt"));
        QVERIFY(QFile::remove(second + "/watched.txt"));
        // The conversation repeats its folder with every change of its settings.
        conversationWorksIn(topic);
        QCOMPARE(shownFolder(), secondRepository);
        QVERIFY(lookFor({.query = "needle"}));
        QCOMPARE(search->resultPaths(), QStringList{secondRepository + "/listed.txt"});

        // Back in the list, its worktrees can be shown again.
        QVERIFY(addRepository(worktree));
        QVERIFY(addSecond());
        QTRY_COMPARE_WITH_TIMEOUT(shownFolder(), secondRepository, patience);
        conversationWorksIn(topic);
        QCOMPARE(shownFolder(), topic);
        conversationWorksIn(secondRepository);
        QCOMPARE(shownFolder(), secondRepository);

        QVERIFY(lookFor({.query = "needle"}));
        QCOMPARE(search->resultPaths().size(), 1);
        QVERIFY(removeFromList(worktree));
        QCOMPARE(search->resultPaths().size(), 1);
        QVERIFY(openQuickOpen());
        quickOpen->setQuery("listed");
        QTRY_VERIFY_WITH_TIMEOUT(quickOpenShows(secondRepository + "/listed.txt"), patience);
        QVERIFY(removeElsewhere(secondRepository));
        QTRY_COMPARE_WITH_TIMEOUT(search->resultPaths(), QStringList{}, patience);
        QVERIFY(quickOpen != nullptr && !quickOpenShows(secondRepository + "/listed.txt"));
        delete quickOpen.data();
        // The Explorer shows no folder either, and nothing asks for the old one's changes.
        QCOMPARE(files->rootPath(), QString());
        QCOMPARE(tree->model()->rowCount(), 0);
        QCOMPARE(watchedFolders(), QStringList{});
        QCOMPARE(remote->findChild<AtlasIndex*>()->workspaceRoot(), QString());
        QVERIFY(QFile::remove(second + "/listed.txt"));
        QVERIFY(addSecond());
        QCOMPARE(remote->findChild<AtlasIndex*>()->workspaceRoot(), secondRepository);
        QTRY_COMPARE_WITH_TIMEOUT(watchedFolders(), QStringList{secondRepository}, patience);
        emit remoteBar->modeRequested(ActivityBar::Mode::AgentWorkspace);

        QVERIFY(addRepository(worktree));
        // #637: a folder of This Mac may give two of the machine's worktrees one place here. The
        // window still tells them apart, and a turn in one adds nothing to the other. This
        // machine shares the disk, so the alias is made once its daemon has read both.
        const QString secondPath = QFileInfo(second).canonicalFilePath();
        const auto startTurn = [&](const QString& path, const QString& prompt) {
            const auto started = std::make_shared<Started>();
            backend->startTurn(
                {}, -1, {{"worktree_path", path}, {"prompt", prompt}},
                [started](const QJsonObject&, const QString& error) { *started = {true, error}; });
            return QTest::qWaitFor([started] { return started->done; }, patience) &&
                   started->error.isEmpty();
        };
        const auto openRow = [&](const QString& title) {
            return QTest::qWaitFor(
                [&] {
                    for (auto* candidate : remote->findChildren<faifo::SidebarRow*>()) {
                        if (!candidate->isVisibleTo(remote) || candidate->text() != title)
                            continue;
                        QTest::mouseClick(candidate, Qt::LeftButton);
                        return true;
                    }
                    return false;
                },
                patience);
        };
        const auto shows = [&](const QString& text) {
            const auto* model = agent->messageModel();
            for (int index = 0; index < model->sourceCount(); ++index)
                if (model->source(index).value("body").toString().contains(text))
                    return true;
            return false;
        };
        QVERIFY(startTurn(secondPath, QStringLiteral("in the second")));
        QVERIFY(openRow(QStringLiteral("in the second")));
        QTRY_COMPARE_WITH_TIMEOUT(agent->activePath(), secondPath, patience);
        QTRY_VERIFY_WITH_TIMEOUT(shows("in the second"), patience);
        QVERIFY(QDir().rename(secondPath, secondPath + "-moved"));
        QVERIFY(QFile::link(worktree, secondPath));
        QCOMPARE(QFileInfo(secondPath).canonicalFilePath(), worktree);

        // What the session layer reports for the first worktree stays out of the second's view.
        auto* sessions = remote->findChild<AgentSessionManager*>();
        QVERIFY(sessions != nullptr);
        const int rowsBefore = agent->messageModel()->sourceCount();
        const QVariantMap foreign{
            {"kind", "assistant"}, {"body", "for the first"}, {"messageKey", "foreign"}};
        emit sessions->messageAppended(worktree, rowsBefore, foreign);
        QTest::qWait(100);
        QVERIFY(!shows("for the first"));
        emit sessions->messagesReset(worktree, {foreign});
        QTest::qWait(100);
        QVERIFY(!shows("for the first") && shows("in the second"));

        QVERIFY(startTurn(worktree, QStringLiteral("in the first")));
        QTRY_VERIFY_WITH_TIMEOUT(sidebarTitles(*remote).contains(QStringLiteral("in the first")),
                                 patience);
        QTest::qWait(500);
        QCOMPARE(agent->activePath(), secondPath);
        QVERIFY(shows("in the second") && !shows("in the first"));
        // Git there fails when the conversation opens and works again later, with no notice of
        // either: the worktree is asked for again.
        QVERIFY(QDir(worktree).rename(".git", ".git-away"));
        QVERIFY(openRow(QStringLiteral("in the first")));
        QTRY_COMPARE_WITH_TIMEOUT(agent->activePath(), worktree, patience);
        QTRY_VERIFY_WITH_TIMEOUT(shows("in the first"), patience);
        QVERIFY(!shows("in the second"));
        QTRY_VERIFY2_WITH_TIMEOUT(
            transcriptImage("shot.png").value("reason").toString().contains("which worktree"),
            qPrintable(transcriptImage("shot.png").value("reason").toString()), patience);
        QVERIFY(QDir(worktree).rename(".git-away", ".git"));

        // The agent moved and the machine cannot say where to: a path of the old worktree would now
        // be read in the new one, so nothing is shown. The event is made here, with a revision
        // the daemon has not reached; this conversation is not used again.
        QTRY_VERIFY2_WITH_TIMEOUT(
            !transcriptImage("shot.png").value("source").toUrl().isEmpty(),
            qPrintable(transcriptImage("shot.png").value("reason").toString()), patience);
        QString movedId;
        for (const auto& value : restored->conversations(worktree))
            if (const auto entry = value.toMap();
                entry.value("id") == restored->activeConversationId(worktree))
                movedId = entry.value("sessionId").toString();
        QVERIFY(!movedId.isEmpty());
        QVERIFY(QDir(worktree).rename(".git", ".git-away"));
        emit client->eventReceived(
            {{"session_id", movedId},
             {"cursor", 1'000'000},
             {"payload", QJsonObject{{"event_type", "conversation.context_changed"},
                                     {"data", QJsonObject{{"context_revision", 2}}}}}});
        QTRY_VERIFY2_WITH_TIMEOUT(
            transcriptImage("shot.png").value("reason").toString().contains("which worktree"),
            qPrintable(transcriptImage("shot.png").value("reason").toString()), patience);
        QVERIFY(transcriptImage("shot.png").value("source").toUrl().isEmpty());
        QVERIFY(QDir(worktree).rename(".git-away", ".git"));

        QVERIFY(openRow(QStringLiteral("in the second")));
        QTRY_COMPARE_WITH_TIMEOUT(agent->activePath(), secondPath, patience);
        QTRY_VERIFY_WITH_TIMEOUT(shows("in the second"), patience);
        QVERIFY(!shows("in the first"));

        // The folder is itself again: a worktree replaced by a link is not searched.
        QVERIFY(QFile::remove(secondPath));
        QVERIFY(QDir().rename(secondPath + "-moved", secondPath));

        // This Mac comes to the front, and the machine comes back with the same workbench.
        QVERIFY(windows.showThisMac() == mac.data());
        QCOMPARE(faifocode::testing::shellOf(*mac)->front(), mac.data());
        QVERIFY(windows.openMachine(machineId));
        QCOMPARE(windows.machineWindow(machineId), remote.data());
        QCOMPARE(faifocode::testing::shellOf(*mac)->front(), remote.data());

        // The machine goes away after its last page, while a tab is still searched here: the
        // search ends as incomplete, and nothing the tab still holds is listed.
        QFile slowFile(second + "/slow.txt");
        QVERIFY(slowFile.open(QIODevice::WriteOnly) && slowFile.write("needle\n") > 0);
        slowFile.close();
        QVERIFY(lookFor({.query = "needle"}));
        QCOMPARE(search->resultPaths().size(), 1);
        emit search->matchActivated(search->resultPaths().first(), 1, 0, 6);
        QTRY_VERIFY_WITH_TIMEOUT(editorFor("slow.txt") != nullptr, patience);
        editorFor("slow.txt")
            ->replaceAllText("needle\n" + (QByteArray(64, 'a') + "b\n").repeated(100'000));
        search->setOptions({.query = "needle|(?:a+)+$", .regex = true});
        emit search->searchRequested();
        const auto machineAnswers = remote->findChildren<MachineSearch*>();
        QCOMPARE(machineAnswers.size(), 2);
        QTRY_VERIFY_WITH_TIMEOUT(std::none_of(machineAnswers.cbegin(), machineAnswers.cend(),
                                              [](const auto* one) { return one->isRunning(); }),
                                 patience);
        QVERIFY2(search->isSearching(), "The expression is not slow enough to test with.");
        daemon.stop();
        QTRY_VERIFY_WITH_TIMEOUT(!search->isSearching(), patience);
        const auto saysNotConnected = [&] {
            const auto labels = search->findChildren<QLabel*>();
            return std::any_of(labels.cbegin(), labels.cend(), [&remote](const QLabel* label) {
                return label->text() == remote->windowMachine().name + " is not connected.";
            });
        };
        QVERIFY(saysNotConnected());
        QVERIFY(search->resultsTruncated());
        QVERIFY(!replaceAll->isEnabled());
        QVERIFY(QThreadPool::globalInstance()->waitForDone(patience));
        QTest::qWait(200);
        QCOMPARE(search->resultPaths(), QStringList{});
        QVERIFY(saysNotConnected());
        QVERIFY(!replaceAll->isEnabled());

        // Without its daemon a search says so instead of reading This Mac's disk.
        const auto refused = [&] { return lookFor({.query = "needle"}) && saysNotConnected(); };
        QTRY_VERIFY_WITH_TIMEOUT(refused(), patience);
        QCOMPARE(search->resultPaths(), QStringList{});

        // Connections forgets the machine: its workbench goes before the backend does, and
        // asks about the tabs left unsaved above.
        // Cancel keeps the machine, its connection and its workbench.
        int cancelled = 0;
        QTimer cancels;
        connect(&cancels, &QTimer::timeout, this, [&cancelled] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            auto* cancel = box != nullptr ? box->button(QMessageBox::Cancel) : nullptr;
            if (cancel == nullptr)
                return;
            ++cancelled;
            cancel->click();
        });
        cancels.start(50);
        model.requestRemove(machineId);
        QTRY_COMPARE_WITH_TIMEOUT(cancelled, 1, patience);
        cancels.stop();
        QVERIFY(remote != nullptr);
        QVERIFY(ssh.backend(machineId) != nullptr);

        int discarded = 0;
        QTimer discards;
        connect(&discards, &QTimer::timeout, this, [&discarded] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            auto* discard = box != nullptr ? box->button(QMessageBox::Discard) : nullptr;
            if (discard == nullptr)
                return;
            ++discarded;
            discard->click();
        });
        discards.start(50);
        model.requestRemove(machineId);
        QTRY_VERIFY_WITH_TIMEOUT(remote == nullptr, patience);
        discards.stop();
        QCOMPARE(discarded, 3);
        QVERIFY(mac != nullptr);
        delete mac->window();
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
        std::unique_ptr<MachineWindows> registry;
        registry = std::make_unique<MachineWindows>(machines, [&] {
            return faifocode::testing::makeShell(theme, machines, *registry, {1280, 900});
        });
        MachineWindows& windows = *registry;
        const QPointer<MainWindow> mac = windows.showThisMac();
        QVERIFY(mac != nullptr);
        const auto closeWindows = qScopeGuard([&mac] { delete mac->window(); });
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
        auto* teams = remote->findChild<TeamDirectory*>();
        auto* list = faifocode::testing::sidebarListOf(*remote);
        QVERIFY(teams != nullptr && list != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(teams->isAvailable(), patience);
        QTRY_VERIFY_WITH_TIMEOUT(sidebarTitles(*remote).contains(QStringLiteral("continue")),
                                 patience);

        // New team, from the repository's menu.
        emit list->newTeamRequested(repository, "local");
        // A closed card can outlive its closing, as agentDialogOpen() knows.
        const auto teamDialog = [&remote]() -> faifo::Dialog* {
            for (auto* card : remote->window()->findChildren<faifo::Dialog*>("newTeamDialog"))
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
            for (auto* card : remote->window()->findChildren<faifo::Dialog*>("teamAgentDialog"))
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
        auto* reviewers = form->findChild<faifo::Select*>("teamReviewerCount");
        auto* permissions = form->findChild<faifo::Select*>("teamPermissions");
        QVERIFY(reviewers != nullptr && permissions != nullptr);
        reviewers->setCurrentIndex(0);
        permissions->setCurrentIndex(permissions->findData(QStringLiteral("full")));
        screenshot(remote->window(), "ssh-machine-new-team");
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
        emit list->teamRequested(teamId, "local");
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
        emit list->teamRequested(teamId, "local");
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
        screenshot(remote->window(), "ssh-machine-team-page");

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
        emit list->newTeamRequested(repository, "local");
        QVERIFY(teamDialog() == nullptr);
        screenshot(remote->window(), "ssh-machine-team-offline");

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
        screenshot(remote->window(), "ssh-machine-team-answered");
        QVERIFY(mac->findChild<TeamDirectory*>()->teams().isEmpty());

        auto* manager = remote->findChild<AgentSessionManager*>();
        auto* bar = faifocode::testing::shellOf(*remote)->sidebar();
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
        emit bar->conversationRequested(worktree, linked().value("id").toString(),
                                        remote->windowMachine().id);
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
            emit bar->repositoryActivationRequested(repository, remote->windowMachine().id);
            afterActivation = agent->activePath();
            offered = inMenu([&] {
                emit bar->conversationContextMenuRequested(path, loose->value("id").toString(),
                                                           remote->windowMachine().id);
            });
        }
        QCOMPARE(afterActivation, worktree);
        QVERIFY2(offered.contains(QStringLiteral("joinTeamAction")), qPrintable(offered.join(' ')));

        // Its worktree is on this disk too: it is never recorded for removal here, and Delete
        // offers none.
        manager->claimConversationWorktree(worktree, linked().value("id").toString(), worktree);
        QCOMPARE(manager->conversationOwnedWorktreePaths(worktree, linked().value("id").toString()),
                 QStringList{});
        inMenu(
            [&] {
                emit bar->conversationContextMenuRequested(
                    worktree, linked().value("id").toString(), remote->windowMachine().id);
            },
            QStringLiteral("deleteConversationAction"));
        auto* deletion =
            remote->window()->findChild<faifo::Dialog*>("conversationDeleteDialogCard");
        QVERIFY(deletion != nullptr);
        QVERIFY(deletion->findChild<QLabel*>("linkedWorktreePaths") == nullptr);
        deletion->reject();

        // A new conversation asks where, on the worktree on screen as in a This Mac window, and
        // the machine says which worktrees the repository has.
        emit bar->newConversationRequested(repository, remote->windowMachine().id);
        QPointer<AgentWorktreeDialog> place;
        QTRY_VERIFY_WITH_TIMEOUT(
            (place = remote->window()->findChild<AgentWorktreeDialog*>()) != nullptr, patience);
        QTRY_COMPARE_WITH_TIMEOUT(place->selectedWorktreePath(), worktree, patience);
        auto* start = remote->window()->findChild<QAbstractButton*>("worktreeDialogConfirm");
        QVERIFY(start != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(start->isEnabled(), patience);
        start->click();
        QTRY_VERIFY_WITH_TIMEOUT(place == nullptr, patience);
        QCOMPARE(agent->activePath(), worktree);

        // Delete was opened while connected and confirmed while away: nothing is deleted, then or
        // once the machine is back.
        const auto daemonSessions = [&] {
            return countIn(ask(backend()->daemonClient(), QStringLiteral("session.list")),
                           QStringLiteral("sessions"));
        };
        const auto bulkDialog = [&remote]() -> faifo::Dialog* {
            for (auto* card :
                 remote->window()->findChildren<faifo::Dialog*>("sidebarBulkActionDialog"))
                if (card->isOpen())
                    return card;
            return nullptr;
        };
        const qsizetype before = daemonSessions();
        QVERIFY(before >= 3);
        (void)inMenu([&] { emit list->selectionContextMenuRequested({*loose}, {teamId}, "local"); },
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
        QAbstractButton* approve = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((approve = view->findChild<QAbstractButton*>("machineApprove")) !=
                                         nullptr &&
                                     approve->isVisibleTo(view) && approve->isEnabled(),
                                 patience);
        approve->click();
        QTRY_VERIFY_WITH_TIMEOUT(approved, patience);
        QTRY_VERIFY_WITH_TIMEOUT(
            view->findChild<QAbstractButton*>("machineApprove") == nullptr ||
                !view->findChild<QAbstractButton*>("machineApprove")->isVisibleTo(view),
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
