#include "app/MainWindow.h"
#include "app/WorkbenchHost.h"

#include "DaemonClient.h"
#include "DaemonMachineBackend.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "app/MachineFileSystem.h"
#include "app/MachineSearch.h"
#include "app/MachineSearchMatcher.h"
#include "git/GitService.h"
#include "teams/TeamDirectory.h"
#include "workspace/ActivityBar.h"
#include "workspace/ExplorerPanel.h"

#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoFieldRow.h"
#include "FaifoTextField.h"

#include <QAction>
#include <QDeadlineTimer>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QSet>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QTimer>

#include <algorithm>
#include <functional>
#include <utility>

namespace faifocode {

namespace {

const QString notOnMachine = QStringLiteral("Not available on Linux machines yet.");
constexpr int checkoutMilliseconds = 45'000;
constexpr int checkoutRetryMilliseconds = 2'000;

} // namespace

// ADR 0144: a window that belongs to a Linux machine reached over SSH. It shows the Agent
// Workspace over the machine's daemon; the surfaces that still read This Mac refuse here.
void MainWindow::setupMachineWindow() {
    host_->setTitle(this, QStringLiteral("%1 — FaifoCode").arg(machine_.name));
    // Nothing on the machine is opened from This Mac's file dialogs or recent folders. Files are
    // read and saved through the machine's daemon (phase 3).
    machineFiles_ = new MachineFileSystem(machine_.daemon.data(), machine_.name, this);
    machineTextSearch_ = new MachineSearch(machine_.daemon.data(), machine_.name, this);
    machineMatcher_ = new MachineSearchMatcher(this);
    // The machine may have sent its last page while a tab is still searched here.
    connect(machine_.daemon.data(), &remote::DaemonClient::readyChanged, machineMatcher_,
            [this](const bool ready) {
                if (!ready)
                    machineMatcher_->abort(tr("%1 is not connected.").arg(machine_.name));
            });
    machineFileList_ = new MachineSearch(machine_.daemon.data(), machine_.name, this);
    // What the window itself creates, renames or removes shows the next time Quick Open opens.
    connect(machineFiles_, &MachineFileSystem::directoryChanged, this,
            [this] { workspaceFilesIndexedAt_ = 0; });
    git_->setRunner([this](const QStringList& args, const QString& root,
                           GitService::CommandCallback done) {
        const auto reason = machineGitUnavailableReason();
        if (!reason.isEmpty()) {
            done(-1, {}, reason.toUtf8(), false);
            return;
        }
        machine_.daemon->call(
            QStringLiteral("git.run"),
            {{"path", root}, {"arguments", QJsonArray::fromStringList(args)}}, {}, -1,
            [service = QPointer<GitService>(git_),
             done = std::move(done)](const QJsonObject& result, const QString& error) {
                if (!service)
                    return;
                if (!error.isEmpty()) {
                    done(-1, {}, error.toUtf8(), false);
                    return;
                }
                done(result.value("exit_code").toInt(-1),
                     QByteArray::fromBase64(result.value("stdout_base64").toString().toLatin1()),
                     QByteArray::fromBase64(result.value("stderr_base64").toString().toLatin1()),
                     true);
            });
    });
    git_->setDiscarder([this](const QString& root, const QString& file, const QString& revision,
                              std::function<void(const QString&)> done) {
        auto reason = machineGitUnavailableReason();
        if (reason.isEmpty() && !machine_.daemon->hasFeature(QStringLiteral("git.discard/1")))
            reason = tr("Update FaifoEngine on this machine.");
        if (!reason.isEmpty()) {
            done(reason);
            return;
        }
        machine_.daemon->call(QStringLiteral("git.discard"),
                              {{"path", root}, {"file", file}, {"revision", revision}}, {}, -1,
                              [service = QPointer<GitService>(git_),
                               done = std::move(done)](const QJsonObject&, const QString& error) {
                                  if (service)
                                      done(error);
                              });
    });
    connect(machineFiles_, &MachineFileSystem::entryChanged, git_,
            [this] { git_->scheduleRefresh(); });
    setupMachineWatch();
    setupMachineTerminal();
    // A window of this machine alone shows its picker; in a shared window it has a section.
    if (!sidebarInWindow_) {
        activityBar_->showMachine(machine_.id);
        activityBar_->setAddsOnMachine(true);
        activityBar_->setRemoteMachineSelected(true);
    }
    auto* daemon = machine_.daemon.data();
    if (daemon == nullptr)
        return;
    const QPointer<MainWindow> window(this);
    connect(daemon, &remote::DaemonClient::readyChanged, this, [window](const bool ready) {
        if (!window)
            return;
        const auto path =
            window->fileContextRoot_.isEmpty() ? window->workspaceRoot_ : window->fileContextRoot_;
        if (!ready)
            window->machineDiffLost();
        window->git_->setWorkspacePath(ready ? path : QString{});
        window->updateGitActions();
        window->updateAgentAvailable();
        if (ready) {
            window->refreshMachineRepositories();
            window->agentWorkspace_->retryMachineImages();
            window->retryExecutionCheckout();
        }
    });
    connect(daemon, &remote::DaemonClient::noticeReceived, this,
            [window](const QString& type, const QJsonObject&) {
                if (!window)
                    return;
                if (type == QStringLiteral("workspace.repository.changed")) {
                    window->refreshMachineRepositories();
                    window->retryExecutionCheckout();
                }
                if (type == QStringLiteral("workspace.repository.changed") ||
                    type == QStringLiteral("workspace.git.changed"))
                    window->git_->scheduleRefresh();
            });
    const auto notRead = [this](const QString& reason) {
        if (machineDiff_ && machineDiff_->lost && machineGitUnavailableReason().isEmpty())
            machineDiffFailed(reason);
    };
    connect(git_, &GitService::errorOccurred, this, notRead);
    connect(git_, &GitService::repositoryMissing, this, [this, notRead] {
        notRead(tr("the folder is no longer a Git repository on %1.").arg(machine_.name));
    });
    if (daemon->isReady())
        refreshMachineRepositories();
    setAgentWorkspaceVisible(true);
}

void MainWindow::updateAgentAvailable() {
    const bool away = machine_.isRemote() && (!machine_.daemon || !machine_.daemon->isReady());
    agentWorkspace_->setAgentAvailable(!away && agentManager_->isAvailable());
    if (machine_.isRemote())
        agentWorkspace_->setComposerHint(
            away ? tr("%1 is not connected. This conversation can be read, not changed.")
                       .arg(machine_.name)
                 : QString{});
}

void MainWindow::readExecutionCheckout(const QString& path) {
    const quint64 read = ++executionCheckoutRead_;
    if (machine_.isRemote())
        agentWorkspace_->setExecutionCheckoutPending();
    askExecutionCheckout(path, read, QDeadlineTimer(checkoutMilliseconds));
    limitExecutionCheckoutWait(read);
}

void MainWindow::limitExecutionCheckoutWait(const quint64 read) {
    // The request waits for a lost connection without a limit of its own.
    if (machine_.isRemote())
        QTimer::singleShot(checkoutMilliseconds, this,
                           [this, read] { executionCheckoutUnanswered(read); });
}

void MainWindow::executionCheckoutMoving(const qint64 revision) {
    const quint64 read = ++executionCheckoutRead_;
    executionCheckoutMoveRevision_ = revision;
    executionCheckoutMoveRead_ = read;
    // This also ended the limit on a wait the image slots may still be in.
    if (!agentWorkspace_->executionCheckoutKnown())
        limitExecutionCheckoutWait(read);
}

void MainWindow::executionCheckoutMoved(const QString& path, const qint64 revision,
                                        const QString& errorCode) {
    const quint64 read = executionCheckoutRead_;
    if (revision == executionCheckoutMoveRevision_ && read == executionCheckoutMoveRead_)
        executionCheckoutRefused(path, read, QDeadlineTimer(checkoutMilliseconds), errorCode);
    else
        executionCheckoutUnanswered(read);
}

void MainWindow::askExecutionCheckout(const QString& path, const quint64 read,
                                      const QDeadlineTimer deadline) {
    agentManager_->executionWorktreeCommand(
        path, QStringLiteral("session.worktrees"), {{"limit", 1}},
        [window = QPointer<MainWindow>(this), path, read, deadline](const QJsonObject& reply,
                                                                    const QString& error) {
            // An answer that names the checkout reaches the view as executionContextChanged.
            if (window && !error.isEmpty())
                window->executionCheckoutRefused(
                    path, read, deadline, reply.value(QStringLiteral("error_code")).toString());
        });
}

void MainWindow::executionCheckoutRefused(const QString& path, const quint64 read,
                                          const QDeadlineTimer deadline, const QString& errorCode) {
    executionCheckoutUnanswered(read);
    // Git was too slow or busy there. Nothing reports when that is over, so ask again while an
    // answer is still waited for; the reason stays shown until one comes.
    if (errorCode != QStringLiteral("worktree_unavailable") || !machine_.isRemote() ||
        deadline.remainingTime() <= checkoutRetryMilliseconds)
        return;
    QTimer::singleShot(checkoutRetryMilliseconds, this, [this, path, read, deadline] {
        // A busy window can run this long after it was due.
        if (!deadline.hasExpired() && executionCheckoutRead_ == read &&
            agentWorkspace_->activePath() == path && !agentWorkspace_->executionCheckoutKnown())
            askExecutionCheckout(path, read, deadline);
    });
}

void MainWindow::executionCheckoutUnanswered(const quint64 read) {
    if (machine_.isRemote() && executionCheckoutRead_ == read)
        agentWorkspace_->setExecutionCheckoutUnavailable();
}

void MainWindow::retryExecutionCheckout() {
    const QString path = agentWorkspace_->activePath();
    if (!path.isEmpty() && !agentWorkspace_->executionCheckoutKnown() &&
        !agentManager_->activeConversationId(path).isEmpty())
        readExecutionCheckout(path);
}

void MainWindow::selectMachineGitWorktree(const QString& path) {
    const auto reason = machineGitUnavailableReason();
    if (!reason.isEmpty()) {
        statusBar()->showMessage(reason, 6000);
        return;
    }
    if (machineRepositoryByWorktree_.contains(path)) {
        setFileContextWorktree(path);
        return;
    }
    const auto requestRoot = git_->snapshot().repositoryRoot;
    machine_.daemon->call(QStringLiteral("workspace.register"), {{"path", path}}, {}, -1,
                          [window = QPointer<MainWindow>(this),
                           requestRoot](const QJsonObject& reply, const QString& error) {
                              if (!window || window->git_->snapshot().repositoryRoot != requestRoot)
                                  return;
                              if (error.isEmpty())
                                  window->setFileContextWorktree(reply.value("path").toString());
                              else
                                  window->statusBar()->showMessage(error, 6000);
                          });
}

QString MainWindow::machineGitUnavailableReason() const {
    if (!machine_.isRemote())
        return {};
    if (!machine_.daemon || !machine_.daemon->isReady())
        return tr("%1 is not connected.").arg(machine_.name);
    if (!machine_.daemon->hasFeature(QStringLiteral("git/1")))
        return tr("Update FaifoEngine on this machine.");
    return {};
}

bool MainWindow::refuseOnMachine(const QString& surface, const QString& reason) {
    if (!machine_.isRemote())
        return false;
    for (QAction* action :
         {explorerAction_, sourceControlAction_, searchPanelAction_, terminalAction_}) {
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
            // Kept in memory only: This Mac's own removed repositories are saved by path.
            QSet<QString> removed;
            for (const auto& value : result.value(QStringLiteral("removed_repositories")).toArray())
                removed.insert(QDir::cleanPath(value.toString()));
            window->removedMachineWorktrees_.insert(window->machineRepositoryByWorktree_);
            window->removedMachineWorktrees_.removeIf(
                [&removed, &byWorktree](const QHash<QString, QString>::iterator& entry) {
                    return !removed.contains(entry.value()) || byWorktree.contains(entry.key());
                });
            window->removedSidebarRepositories_ = removed;
            window->machineRepositories_ = repositories;
            window->machineRepositoryByWorktree_ = byWorktree;
            const bool openRemoved = window->machineFolderRemoved(window->workspaceRoot_);
            const bool shownRemoved = window->machineFolderRemoved(window->fileContextRoot_);
            window->scheduleSidebarRefresh(true);
            // Opens the repository just added, or the first one, so a new window has a
            // conversation to show.
            const QString added = std::exchange(window->pendingMachineRepository_, QString{});
            if (!added.isEmpty() && byWorktree.contains(added))
                window->openWorkspaceFolder(added, true);
            else if ((window->workspaceRoot_.isEmpty() || openRemoved) && !repositories.isEmpty())
                window->openWorkspaceFolder(repositories.constFirst(), false);
            else if (openRemoved || (shownRemoved && window->workspaceRoot_.isEmpty()))
                window->closeMachineRepository();
            else if (shownRemoved)
                window->setFileContextWorktree(window->workspaceRoot_);
        });
}

bool MainWindow::machineFolderRemoved(const QString& folder) const {
    if (folder.isEmpty())
        return false;
    const QString repository =
        machineRepositoryByWorktree_.value(folder, removedMachineWorktrees_.value(folder, folder));
    return removedSidebarRepositories_.contains(repository);
}

// The last repository left the machine's list: the window has none open, as before the first.
void MainWindow::closeMachineRepository() {
    workspaceRoot_.clear();
    repositoryDisplayRoot_.clear();
    fileContextRoot_.clear();
    forgetMachineDiff();
    resetMachineSearch();
    if (explorer_ != nullptr)
        explorer_->setRootPath({});
    git_->setWorkspacePath({});
    host_->setTitle(this, QStringLiteral("%1 — FaifoCode").arg(machine_.name));
    updateGitActions();
    refreshAtlasIndex();
    scheduleSidebarRefresh(true);
}

void MainWindow::addMachineRepository() {
    auto* dialog =
        new faifo::Dialog(tr("Add repository on %1").arg(machine_.name), host_->dialogParent());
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
    const auto hidden = [this](const QString& repository) {
        return removedSidebarRepositories_.contains(repository) ||
               sidebarRemovals_.repositories.contains(repository);
    };
    if (agentManager_ != nullptr) {
        QStringList paths = agentManager_->conversationPaths().values();
        std::sort(paths.begin(), paths.end());
        for (const QString& path : std::as_const(paths)) {
            const QString clean = QDir::cleanPath(path);
            for (const QVariant& value : agentManager_->conversations(path)) {
                QVariantMap conversation = value.toMap();
                if (sidebarRemovals_.conversations.contains(
                        conversation.value(QStringLiteral("id")).toString()))
                    continue;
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
                conversation.insert(QStringLiteral("viewed"),
                                    selected && !shownConversationWorktree().isEmpty());
                // A removed repository is left out below, after its conversations that belong to
                // a team elsewhere were listed there.
                if (selected && !hidden(repository))
                    selectedRepository = repository;
                conversationsByRepository[repository].append(conversation);
                if (!roots.contains(repository))
                    roots.append(repository);
            }
        }
    }
    // Members stay under their team, as in a This Mac window (ADR 0114).
    QHash<QString, QList<QJsonObject>> machineTeams;
    if (teams_ != nullptr && teams_->hasTeams()) {
        const auto grouped = teams_->sidebarTeamsByRepository();
        for (auto it = grouped.cbegin(); it != grouped.cend(); ++it)
            machineTeams[machineRepositoryByWorktree_.value(it.key(), it.key())] += it.value();
    }
    for (auto it = machineTeams.cbegin(); it != machineTeams.cend(); ++it)
        if (!roots.contains(it.key()))
            roots.append(it.key());
    QHash<QString, QVector<SidebarTeam>> teamsByRepository;
    for (const QString& root : std::as_const(roots)) {
        auto folders = takeSidebarTeams(root, machineTeams, conversationsByRepository);
        folders.removeIf(
            [this](const SidebarTeam& team) { return sidebarRemovals_.teams.contains(team.id); });
        for (const auto& team : folders)
            for (const auto& member : team.members)
                if (member.toMap().value(QStringLiteral("selected")).toBool())
                    selectedRepository = root;
        teamsByRepository.insert(root, folders);
    }
    const QString activeRepository =
        selectedRepository.isEmpty()
            ? machineRepositoryByWorktree_.value(QDir::cleanPath(workspaceRoot_), workspaceRoot_)
            : selectedRepository;
    QVector<SidebarRepository> repositories;
    repositories.reserve(roots.size());
    for (const QString& root : std::as_const(roots)) {
        // A team can still name a repository taken off the machine's list.
        if (hidden(root))
            continue;
        // Named only by conversations now listed under their team, or on their way out.
        if (!machineRepositories_.contains(root) &&
            conversationsByRepository.value(root).isEmpty() &&
            teamsByRepository.value(root).isEmpty())
            continue;
        repositories.append({.path = root,
                             .name = QFileInfo(root).fileName(),
                             .active = !root.isEmpty() && root == activeRepository,
                             .conversations = conversationsByRepository.value(root),
                             .teams = teamsByRepository.value(root),
                             .removable = machineRepositories_.contains(root)});
    }
    sortSidebarRepositories(repositories);
    // A team hidden while its deletion is asked is not gone: it keeps its folds.
    sidebarList()->setTeamsListed(teams_ != nullptr && teams_->isListed() &&
                                  sidebarRemovals_.teams.isEmpty());
    host_->setRepositories(this, repositories);
    updateTeamRoles();
    publishAttention(repositories);
}

} // namespace faifocode
