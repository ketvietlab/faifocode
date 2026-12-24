#include "app/MainWindow.h"

#include "DaemonClient.h"
#include "app/MachineTerminals.h"
#include "terminal/TerminalPanel.h"

#include <QAction>
#include <QSignalBlocker>
#include <QStatusBar>

namespace faifocode {

// The terminal of a machine window runs on the machine, through its daemon (pty/1).
void MainWindow::setupMachineTerminal() {
    machineTerminals_ = new MachineTerminals(machine_.daemon.data(), machine_.name, this);
    connect(machineTerminals_, &MachineTerminals::messageRequested, this,
            [this](const QString& message) { statusBar()->showMessage(message, 6000); });
    connect(machineTerminals_, &MachineTerminals::chosen, this, &MainWindow::openMachineTerminal);
    auto* left = new QAction(tr("Terminals Left Running…"), this);
    left->setObjectName(QStringLiteral("machineTerminalsAction"));
    connect(left, &QAction::triggered, this, [this] {
        machineTerminals_->choose([this] {
            if (!atlasWorkspaceMode_ && machineTerminalOpens())
                openMachineTerminal(workspaceRoot_);
        });
    });
    for (QObject* menu : terminalAction_->associatedObjects())
        if (auto* widget = qobject_cast<QWidget*>(menu)) {
            const auto actions = widget->actions();
            widget->insertAction(actions.value(actions.indexOf(terminalAction_) + 1), left);
        }
}

void MainWindow::openMachineTerminal(const QString& directory, const QString& terminalId) {
    if (agentWorkspaceMode_) {
        openAgentTerminalTab(directory, terminalId);
        return;
    }
    showTerminalPanel();
    terminal_->open(directory, machineTerminals_->backends(terminalId)());
    terminal_->focusTerminal();
}

// False when the window's terminal cannot open now: it says why, or asks the user first.
bool MainWindow::machineTerminalOpens() {
    if (machineTerminals_ == nullptr)
        return true;
    // Shells that wait for the connection can be looked at meanwhile.
    if (!agentWorkspaceMode_ && !workspaceRoot_.isEmpty() && terminal_ != nullptr &&
        terminal_->isSessionRunning())
        return true;
    QString reason = machineTerminals_->unavailableReason();
    if (reason.isEmpty() && workspaceRoot_.isEmpty())
        reason = tr("Open a repository on %1 first.").arg(machine_.name);
    if (!reason.isEmpty()) {
        refuseOnMachine(tr("The terminal"), reason);
        return false;
    }
    if (!machineTerminals_->askFirst([this] { setTerminalVisible(true); }))
        return true;
    const QSignalBlocker blocker(terminalAction_);
    terminalAction_->setChecked(false);
    return false;
}

} // namespace faifocode
