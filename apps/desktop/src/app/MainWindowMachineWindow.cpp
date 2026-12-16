#include "app/MainWindow.h"

#include "DaemonClient.h"
#include "DaemonMachineBackend.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "app/MachineFileSystem.h"
#include "workspace/ActivityBar.h"

#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoFieldRow.h"
#include "FaifoTextField.h"

#include <QAction>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QSignalBlocker>
#include <QStatusBar>

#include <algorithm>
#include <utility>

namespace faifocode {

namespace {

const QString notOnMachine = QStringLiteral("Not available on Linux machines yet.");

} // namespace

// ADR 0144: a window that belongs to a Linux machine reached over SSH. It shows the Agent
// Workspace over the machine's daemon; the surfaces that still read This Mac refuse here.
void MainWindow::setupMachineWindow() {
    setWindowTitle(QStringLiteral("%1 — FaifoCode").arg(machine_.name));
    // Nothing on the machine is opened from This Mac's file dialogs or recent folders. Files are
    // read and saved through the machine's daemon (phase 3).
    machineFiles_ = new MachineFileSystem(machine_.daemon.data(), machine_.name, this);
    for (QAction* action : {sourceControlAction_, terminalAction_}) {
        if (action == nullptr)
            continue;
        action->setEnabled(false);
        action->setToolTip(notOnMachine);
    }
    activityBar_->showMachine(machine_.id);
    activityBar_->setAddsOnMachine(true);
    activityBar_->setRemoteMachineSelected(true);
    auto* daemon = machine_.daemon.data();
    if (daemon == nullptr)
        return;
    const QPointer<MainWindow> window(this);
    connect(daemon, &remote::DaemonClient::readyChanged, this, [window](const bool ready) {
        if (window && ready)
            window->refreshMachineRepositories();
    });
    connect(daemon, &remote::DaemonClient::noticeReceived, this,
            [window](const QString& type, const QJsonObject&) {
                if (window && type == QStringLiteral("workspace.repository.changed"))
                    window->refreshMachineRepositories();
            });
    if (daemon->isReady())
        refreshMachineRepositories();
    setAgentWorkspaceVisible(true);
}

bool MainWindow::refuseOnMachine(const QString& surface, const QString& reason) {
    if (!machine_.isRemote())
        return false;
    for (QAction* action : {explorerAction_, sourceControlAction_, terminalAction_}) {
        if (action == nullptr || !action->isChecked())
            continue;
        const QSignalBlocker blocker(action);
        action->setChecked(false);
    }
    statusBar()->showMessage(tr("%1: %2").arg(surface, reason.isEmpty() ? notOnMachine : reason),
                             6000);
    // The activity bar may already show the refused mode: back to the conversation.
    if (agentWorkspaceMode_)
        setShellMode(ActivityBar::Mode::AgentWorkspace);
    return true;
}

void MainWindow::refreshMachineRepositories() {
    auto* daemon = machine_.daemon.data();
    if (daemon == nullptr || !daemon->isReady())
        return;
    const QPointer<MainWindow> window(this);
    daemon->call(
        QStringLiteral("workspace.list"), {}, {}, -1,
        [window](const QJsonObject& result, const QString& error) {
            if (!window || !error.isEmpty())
                return;
            const QJsonObject grouped =
                remote::DaemonMachineBackend::groupWorkspacesByRepository(result);
            QStringList repositories;
            QHash<QString, QString> byWorktree;
            for (const auto& value : grouped.value(QStringLiteral("repositories")).toArray()) {
                const QJsonObject repository = value.toObject();
                const QString path =
                    QDir::cleanPath(repository.value(QStringLiteral("path")).toString());
                if (path.isEmpty() || path == QStringLiteral("."))
                    continue;
                // A confirmed non-repository root keeps its worktrees but no sidebar group.
                if (repository.value(QStringLiteral("sidebarVisible")).toBool(true))
                    repositories.append(path);
                byWorktree.insert(path, path);
                for (const auto& worktree : repository.value(QStringLiteral("worktrees")).toArray())
                    byWorktree.insert(
                        QDir::cleanPath(
                            worktree.toObject().value(QStringLiteral("path")).toString()),
                        path);
            }
            window->machineRepositories_ = repositories;
            window->machineRepositoryByWorktree_ = byWorktree;
            window->scheduleSidebarRefresh(true);
            // Opens the repository just added, or the first one, so a new window has a
            // conversation to show.
            const QString added = std::exchange(window->pendingMachineRepository_, QString{});
            if (!added.isEmpty() && byWorktree.contains(added))
                window->openWorkspaceFolder(added, true);
            else if (window->workspaceRoot_.isEmpty() && !repositories.isEmpty())
                window->openWorkspaceFolder(repositories.constFirst(), false);
        });
}

void MainWindow::addMachineRepository() {
    auto* dialog = new faifo::Dialog(tr("Add repository on %1").arg(machine_.name), this);
    dialog->setObjectName(QStringLiteral("machineRepositoryDialog"));
    connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    auto* field = new faifo::TextField;
    field->setObjectName(QStringLiteral("machineRepositoryPath"));
    field->setAccessibleName(tr("Path"));
    field->setPlaceholderText(QStringLiteral("/home/you/project"));
    // Next to the repository open now, which is the likeliest place for another one.
    const QString parent = workspaceRoot_.isEmpty() ? QString{} : QFileInfo(workspaceRoot_).path();
    if (!parent.isEmpty() && parent != QStringLiteral("."))
        field->setText(parent + QLatin1Char('/'));
    auto* row = new faifo::FieldRow(
        tr("Path"), field,
        tr("The absolute path of a Git checkout's root on %1.").arg(machine_.name));
    row->setStacked(true);
    dialog->setBody(row);
    auto* cancel = dialog->addButton(tr("Cancel"), faifo::ButtonVariant::Ghost);
    auto* add = dialog->addButton(tr("Add"), faifo::ButtonVariant::Primary);
    add->setObjectName(QStringLiteral("machineRepositoryAdd"));
    connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    const QPointer<MainWindow> window(this);
    const QPointer<faifo::Dialog> guard(dialog);
    const auto submit = [window, guard, field, row, add] {
        if (!window || !guard || !add->isEnabled())
            return;
        const QString path = field->text().trimmed();
        // Paths are the machine's: only cleaned lexically, never resolved on This Mac.
        if (!QDir::isAbsolutePath(path)) {
            row->setError(tr("Use an absolute path, such as /home/you/project."));
            return;
        }
        auto* daemon = window->machine_.daemon.data();
        if (daemon == nullptr || !daemon->isReady()) {
            row->setError(tr("%1 is not connected.").arg(window->machine_.name));
            return;
        }
        row->setError({});
        add->setEnabled(false);
        daemon->call(QStringLiteral("workspace.register"),
                     {{QStringLiteral("path"), QDir::cleanPath(path)}}, {}, -1,
                     [window, guard, row, add](const QJsonObject& result, const QString& error) {
                         if (guard)
                             add->setEnabled(true);
                         if (!error.isEmpty()) {
                             if (guard)
                                 row->setError(error);
                             return;
                         }
                         if (guard)
                             guard->accept();
                         if (!window)
                             return;
                         // The daemon sends no notice for a registration: list again, then open it.
                         window->pendingMachineRepository_ =
                             QDir::cleanPath(result.value(QStringLiteral("path")).toString());
                         window->refreshMachineRepositories();
                     });
    };
    connect(add, &QAbstractButton::clicked, this, submit);
    connect(field, &QLineEdit::returnPressed, this, submit);
    dialog->open();
    field->setFocus(Qt::OtherFocusReason);
    field->setCursorPosition(field->text().size());
}

void MainWindow::refreshMachineSidebar() {
    // The machine's repositories, then the conversations its daemon lists, grouped by the
    // repository each was created in (T-92). No path is resolved on This Mac.
    QStringList roots = machineRepositories_;
    QHash<QString, QVariantList> conversationsByRepository;
    const QString transcriptPath =
        agentWorkspace_ != nullptr ? agentWorkspace_->activePath() : QString{};
    const QString current =
        QDir::cleanPath(transcriptPath.isEmpty() ? workspaceRoot_ : transcriptPath);
    QString selectedRepository;
    if (agentManager_ != nullptr) {
        QStringList paths = agentManager_->conversationPaths().values();
        std::sort(paths.begin(), paths.end());
        for (const QString& path : std::as_const(paths)) {
            const QString clean = QDir::cleanPath(path);
            for (const QVariant& value : agentManager_->conversations(path)) {
                QVariantMap conversation = value.toMap();
                if (!conversation.value(QStringLiteral("started")).toBool() &&
                    !conversation.value(QStringLiteral("running")).toBool() &&
                    conversation.value(QStringLiteral("title")).toString() ==
                        QStringLiteral("New conversation") &&
                    !conversation.value(QStringLiteral("ownsWorktree")).toBool() &&
                    !conversation.value(QStringLiteral("listed")).toBool())
                    continue;
                const QString known =
                    conversation.value(QStringLiteral("sidebarRepositoryKnown")).toBool()
                        ? conversation.value(QStringLiteral("sidebarRepositoryPath")).toString()
                        : QString{};
                const QString repository = known.isEmpty()
                                               ? machineRepositoryByWorktree_.value(clean, clean)
                                               : QDir::cleanPath(known);
                const bool selected =
                    clean == current && conversation.value(QStringLiteral("active")).toBool();
                conversation.insert(QStringLiteral("path"), path);
                conversation.insert(QStringLiteral("selected"), selected);
                if (selected)
                    selectedRepository = repository;
                conversationsByRepository[repository].append(conversation);
                if (!roots.contains(repository))
                    roots.append(repository);
            }
        }
    }
    const QString activeRepository =
        selectedRepository.isEmpty()
            ? machineRepositoryByWorktree_.value(QDir::cleanPath(workspaceRoot_), workspaceRoot_)
            : selectedRepository;
    QVector<SidebarRepository> repositories;
    repositories.reserve(roots.size());
    for (const QString& root : std::as_const(roots))
        repositories.append({.path = root,
                             .name = QFileInfo(root).fileName(),
                             .active = !root.isEmpty() && root == activeRepository,
                             .conversations = conversationsByRepository.value(root)});
    sortSidebarRepositories(repositories);
    activityBar_->setRepositories(repositories);
}

} // namespace faifocode
