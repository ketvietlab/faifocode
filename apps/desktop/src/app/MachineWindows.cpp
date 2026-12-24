#include "app/MachineWindows.h"

#include "DaemonClient.h"
#include "app/MainWindow.h"
#include "app/RepositoryRouter.h"
#include "remote/LinuxMachines.h"
#include "ssh/SshMachineBackend.h"

#include <QEvent>

namespace faifocode {

MachineWindows::MachineWindows(LinuxMachines& machines, Factory create, QObject* parent)
    : QObject(parent), machines_(machines), create_(std::move(create)) {
    connect(&machines_, &LinuxMachines::machinesChanged, this, &MachineWindows::followMachines);
}

void MachineWindows::adopt(MainWindow* window) {
    if (window == nullptr)
        return;
    window->installEventFilter(this);
    window->setMachineWindowOpener(
        [this](const QString& machineId) { return openMachine(machineId); });
    connect(window, &MainWindow::thisMacWindowRequested, this,
            [this](const QString& machineId) { showThisMac(machineId); });
    if (window->windowMachine().isRemote())
        windows_.insert(window->windowMachine().id, window);
    else
        thisMac_.append(window);
}

bool MachineWindows::openMachine(const QString& machineId) {
    if (auto window = windows_.value(machineId)) {
        window->show();
        window->raise();
        window->activateWindow();
        return true;
    }
    auto* backend = machines_.sshBackend(machineId);
    if (backend == nullptr || backend->daemonClient() == nullptr)
        return false;
    WindowMachine machine;
    machine.id = machineId;
    machine.name = machines_.machineName(machineId);
    if (machine.name.isEmpty())
        machine.name = machineId;
    machine.daemon = backend->daemonClient();
    auto* window = create_(machine);
    if (window == nullptr)
        return false;
    adopt(window);
    window->show();
    window->raise();
    window->activateWindow();
    return true;
}

MainWindow* MachineWindows::showThisMac(const QString& machineId) {
    thisMac_.removeAll(nullptr);
    MainWindow* window = thisMac_.isEmpty() ? nullptr : thisMac_.constFirst().data();
    if (window == nullptr) {
        window = create_(WindowMachine{});
        if (window == nullptr)
            return nullptr;
        adopt(window);
    }
    window->show();
    window->raise();
    window->activateWindow();
    if (machineId != QStringLiteral("local"))
        window->selectMachine(machineId);
    return window;
}

bool MachineWindows::raiseFolder(const QString& path) {
    const QString folder = RepositoryRouter::canonicalPath(path);
    for (const auto& window : std::as_const(thisMac_)) {
        if (window == nullptr || window->workspaceRoot().isEmpty() ||
            RepositoryRouter::canonicalPath(window->workspaceRoot()) != folder)
            continue;
        if (window->isMinimized())
            window->showNormal();
        window->show();
        window->raise();
        window->activateWindow();
        return true;
    }
    return false;
}

void MachineWindows::raiseLastUsed() {
    if (lastUsed_ == nullptr || !lastUsed_->isVisible()) {
        showThisMac();
        return;
    }
    if (lastUsed_->isMinimized())
        lastUsed_->showNormal();
    lastUsed_->raise();
    lastUsed_->activateWindow();
}

bool MachineWindows::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::WindowActivate) {
        auto* window = qobject_cast<MainWindow*>(watched);
        if (window != nullptr)
            lastUsed_ = window;
        if (window != nullptr && !window->windowMachine().isRemote()) {
            thisMac_.removeAll(window);
            thisMac_.prepend(window);
        }
    }
    return QObject::eventFilter(watched, event);
}

void MachineWindows::followMachines() {
    // Called before a dropped backend is deleted: its machine's window closes first. A machine
    // whose id changed (its host key verified) keeps its window under the new id.
    QHash<QString, QPointer<MainWindow>> renamed;
    for (auto it = windows_.begin(); it != windows_.end();) {
        const QPointer<MainWindow> window = it.value();
        if (window == nullptr) {
            it = windows_.erase(it);
            continue;
        }
        auto* backend = machines_.sshBackend(it.key());
        if (backend != nullptr && backend->daemonClient() == window->windowMachine().daemon) {
            // Left under the old id, picking the machine again would open a second window on the
            // same connection, and each would replace what the other one watches.
            const QString id = backend->machineId();
            if (id.isEmpty() || id == it.key()) {
                ++it;
                continue;
            }
            renamed.insert(id, window);
            it = windows_.erase(it);
            continue;
        }
        it = windows_.erase(it);
        window->close();
    }
    windows_.insert(renamed);
}

} // namespace faifocode
