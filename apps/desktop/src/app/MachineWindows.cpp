#include "app/MachineWindows.h"

#include "DaemonClient.h"
#include "ThisMachine.h"
#include "agent/AgentStorageScope.h"
#include "app/DesktopWindow.h"
#include "app/MainWindow.h"
#include "app/RelayMachines.h"
#include "app/RepositoryRouter.h"
#include "remote/LinuxMachines.h"
#include "ssh/SshMachineBackend.h"
#include "workspace/ActivityBar.h"

#include <QApplication>
#include <QEvent>
#include <QFileInfo>
#include <QSet>
#include <QTimer>

#include <algorithm>

namespace faifocode {
namespace {

using remote::MachineBackend;

const auto kThisComputer = QStringLiteral("local");
constexpr int kBusyRetryMilliseconds = 100;

// The pointer is down, or something the user is answering is up: the sidebar stays as it is.
bool userIsPressing() {
    return QApplication::mouseButtons() != Qt::NoButton ||
           QApplication::activePopupWidget() != nullptr ||
           QApplication::activeModalWidget() != nullptr;
}

bool connected(const remote::ssh::SshMachineBackend& backend) {
    return backend.connectionState() == MachineBackend::ConnectionState::Connected &&
           backend.daemonClient() != nullptr && !backend.machineId().isEmpty();
}

SidebarSection::State stateOf(const remote::ssh::SshMachineBackend& backend) {
    switch (backend.connectionState()) {
    case MachineBackend::ConnectionState::Connected:
        return SidebarSection::State::Connected;
    case MachineBackend::ConnectionState::Connecting:
        return SidebarSection::State::Connecting;
    case MachineBackend::ConnectionState::Reconnecting:
        return SidebarSection::State::Reconnecting;
    default:
        break;
    }
    // A daemon too old to name itself: the host needs a newer engine.
    return backend.identityChanged() && backend.presentedMachineId().isEmpty()
               ? SidebarSection::State::Update
               : SidebarSection::State::Offline;
}

void bringForward(QWidget& window) {
    if (window.isMinimized())
        window.showNormal();
    window.show();
    window.raise();
    window.activateWindow();
}

} // namespace

MachineWindows::MachineWindows(LinuxMachines& machines, Factory create, QObject* parent)
    : QObject(parent), machines_(machines), relay_(new RelayMachines(machines, this)),
      create_(std::move(create)) {
    connect(relay_, &RelayMachines::changed, this, [this] { publishRelayRows(); });
    timer_.setSingleShot(true);
    connect(&timer_, &QTimer::timeout, this, &MachineWindows::run);
    connect(&machines_, &LinuxMachines::machinesChanged, this, &MachineWindows::schedule);
    machines_.setRemovalGuard(
        [this](const QString& machineId) { return settleRemoval(machineId); });
}

void MachineWindows::adopt(DesktopWindow* window) {
    if (window == nullptr || windows_.contains(window))
        return;
    windows_.append(window);
    window->installEventFilter(this);
    connect(window, &DesktopWindow::closing, this, [this, window] { release(window); });
    connect(window, &QObject::destroyed, this, [this] { schedule(); });
    for (MainWindow* workbench : window->workbenches())
        route(workbench);

    connect(window, &DesktopWindow::frontChanged, this,
            [this, window] { publishRelayRows(*window); });

    auto* sections = window->sidebar()->sections();
    connect(sections, &SidebarSections::connectRequested, this,
            [this](const QString& id) { machines_.model()->requestConnect(id); });
    connect(sections, &SidebarSections::disconnectRequested, this,
            [this](const QString& id) { machines_.model()->requestDisconnect(id); });
    connect(sections, &SidebarSections::showWindowRequested, this,
            [this](const QString& id) { openMachine(id); });
    // As Manage FaifoEngine in Connections, over this computer's workbench.
    connect(sections, &SidebarSections::updateRequested, this,
            [this, window = QPointer<DesktopWindow>(window)](const QString& id) {
                const auto* row = machines_.model()->machine(id);
                auto* workbench = window ? window->workbench(kThisComputer) : nullptr;
                if (row == nullptr || workbench == nullptr)
                    return;
                const QString target = row->sshTarget;
                window->showWorkbench(workbench);
                workbench->showConnections();
                machines_.model()->promptDaemonManagement(target);
            });
    follow();
    schedule();
}

void MachineWindows::route(MainWindow* workbench) {
    workbench->setRelayCatalogs([this](const QString& id) { return relay_->catalog(id); });
    connect(workbench, &MainWindow::relayViewChanged, this, [this] { publishRelayRows(); });
    workbench->setMachineRouter(
        [this, from = QPointer<MainWindow>(workbench)](const QString& id) -> MainWindow* {
            if (id != kThisComputer)
                return openMachine(id) ? machineWindow(id) : nullptr;
            auto* window = from ? qobject_cast<DesktopWindow*>(from->window()) : nullptr;
            auto* local = window ? window->workbench(kThisComputer) : nullptr;
            if (local != nullptr)
                window->showWorkbench(local);
            return local;
        });
}

bool MachineWindows::openMachine(const QString& machineId) {
    follow();
    Machine* machine = find(machineId);
    if (machine == nullptr || viaRelay(machineId))
        return false;
    if (machine->workbench == nullptr) {
        const auto open = windows();
        if (open.isEmpty() || !connected(*machine->backend))
            return false;
        build(*machine, *open.constFirst());
        publish();
    }
    DesktopWindow* window = machine->holder;
    MainWindow* workbench = machine->workbench;
    bringForward(*window);
    window->showWorkbench(workbench);
    return true;
}

MainWindow* MachineWindows::machineWindow(const QString& machineId) const {
    for (const Machine& machine : list_)
        if (machine.id == machineId)
            return machine.workbench;
    return nullptr;
}

MainWindow* MachineWindows::showThisMac(const QString& machineId) {
    auto open = windows();
    DesktopWindow* window = open.isEmpty() ? nullptr : open.constFirst();
    if (window == nullptr) {
        window = create_();
        if (window == nullptr)
            return nullptr;
        adopt(window);
    }
    bringForward(*window);
    auto* workbench = window->workbench(kThisComputer);
    window->showWorkbench(workbench);
    if (workbench != nullptr && machineId != kThisComputer)
        workbench->selectMachine(machineId);
    return workbench;
}

bool MachineWindows::raiseFolder(const QString& path) {
    const QString folder = RepositoryRouter::canonicalPath(path);
    for (DesktopWindow* window : windows()) {
        auto* workbench = window->workbench(kThisComputer);
        if (workbench == nullptr || workbench->workspaceRoot().isEmpty() ||
            RepositoryRouter::canonicalPath(workbench->workspaceRoot()) != folder)
            continue;
        bringForward(*window);
        window->showWorkbench(workbench);
        return true;
    }
    return false;
}

void MachineWindows::follow(RepositoryRouter& repositories) {
    connect(&repositories, &RepositoryRouter::windowRaised, this, [](QWidget* window) {
        if (auto* workbench = qobject_cast<MainWindow*>(window))
            workbench->bringToFront();
    });
}

void MachineWindows::openLaunched(const QStringList& paths, RepositoryRouter& repositories) {
    if (paths.isEmpty())
        raiseLastUsed();
    for (const QString& path : paths) {
        if (QFileInfo(path).isDir()) {
            if (!raiseFolder(path))
                repositories.openFolder(path);
        } else if (auto* target = showThisMac()) {
            target->openFile(path);
        }
    }
}

void MachineWindows::raiseLastUsed() {
    const auto open = windows();
    if (open.isEmpty() || !open.constFirst()->isVisible()) {
        showThisMac();
        return;
    }
    bringForward(*open.constFirst());
}

bool MachineWindows::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::WindowActivate) {
        if (auto* window = qobject_cast<DesktopWindow*>(watched)) {
            windows_.removeAll(window);
            windows_.prepend(window);
        }
    }
    return QObject::eventFilter(watched, event);
}

QList<DesktopWindow*> MachineWindows::windows() const {
    QList<DesktopWindow*> open;
    for (const auto& window : windows_)
        if (window != nullptr)
            open.append(window);
    return open;
}

MachineWindows::Machine* MachineWindows::find(const QString& machineId) {
    for (Machine& machine : list_)
        if (machine.id == machineId && machine.backend != nullptr)
            return &machine;
    return nullptr;
}

bool MachineWindows::viaRelay(const QString& machineId) const {
    return relay_->catalog(machineId) != nullptr;
}

void MachineWindows::publishRelayRows(DesktopWindow& window) {
    auto* local = window.workbench(kThisComputer);
    if (local == nullptr)
        return;
    // What the workbench behind shows is not what is open in the window: no row is marked.
    const bool front = window.front() == local;
    for (const auto& machine : relay_->machines())
        if (const auto rows =
                relay_->rows(machine.id, front ? local->openRelaySession(machine.id) : QString{}))
            window.sidebar()->sections()->setRepositories(machine.id, *rows);
}

void MachineWindows::publishRelayRows() {
    for (DesktopWindow* window : windows())
        publishRelayRows(*window);
}

void MachineWindows::schedule() {
    if (!timer_.isActive())
        timer_.start(0);
}

void MachineWindows::run() {
    if (userIsPressing()) {
        timer_.start(kBusyRetryMilliseconds);
        return;
    }
    follow();
    const auto open = windows();
    if (open.isEmpty())
        return;
    for (Machine& machine : list_) {
        if (machine.workbench != nullptr || machine.backend == nullptr ||
            !connected(*machine.backend))
            continue;
        build(machine, *open.constFirst());
        publish();
        // One at a time: the next one after the events this one queued.
        schedule();
        return;
    }
}

void MachineWindows::follow() {
    const auto renamed = relay_->follow();
    for (auto it = renamed.cbegin(); it != renamed.cend(); ++it)
        for (DesktopWindow* window : windows())
            window->sidebar()->sections()->changeMachineId(it.key(), it.value());
    QList<Machine> next;
    for (const LinuxMachine& row : machines_.model()->machines()) {
        auto* backend = machines_.sshBackend(row.id);
        if (backend == nullptr)
            continue;
        const auto known = std::find_if(list_.begin(), list_.end(), [backend](const Machine& each) {
            return each.backend == backend;
        });
        Machine machine = known != list_.end() ? *known : Machine{.backend = backend};
        const QString name = row.name.isEmpty() ? row.id : row.name;
        if (!machine.id.isEmpty() && machine.id != row.id) {
            // The host key was verified: the same machine, section and workbench.
            for (DesktopWindow* window : windows())
                window->sidebar()->sections()->changeMachineId(machine.id, row.id);
        }
        machine.id = row.id;
        machine.storageKey = backend->targetKey();
        machine.name = name;
        if (machine.workbench != nullptr)
            machine.workbench->machineChanged(machine.id, machine.name);
        if (connected(*backend))
            machine.since = {};
        else if (!machine.since.isValid())
            machine.since = QDateTime::currentDateTime();
        next.append(machine);
    }
    std::sort(next.begin(), next.end(), [](const Machine& left, const Machine& right) {
        return left.name.localeAwareCompare(right.name) < 0;
    });
    // Removed in Connections: its workbench goes before its backend is deleted.
    const QList<Machine> before = list_;
    list_ = next;
    for (const Machine& gone : before) {
        if (gone.backend != nullptr &&
            std::any_of(next.cbegin(), next.cend(),
                        [&gone](const Machine& each) { return each.backend == gone.backend; }))
            continue;
        if (gone.holder != nullptr && gone.workbench != nullptr)
            gone.holder->removeWorkbench(gone.workbench);
        for (DesktopWindow* window : windows())
            window->sidebar()->sections()->removeMachine(gone.id);
        // Queued after the workbench's deletion, whose manager saves as it goes.
        QTimer::singleShot(0, qApp, [key = gone.storageKey] { agent_storage::remove(key); });
    }
    publish();
}

void MachineWindows::publish() {
    for (DesktopWindow* window : windows())
        publish(*window);
}

void MachineWindows::publish(DesktopWindow& window) {
    auto* sections = window.sidebar()->sections();
    const auto current = sections->sections();
    QVector<SidebarSection> listed{current.constFirst()};
    for (const Machine& machine : std::as_const(list_)) {
        if (machine.backend == nullptr || viaRelay(machine.id))
            continue;
        const bool elsewhere = machine.holder != nullptr && machine.holder != &window;
        SidebarSection section{.id = machine.id,
                               .name = machine.name,
                               .route = SidebarSection::Route::Ssh,
                               .state = elsewhere ? SidebarSection::State::Elsewhere
                                                  : stateOf(*machine.backend),
                               .reason = machine.backend->connectionReason(),
                               .since = machine.since};
        section.canAddRepository = section.state == SidebarSection::State::Connected;
        listed.append(section);
    }
    for (const auto& machine : relay_->machines())
        listed.append(machine.section);
    std::sort(listed.begin() + 1, listed.end(),
              [](const SidebarSection& left, const SidebarSection& right) {
                  return left.name.localeAwareCompare(right.name) < 0;
              });
    if (listed != current)
        sections->setSections(listed);
    // While the Relay stands in, the SSH workbench's own rows stay out of the section.
    for (const Machine& machine : std::as_const(list_))
        if (machine.holder == &window && machine.workbench != nullptr)
            window.setRowsHeld(machine.workbench, viaRelay(machine.id));
    publishRelayRows(window);
}

void MachineWindows::build(Machine& machine, DesktopWindow& window) {
    machine.holder = &window;
    // Its section first: the workbench connects to the section's list while it is built.
    publish();
    WindowMachine of;
    of.id = machine.id;
    of.name = machine.name;
    of.daemon = machine.backend->daemonClient();
    of.storageKey = machine.storageKey;
    auto* workbench = window.addWorkbench(of);
    machine.workbench = workbench;
    if (auto* local = window.workbench(kThisComputer))
        connect(workbench, &MainWindow::newWindowRequested, local, &MainWindow::newWindowRequested);
    workbench->useLinuxMachines(&machines_);
    route(workbench);
    publish(window);
}

void MachineWindows::release(DesktopWindow* window) {
    windows_.removeAll(window);
    for (Machine& machine : list_) {
        if (machine.holder != window)
            continue;
        window->removeWorkbench(machine.workbench);
        window->sidebar()->sections()->setRepositories(machine.id, {});
        machine.workbench = nullptr;
        machine.holder = nullptr;
    }
    publish();
    schedule();
}

bool MachineWindows::settleRemoval(const QString& machineId) {
    Machine* machine = find(machineId);
    if (machine == nullptr || machine->workbench == nullptr)
        return true;
    const QPointer<MainWindow> workbench = machine->workbench;
    const QPointer<DesktopWindow> window = machine->holder;
    if (!workbench->confirmDocumentsBeforeQuit())
        return false;
    // The question ran an event loop: the machine is looked up again.
    machine = find(machineId);
    if (machine != nullptr) {
        machine->workbench = nullptr;
        machine->holder = nullptr;
    }
    if (window != nullptr && workbench != nullptr)
        window->removeWorkbench(workbench);
    return true;
}

} // namespace faifocode
