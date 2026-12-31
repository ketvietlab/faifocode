#include "DaemonClient.h"
#include "FaifoDialog.h"
#include "agent/CodexAppServer.h"
#include "app/AgentConversationWidth.h"
#include "app/AgentWorktreeCreator.h"
#include "app/AgentWorktreeDialog.h"
#include "app/AtlasBuilderTab.h"
#include "app/MainWindow.h"
#include "app/RepositoryRouter.h"
#include "app/SpotlightDialog.h"
#include "app/WaitingBadge.h"
#include "app/WorkbenchHost.h"
#include "atlas/AtlasTab.h"
#include "atlas/ManagedAtlasViewers.h"
#include "workspace/AtlasIndex.h"

#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/CodexRateLimits.h"
#include "agent/ProviderRuntimeStatus.h"
#include "agent/TerminalAttachment.h"
#include "app/ExecutionWorktreeDialog.h"
#include "app/SettingsDialog.h"
#include "editor/EditorWidget.h"
#include "git/GitChangesPanel.h"
#include "git/GitDiffView.h"
#include "git/GitService.h"
#include "preview/MarkdownPreviewPane.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamLeaderUpdates.h"
#include "teams/TeamRefreshDraft.h"
#include "terminal/TerminalPanel.h"
#include "ui/FindReplaceBar.h"
#include "ui/Theme.h"
#include "workspace/ActivityBar.h"
#include "workspace/ExplorerPanel.h"

#include <memory>

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QCryptographicHash>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QInputDialog>
#include <QKeySequence>
#include <QLabel>
#include <QList>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QSettings>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStatusBar>
#include <QStringList>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>
#include <QtConcurrentRun>

#include <algorithm>
#include <functional>
#include <utility>

namespace faifocode {
namespace {
QString normalizedPath(const QString& path) {
    if (path.isEmpty()) {
        return {};
    }
    const QFileInfo file(path);
    const QString canonical = file.canonicalFilePath();
    return QDir::cleanPath(canonical.isEmpty() ? file.absoluteFilePath() : canonical);
}

// Tells when a widget comes on screen, also because the page around it did.
class ShowFollower final : public QObject {
  public:
    ShowFollower(QObject* parent, std::function<void()> shown)
        : QObject(parent), shown_(std::move(shown)) {}

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::Show)
            shown_();
        return QObject::eventFilter(watched, event);
    }

  private:
    std::function<void()> shown_;
};

} // namespace

AgentWorkspaceView* MainWindow::agentWorkspaceContaining(QWidget* widget) {
    for (; widget != nullptr; widget = widget->parentWidget()) {
        if (auto* workspace = qobject_cast<AgentWorkspaceView*>(widget))
            return workspace;
    }
    return nullptr;
}

// While an agent workspace has focus every editing command stays enabled, even with nothing to
// act on. AppKit claims the key equivalent of a disabled menu item without delivering the key,
// so a disabled Copy swallowed Cmd+C meant for selected transcript text. Enabled, the shortcut
// first goes to the focused text, which claims it; a command chosen from the menu is forwarded.
bool MainWindow::enableAgentEditActions() {
    if (agentWorkspaceContaining(QApplication::focusWidget()) == nullptr)
        return false;
    for (auto* action : {undoAction_, redoAction_, cutAction_, copyAction_, pasteAction_,
                         deleteAction_, selectAllAction_})
        action->setEnabled(true);
    return true;
}

bool MainWindow::forwardEditShortcut(const QKeySequence::StandardKey key) {
    auto* workspace = agentWorkspaceContaining(QApplication::focusWidget());
    if (workspace == nullptr)
        return false;
    workspace->sendEditShortcut(key);
    return true;
}

void MainWindow::ensureAgentWorkspace() {
    if (agentWorkspace_ != nullptr) {
        return;
    }

    // Before any window has a draft of its own.
    static const bool terminalTextSwept = (terminal_attachment::removeOrphans(), true);
    Q_UNUSED(terminalTextSwept)
    agentWorkspace_ = new AgentWorkspaceView(workspaceSplit_);
    agentWorkspace_->setStorageScope(machine_.storageScope());
    markSeenWhenShown(agentWorkspace_);
    attachComposerSchedule();
    connectAtlasResults(agentWorkspace_);
    connectConversationViews();
    auto* atlasViewers = ManagedAtlasViewers::instance();
    agentWorkspace_->setAtlasRunningCount(atlasViewers->runningCount());
    connect(atlasViewers, &ManagedAtlasViewers::changed, agentWorkspace_, [this, atlasViewers] {
        agentWorkspace_->setAtlasRunningCount(atlasViewers->runningCount());
    });
    agentWorkspace_->setProductSidebarVisible(false);
    agentWorkspace_->setFindActionsProvided(true);
    // Only this workspace follows the preference; Atlas's embedded chat keeps
    // the default column.
    agentWorkspace_->setConversationWidth(AgentConversationWidth::load());
    connect(AgentConversationWidth::notifier(), &AgentConversationWidth::changed, agentWorkspace_,
            &AgentWorkspaceView::setConversationWidth);
    connect(agentWorkspace_, &AgentWorkspaceView::repositoryPickerRequested, this,
            &MainWindow::chooseFolder);
    connect(agentWorkspace_, &AgentWorkspaceView::teamTaskRequested, this,
            &MainWindow::openTeamTask);
    // ADR 2026-12-29: the leader chat's card reads the handover a round was closed with.
    connect(agentWorkspace_, &AgentWorkspaceView::teamHandoverRequested, this,
            [this](const QString& teamId, const int round) {
                teams_->request(QStringLiteral("team.round.get"),
                                {{QStringLiteral("team_id"), teamId},
                                 {QStringLiteral("round"), round},
                                 {QStringLiteral("section"), QStringLiteral("decisions")},
                                 {QStringLiteral("limit"), 1}},
                                [this, round](const QJsonObject& result, const QString& error) {
                                    const QJsonObject handover =
                                        result.value(QStringLiteral("handover")).toObject();
                                    emit agentWorkspace_->teamHandoverRead(
                                        round,
                                        !error.isEmpty() ? error : teamHandoverText(handover));
                                });
            });
    connect(agentWorkspace_, &AgentWorkspaceView::ownerPlanningRequested, this,
            &MainWindow::actOnOwnerPlanning);
    connect(agentWorkspace_, &AgentWorkspaceView::leaderUpdatesRequested, this,
            [this](const QString& teamId) {
                if (const auto team = teams_ ? teams_->team(teamId) : std::nullopt)
                    (void)teamLeaderUpdates(this, teams_, *team);
            });
    auto updateRepositoryName = [this, lastPath = QString()]() mutable {
        const auto path = agentWorkspace_->executionPath();
        if (lastPath == path)
            return;
        lastPath = path;
        if (machine_.isRemote()) {
            // ADR 0144: a path on the machine; its repository is the one the daemon listed.
            agentWorkspace_->setRepositoryName(
                QFileInfo(machineRepositoryByWorktree_.value(QDir::cleanPath(path), path))
                    .fileName());
            return;
        }
        agentWorkspace_->setRepositoryName(
            QFileInfo(RepositoryRouter::cachedRepositoryRoot(path)).fileName());
        auto* lookup = new QFutureWatcher<QString>(agentWorkspace_);
        connect(lookup, &QFutureWatcher<QString>::finished, agentWorkspace_, [this, lookup, path] {
            if (agentWorkspace_->executionPath() == path)
                agentWorkspace_->setRepositoryName(QFileInfo(lookup->result()).fileName());
            lookup->deleteLater();
        });
        lookup->setFuture(QtConcurrent::run(
            &repositoryLookupPool_, [path] { return RepositoryRouter::repositoryRoot(path); }));
    };
    connect(agentWorkspace_, &AgentWorkspaceView::activePathChanged, this, updateRepositoryName);
    // Another folder clears the last conversation's execution path only after activePathChanged.
    connect(agentWorkspace_, &AgentWorkspaceView::executionBranchChanged, this,
            updateRepositoryName);
    updateRepositoryName();
    agentWorktreeCreator_ = new AgentWorktreeCreator(this);
    setupMachineWorktrees();
    if (machine_.isRemote()) {
        // ADR 0144: the conversations of the machine's daemon, over the client its SSH backend
        // shares. The server never starts or upgrades a daemon there.
        auto* server = new CodexAppServer(machine_.daemon.data());
        agentManager_ = new AgentSessionManager(server, this);
        server->setParent(agentManager_);
        agentManager_->setRemoteHost(true);
        agentManager_->setStorageScope(machine_.storageScope());
        agentManager_->providerStatus()->setRemoteHost(machine_.name);
    } else {
        agentManager_ = new AgentSessionManager(this);
    }
    agentManager_->setTeamAgentSender(teamAgentSender());
    agentManager_->setShownWorktreeSource([window = QPointer(this)] {
        return window ? window->shownConversationWorktree() : QString{};
    });
    connect(this, &QObject::destroyed,
            [owner = static_cast<QObject*>(this)] { WaitingBadge::instance().forget(owner); });
    followAttentionSource();
    setupSidebarStorage();
    setupSidebarAccount();
    connect(agentManager_, &AgentSessionManager::executionContextChanged, this,
            [this](const QString& path, const QString& conversation, const QString& branch,
                   const QString& executionPath, qint64 revision) {
                if (agentWorkspace_->activePath() == path &&
                    agentManager_->activeConversationId(path) == conversation) {
                    agentWorkspace_->setExecutionBranch(branch, executionPath, revision);
                    // T-92: the execution context only; the conversation's sidebar group stays
                    // the repository it was created in.
                    agentWorkspace_->setRepositoryName(
                        QFileInfo(machine_.isRemote()
                                      ? machineRepositoryByWorktree_.value(
                                            QDir::cleanPath(executionPath), executionPath)
                                      : sidebarRepositoryForPath(executionPath))
                            .fileName());
                    // A repository taken off the machine's list is not shown again until it is
                    // back.
                    const bool removed =
                        machine_.isRemote() && machineFolderRemoved(QDir::cleanPath(executionPath));
                    if (!removed &&
                        gitPathForWindow(executionPath) !=
                            gitPathForWindow(fileContextRoot_.isEmpty() ? workspaceRoot_
                                                                        : fileContextRoot_))
                        setFileContextWorktree(executionPath);
                    scheduleSidebarRefresh(true);
                    agentWorkspace_->setSessionState(agentManager_->title(path),
                                                     agentManager_->worktreeExists(executionPath)
                                                         ? agentManager_->status(path)
                                                         : QStringLiteral("Worktree missing"),
                                                     agentManager_->isRunning(path));
                    agentWorkspace_->setWorkingDetail(agentManager_->workingDetail(path));
                }
            });
    connect(agentManager_, &AgentSessionManager::executionContextMoved, this,
            [this](const QString& path, const QString& conversation, const qint64 revision) {
                if (agentWorkspace_->activePath() == path &&
                    agentManager_->activeConversationId(path) == conversation)
                    executionCheckoutMoving(revision);
            });
    connect(agentManager_, &AgentSessionManager::executionContextUnavailable, this,
            [this](const QString& path, const QString& conversation, const qint64 revision,
                   const QString& errorCode) {
                if (agentWorkspace_->activePath() != path ||
                    agentManager_->activeConversationId(path) != conversation)
                    return;
                agentWorkspace_->setExecutionBranch({});
                executionCheckoutMoved(path, revision, errorCode);
            });
    connect(agentWorkspace_, &AgentWorkspaceView::compactWindowRequested, this,
            [this] { setCompactConversationWindow(!compactConversationWindow_); });
    connect(agentWorkspace_, &AgentWorkspaceView::titleBandRequested, this,
            &MainWindow::titleBandRequested);
    connect(agentWorkspace_, &AgentWorkspaceView::executionWorktreeRequested, this, [this] {
        const auto path = agentWorkspace_->activePath();
        const auto conversation = agentManager_->activeConversationId(path);
        const auto role =
            agentWorkspace_->teamRoles().value(conversationSessionId(path, conversation)).toMap();
        if (!role.value(QStringLiteral("integration_branch")).toString().isEmpty())
            return;
        const bool onMachine = machine_.isRemote();
        const auto unavailable = machineWorktreesUnavailableReason();
        if (!unavailable.isEmpty() && refuseOnMachine(tr("Choosing a worktree"), unavailable))
            return;
        // ADR 0144: a machine window offers the machine's repositories, never This Mac's.
        QStringList roots =
            onMachine ? machineRepositories_ : RepositoryRouter::cachedRecentRepositories();
        const auto currentRepository =
            onMachine ? machineRepositoryOf(agentWorkspace_->executionPath())
                      : sidebarRepositoryForPath(agentWorkspace_->executionPath());
        if (!currentRepository.isEmpty() && !roots.contains(currentRepository))
            roots.prepend(currentRepository);
        showExecutionWorktreeDialog(
            this,
            [this, path, conversation](const QString& type, const QJsonObject& payload,
                                       auto callback) {
                if (agentWorkspace_->activePath() != path ||
                    agentManager_->activeConversationId(path) != conversation) {
                    callback({}, "The conversation changed. Reopen the picker.");
                    return;
                }
                agentManager_->executionWorktreeCommand(path, type, payload, std::move(callback));
            },
            [this, path, conversation](const QString& selectedPath) {
                if (agentWorkspace_->activePath() != path ||
                    agentManager_->activeConversationId(path) != conversation)
                    return;
                if (machine_.isRemote()) {
                    selectMachineGitWorktree(selectedPath);
                    refreshMachineRepositories();
                } else {
                    setFileContextWorktree(selectedPath);
                }
                scheduleSidebarRefresh(true);
            },
            agentWorkspace_->executionPath(), roots, currentRepository,
            // Worktrees are made here, for the conversation; there is no Worktrees screen.
            [this](const QString& repository, qint64 revision) {
                createConversationWorktree(repository, revision);
            },
            onMachine ? std::function<QString(const QString&)>(
                            [window = QPointer(this)](const QString& worktree) {
                                return window ? window->machineRepositoryOf(worktree) : QString{};
                            })
                      : std::function<QString(const QString&)>{},
            [this] { showWorktreeSetup(); });
    });
    connect(agentWorkspace_, &AgentWorkspaceView::worktreeSetupRequested, this,
            &MainWindow::showWorktreeSetup);
    connect(agentWorkspace_, &AgentWorkspaceView::activePathChanged, this,
            [this] { agentWorkspace_->setExecutionBranch({}); });

    connect(agentWorkspace_, &AgentWorkspaceView::activityGroupRequested, this,
            [this](const QString& scope, const QString& key, bool expanded) {
                agentManager_->setActivityGroupOpen(agentWorkspace_->activePath(), scope, key,
                                                    expanded);
            });
    agentWorkspace_->setTranscriptPayloadSource([this](const QString& scope, const QString& key,
                                                       const QString& kind) {
        return agentManager_->transcriptPayload(agentWorkspace_->activePath(), scope, key, kind);
    });
    workspaceSplit_->insertWidget(0, agentWorkspace_);
    agentWorkspace_->applyColorScheme(theme_.colorScheme(),
                                      appearanceSettings_.interfaceZoomPercent);
    if (machine_.isRemote()) {
        agentWorkspace_->setHostName(machine_.name);
        agentWorkspace_->setMachineImageReader(
            [this](const QJsonObject& request, const auto& reply) {
                agentManager_->executionWorktreeCommand(agentWorkspace_->activePath(),
                                                        QStringLiteral("session.media.read"),
                                                        request, reply);
            });
    }
    updateAgentAvailable();
    // ADR 0027: `#` completion lists every numbered conversation on this computer.
    agentWorkspace_->setConversationDirectory(
        [this] { return agentManager_->numberedConversations(); });
    connect(agentManager_, &AgentSessionManager::restoreStateChanged, agentWorkspace_,
            &AgentWorkspaceView::setRestoring);
    agentWorkspace_->setRestoring(agentManager_->isRestoring());
    connect(agentManager_->rateLimits(), &CodexRateLimits::weeklyLimitChanged, agentWorkspace_,
            &AgentWorkspaceView::setWeeklyLimit);
    connect(agentWorkspace_, &AgentWorkspaceView::weeklyLimitRequested, agentManager_->rateLimits(),
            &CodexRateLimits::refresh);
    agentManager_->rateLimits()->refresh();
    connect(agentManager_->providerStatus(), &ProviderRuntimeStatus::changed, agentWorkspace_,
            &AgentWorkspaceView::setProviderRuntime);
    agentWorkspace_->setProviderRuntime(agentManager_->providerStatus()->state());
    agentManager_->providerStatus()->refresh();
    // ADR 0110: the provider setup guide in the conversation.
    agentWorkspace_->setTurnGuide(
        [status = agentManager_->providerStatus()](const QString& provider, const QString& code,
                                                   const QString& message, const QString& model) {
            return status->turnGuide(provider, code, message, model);
        });
    connect(agentWorkspace_, &AgentWorkspaceView::providerRecheckRequested,
            agentManager_->providerStatus(),
            [status = agentManager_->providerStatus()] { status->refresh(true); });
    connect(agentManager_->providerStatus(), &ProviderRuntimeStatus::checked, agentWorkspace_,
            &AgentWorkspaceView::providerChecked);
    connect(agentWorkspace_, &AgentWorkspaceView::installCommandTyped,
            agentManager_->providerStatus(), &ProviderRuntimeStatus::noteTyped);
    connect(agentWorkspace_, &AgentWorkspaceView::installCheckRequested,
            agentManager_->providerStatus(), &ProviderRuntimeStatus::checkInstall);
    connect(agentWorkspace_, &AgentWorkspaceView::installDismissRequested,
            agentManager_->providerStatus(), &ProviderRuntimeStatus::dismissInstall);
    connect(agentWorkspace_, &AgentWorkspaceView::typeInTerminalRequested, this,
            &MainWindow::typeInTerminal);
    agentWorkspace_->setClaudeUsageRequester([this](AgentWorkspaceView::UsageReply reply) {
        agentManager_->appServer()->call("provider/claudeCredentials/analytics.refresh", {},
                                         std::move(reply));
    });
    connect(agentManager_, &AgentSessionManager::usageSnapshotChanged, this,
            [this](const QString& path, const QVariantMap& snapshot) {
                if (showsWorktree(path))
                    agentWorkspace_->setUsageSnapshot(snapshot);
            });
    connect(agentManager_, &AgentSessionManager::backgroundTasksChanged, this,
            [this](const QString& path, const QVariantList& tasks) {
                if (showsWorktree(path)) {
                    agentWorkspace_->setBackgroundTaskState(
                        agentManager_->backgroundTaskState(path));
                    agentWorkspace_->setBackgroundTasks(tasks);
                }
            });
    connect(agentManager_, &AgentSessionManager::backgroundTaskResult, this,
            [this](const QString& path, const QString& taskId, const QString& action,
                   const QVariantMap& result) {
                if (showsWorktree(path))
                    agentWorkspace_->acceptBackgroundTaskResult(taskId, action, result);
            });
    connect(agentWorkspace_, &AgentWorkspaceView::backgroundTaskFailed, this,
            [this](const QString& message) {
                statusBar()->showMessage(tr("Unable to stop the background task: %1").arg(message),
                                         7000);
            });
    connect(agentWorkspace_, &AgentWorkspaceView::heldMessageActionRequested, this,
            [this](const QString& messageId, bool release) {
                agentManager_->heldMessageAction(agentWorkspace_->activePath(), messageId, release);
            });
    connect(agentManager_, &AgentSessionManager::heldMessageResult, this,
            [this](const QString& path, const QString&, const QString& messageId,
                   const QVariantMap& result) {
                if (showsWorktree(path))
                    agentWorkspace_->acceptHeldMessageState(messageId, result);
            });
    connect(agentWorkspace_, &AgentWorkspaceView::backgroundTaskStopRequested, this,
            [this](const QString& taskId) {
                agentManager_->stopBackgroundTask(agentWorkspace_->activePath(), taskId);
            });
    connect(agentWorkspace_, &AgentWorkspaceView::backgroundTaskOutputRequested, this,
            [this](const QString& taskId, const QString& cursor, quint64 request) {
                agentManager_->readBackgroundTaskOutput(agentWorkspace_->activePath(), taskId,
                                                        cursor, request);
            });
    connect(agentWorkspace_, &AgentWorkspaceView::backgroundTasksRequested, this,
            [this](bool more) {
                agentManager_->loadBackgroundTasks(agentWorkspace_->activePath(), more);
            });
    connect(
        agentWorkspace_, &AgentWorkspaceView::worktreeActivated, this, [this](const QString& path) {
            if (machine_.isRemote()) {
                // ADR 0144: the machine's worktree; the daemon decides whether it still exists.
                agentWorkspace_->setActivePath(path);
                agentManager_->activate(path);
                markShownConversationSeen();
                return;
            }
            if (!QFileInfo(path).isDir()) {
                agentWorkspace_->setActivePath(path);
                agentManager_->activate(path);
                markShownConversationSeen();
                statusBar()->showMessage(QStringLiteral(
                    "Worktree missing. The agent continues from the repository's main worktree."));
                return;
            }
            if (gitPathForWindow(path) == gitPathForWindow(workspaceRoot_)) {
                agentWorkspace_->setActivePath(path);
                agentManager_->activate(path);
                markShownConversationSeen();
                refreshAgentWorktrees();
            } else {
                switchToWorktree(path);
            }
        });
    connect(agentWorkspace_, &AgentWorkspaceView::fileOpenRequested, this,
            [this](const QString& link) { openTranscriptLink(link, false); });
    connect(agentWorkspace_, &AgentWorkspaceView::recordedFileOpenRequested, this,
            &MainWindow::openRecordedTranscriptLink);
    connect(agentWorkspace_, &AgentWorkspaceView::fileDiffRequested, this,
            [this](const QString& link) { openTranscriptLink(link, true); });
    connect(agentWorkspace_, &AgentWorkspaceView::modelsRequested, agentManager_,
            [this] { agentManager_->loadModels(); });
    connect(agentManager_, &AgentSessionManager::modelsLoaded, agentWorkspace_,
            &AgentWorkspaceView::setModels);
    agentManager_->loadModels();
    connect(agentWorkspace_, &AgentWorkspaceView::conversationConfigurationRequested, this,
            [this](const QString& model, const QString& effort, const QString& permission,
                   const QString& provider, const QVariantMap& changes) {
                agentManager_->setConversationConfiguration(agentWorkspace_->activePath(), model,
                                                            effort, permission, provider, changes);
            });
    connect(
        agentWorkspace_, &AgentWorkspaceView::configuredPromptSubmitted, this,
        [this](const QString& prompt, const QVariantMap& options, const QVariantList& attachments) {
            agentManager_->submitPrompt(agentWorkspace_->activePath(), prompt, options,
                                        attachments);
        });
    connect(agentWorkspace_, &AgentWorkspaceView::unsentTurnActionRequested, this,
            [this](const QString& id, bool retry) {
                agentManager_->actOnUnsentTurn(agentWorkspace_->activePath(), id, retry);
            });
    connect(agentWorkspace_, &AgentWorkspaceView::promptSubmitted, this,
            [this](const QString& prompt) {
                agentManager_->submitPrompt(agentWorkspace_->activePath(), prompt);
            });
    connect(agentWorkspace_, &AgentWorkspaceView::composerErrorOccurred, this,
            [this](const QString& message) { statusBar()->showMessage(message, 7000); });
    connect(
        agentWorkspace_, &AgentWorkspaceView::steeringPromptSubmitted, this,
        [this](const QString& prompt, const QVariantList& attachments, const QString& displayText) {
            agentManager_->steerPrompt(agentWorkspace_->activePath(), prompt, attachments,
                                       displayText);
        });
    connect(agentWorkspace_, &AgentWorkspaceView::questionAnswered, this,
            [this](const QString& messageKey, const QVariantMap& answers) {
                agentManager_->answerQuestion(agentWorkspace_->activePath(), messageKey, answers);
            });
    connect(agentWorkspace_, &AgentWorkspaceView::decisionAnswered, this,
            [this](const QString& messageKey, const QString& choiceId) {
                agentManager_->answerDecision(agentWorkspace_->activePath(), messageKey, choiceId);
            });
    connect(agentManager_, &AgentSessionManager::steeringFinished, agentWorkspace_,
            &AgentWorkspaceView::finishSteering);
    connect(agentManager_, &AgentSessionManager::imageSendChanged, agentWorkspace_,
            &AgentWorkspaceView::setImageSendState);
    connect(agentManager_, &AgentSessionManager::imageSendAccepted, agentWorkspace_,
            &AgentWorkspaceView::acceptImageSend);
    connect(agentManager_, &AgentSessionManager::submissionSettled, agentWorkspace_,
            &AgentWorkspaceView::settleSubmission);
    connect(agentManager_, &AgentSessionManager::conversationForgotten, agentWorkspace_,
            &AgentWorkspaceView::dropConversationAttachments);
    connect(agentWorkspace_, &AgentWorkspaceView::imageSendCancelRequested, this,
            [this] { agentManager_->cancelImageSend(agentWorkspace_->activePath()); });
    connect(agentWorkspace_, &AgentWorkspaceView::terminalRequested, this, [this] {
        if (machine_.isRemote()) {
            setTerminalVisible(true);
            return;
        }
        if (!agentManager_->worktreeExists(agentWorkspace_->activePath())) {
            statusBar()->showMessage(
                QStringLiteral("Worktree missing. Restore the folder to open a terminal."), 7000);
            return;
        }
        openAgentTerminalTab();
    });
    connectAgentWorkReport();
    connectAgentBrowserTabs();
    connect(agentWorkspace_, &AgentWorkspaceView::pullRequestsRequested, this,
            &MainWindow::openAgentPullRequestsTab);
    connect(agentWorkspace_, &AgentWorkspaceView::activePathChanged, this,
            &MainWindow::syncPullRequestScope);
    connect(agentWorkspace_, &AgentWorkspaceView::conversationsChanged, this,
            &MainWindow::syncPullRequestScope);
    connect(agentWorkspace_, &AgentWorkspaceView::executionBranchChanged, this,
            &MainWindow::syncPullRequestScope);
    connect(agentManager_, &AgentSessionManager::messagesReset, this,
            &MainWindow::syncPullRequestScope);
    connect(agentWorkspace_, &AgentWorkspaceView::settingsRequested, this,
            &MainWindow::showSettingsSection);
    connect(agentWorkspace_, &AgentWorkspaceView::productNavigationRequested, this,
            [this](const QString& destination) {
                if (destination == QStringLiteral("search"))
                    showSpotlight();
                else if (destination == QStringLiteral("workspace"))
                    setAgentWorkspaceVisible(true);
                else if (destination == QStringLiteral("explorer"))
                    setExplorerVisible(true);
                else if (destination == QStringLiteral("source-control"))
                    setSourceControlVisible(true);
                else if (destination == QStringLiteral("atlas"))
                    showConversationAtlases();
                else if (destination == QStringLiteral("connections"))
                    setRemoteWorkspaceVisible(true);
            });
    connect(agentWorkspace_, &AgentWorkspaceView::addWorktreeRequested, this,
            &MainWindow::createAgentWorktree);
    connect(agentWorkspace_, &AgentWorkspaceView::worktreeContextMenuRequested, this,
            &MainWindow::showAgentWorktreeContextMenu);
    connect(agentWorktreeCreator_, &AgentWorktreeCreator::removed, this,
            [this](const QString& path) {
                agentManager_->archiveConversationsForWorktree(path);
                git_->scheduleRefresh(0);
                if (!pendingDeleteWorktreePaths_.isEmpty() ||
                    !pendingDeleteWorktreeSkipped_.isEmpty()) {
                    removeNextPendingLinkedWorktree(); // Also reports skipped worktrees.
                    return;
                }
                clearPendingWorktreeDeletion();
                statusBar()->showMessage(tr("Worktree deleted. Its branch was kept."), 5000);
            });
    connect(agentWorktreeCreator_, &AgentWorktreeCreator::created, this,
            [this](const QString& path, const QString& branchName) {
                statusBar()->showMessage(QStringLiteral("Created worktree for %1").arg(branchName),
                                         3000);
                promotedWorktreePath_ = gitPathForWindow(path);
                if (machine_.isRemote())
                    refreshMachineRepositories();
                if (!pickerWorktreeAgentPath_.isEmpty()) {
                    moveConversationToCreatedWorktree(path, branchName);
                    git_->scheduleRefresh(0);
                    return;
                }
                const bool forConversation = pendingConversationWorktree_;
                pendingConversationWorktree_ = false;
                switchToWorktree(path);
                if (forConversation && agentManager_ != nullptr)
                    agentManager_->markActiveConversationOwnsWorktree(path);
                // "Start a conversation in it": open the new worktree's conversation.
                if (std::exchange(openCreatedWorktree_, false) && !forConversation)
                    setAgentWorkspaceVisible(true);
                git_->scheduleRefresh(0);
            });
    connect(agentWorktreeCreator_, &AgentWorktreeCreator::pruned, this,
            [this] { git_->scheduleRefresh(0); });
    connect(agentWorktreeCreator_, &AgentWorktreeCreator::failed, this,
            [this](const QString& error) {
                pendingConversationWorktree_ = false;
                openCreatedWorktree_ = false;
                pickerWorktreeAgentPath_.clear();
                pickerWorktreeConversation_.clear();
                if (!pendingDeleteConversationPath_.isEmpty() ||
                    !pendingDeleteWorktreePaths_.isEmpty()) {
                    clearPendingWorktreeDeletion();
                    ask([=, this] {
                        auto* notice = new QMessageBox(
                            QMessageBox::Warning, tr("Unable to delete worktree"),
                            tr("The conversation was deleted, but a linked worktree could not be "
                               "removed:\n%1")
                                .arg(error),
                            QMessageBox::Ok, host_->dialogParent());
                        notice->setObjectName(QStringLiteral("worktreeDeletionError"));
                        notice->setAttribute(Qt::WA_DeleteOnClose);
                        notice->open();
                    });
                    return;
                }
                ask([this, error] {
                    QMessageBox::warning(host_->dialogParent(),
                                         QStringLiteral("Worktree operation failed"), error);
                });
            });
    connect(agentWorkspace_, &AgentWorkspaceView::newSessionRequested, this,
            [this] { startNewAgentConversation(); });
    connect(agentWorkspace_, &AgentWorkspaceView::clearSessionRequested, this,
            [this] { agentManager_->newSession(agentWorkspace_->activePath()); });
    connect(agentWorkspace_, &AgentWorkspaceView::currentFileDiffRequested, this, [this] {
        if (!agentManager_->worktreeExists(agentWorkspace_->activePath())) {
            statusBar()->showMessage(
                QStringLiteral("Worktree missing. Restore the folder to view file changes."), 7000);
            return;
        }
        requestCurrentFileDiff();
    });
    connect(agentWorkspace_, &AgentWorkspaceView::conversationActivated, this,
            [this](const QString& conversationId) {
                agentManager_->selectConversation(agentWorkspace_->activePath(), conversationId);
            });
    connect(agentWorkspace_, &AgentWorkspaceView::stopRequested, this,
            [this] { agentManager_->cancel(agentWorkspace_->activePath()); });
    connect(agentWorkspace_, &AgentWorkspaceView::conversationWorktreeRequested, this,
            [this](const QString& id) {
                changeAgentConversationWorktree(agentWorkspace_->activePath(), id);
            });
    connect(agentWorkspace_, &AgentWorkspaceView::conversationRenameRequested, this,
            [this](const QString& conversationId) {
                QTimer::singleShot(0, this, [this, conversationId] {
                    renameAgentConversation(agentWorkspace_->activePath(), conversationId);
                });
            });
    connect(agentWorkspace_, &AgentWorkspaceView::conversationArchiveRequested, this,
            [this](const QString& conversationId) {
                archiveAgentConversation(agentWorkspace_->activePath(), conversationId);
            });
    connect(agentWorkspace_, &AgentWorkspaceView::conversationDeleteRequested, this,
            [this](const QString& conversationId) {
                deleteAgentConversation(agentWorkspace_->activePath(), conversationId);
            });
    connect(agentWorkspace_, &AgentWorkspaceView::conversationForkRequested, this,
            [this](const QString& conversationId) {
                forkAgentConversation(agentWorkspace_->activePath(), conversationId);
            });
    connect(agentManager_, &AgentSessionManager::messagesReset, this,
            [this](const QString& path, const QVariantList& messages) {
                if (showsWorktree(path)) {
                    agentWorkspace_->setExecutionBranch({});
                    readExecutionCheckout(path);
                    agentWorkspace_->resetMessages(messages,
                                                   gitPathForWindow(path) + ":" +
                                                       agentManager_->activeConversationId(path));
                }
            });
    connect(agentWorkspace_, &AgentWorkspaceView::transcriptInputActiveChanged, agentManager_,
            &AgentSessionManager::setTranscriptInputActive);
    connect(agentWorkspace_, &AgentWorkspaceView::transcriptScrollingChanged, agentManager_,
            &AgentSessionManager::setTranscriptScrolling);
    connect(agentWorkspace_, &AgentWorkspaceView::transcriptReadingKeyChanged, agentManager_,
            &AgentSessionManager::setTranscriptReadingKey);
    connect(agentWorkspace_, &AgentWorkspaceView::transcriptExtentReported, agentManager_,
            &AgentSessionManager::setTranscriptExtent);
    connect(agentWorkspace_, &AgentWorkspaceView::olderMessagesRequested, this,
            [this](const double viewportHeight, const double averageRowHeight,
                   const qint64 requestToken) {
                agentManager_->loadOlderMessages(agentWorkspace_->activePath(), viewportHeight,
                                                 averageRowHeight, requestToken);
            });
    connect(agentWorkspace_, &AgentWorkspaceView::newerMessagesRequested, this,
            [this](const double viewportHeight, const double averageRowHeight,
                   const qint64 requestToken) {
                agentManager_->loadNewerMessages(agentWorkspace_->activePath(), viewportHeight,
                                                 averageRowHeight, requestToken);
            });
    connect(agentWorkspace_, &AgentWorkspaceView::latestMessagesRequested, this,
            [this] { agentManager_->loadLatestMessages(agentWorkspace_->activePath()); });
    connect(agentWorkspace_, &AgentWorkspaceView::conversationCopyRequested, this,
            [this] { agentManager_->copyConversation(agentWorkspace_->activePath()); });
    connect(agentWorkspace_, &AgentWorkspaceView::conversationCopyCanceled, this,
            [this] { agentManager_->cancelConversationCopy(agentWorkspace_->activePath()); });
    connect(agentManager_, &AgentSessionManager::messagesPrepended, this,
            [this](const QString& path, const QVariantList& messages) {
                if (showsWorktree(path))
                    agentWorkspace_->prependMessages(messages);
            });
    connect(agentManager_, &AgentSessionManager::messagesWindowReset, this,
            [this](const QString& path, const QVariantList& messages) {
                if (showsWorktree(path))
                    agentWorkspace_->replaceMessageWindow(messages);
            });
    connect(agentManager_, &AgentSessionManager::historyStateChanged, this,
            [this](const QString& path, const QVariantMap& state) {
                if (showsWorktree(path))
                    agentWorkspace_->setHistoryState(state);
            });
    connect(agentManager_, &AgentSessionManager::conversationCopyReady, this,
            [this](const QString& path, const QString& id, const QString& text) {
                if (showsWorktree(path) && agentManager_->activeConversationId(path) == id)
                    agentWorkspace_->copyText(text);
            });
    // Edits need not touch Git's index or reflog. A daemon can also publish an entire
    // completed tool as the first row of an activity group, without a later update.
    const auto showsExecutionCheckout = [this] {
        const QString checkout = fileContextRoot_.isEmpty() ? workspaceRoot_ : fileContextRoot_;
        return !checkout.isEmpty() &&
               gitPathForWindow(checkout) == gitPathForWindow(agentWorkspace_->executionPath());
    };
    auto* liveGitRefresh = new QTimer(this);
    liveGitRefresh->setSingleShot(true);
    liveGitRefresh->setInterval(350);
    connect(liveGitRefresh, &QTimer::timeout, this, [this, showsExecutionCheckout] {
        if (showsExecutionCheckout())
            git_->refresh();
    });
    const auto queueLiveGitRefresh = [liveGitRefresh,
                                      showsExecutionCheckout](const QVariantMap& message) {
        const QString kind = message.value(QStringLiteral("kind")).toString();
        // Coalesce bursts without postponing the refresh until a busy turn goes quiet.
        if ((kind == QStringLiteral("tool") || kind == QStringLiteral("file")) &&
            !liveGitRefresh->isActive() && showsExecutionCheckout())
            liveGitRefresh->start();
    };
    connect(
        agentManager_, &AgentSessionManager::messageAppended, this,
        [this, queueLiveGitRefresh](const QString& path, const int, const QVariantMap& message) {
            if (showsWorktree(path)) {
                agentWorkspace_->appendMessage(message);
                queueLiveGitRefresh(message);
            }
        });
    connect(agentManager_, &AgentSessionManager::messageUpdated, this,
            [this, queueLiveGitRefresh](const QString& path, const int index,
                                        const QVariantMap& message) {
                if (showsWorktree(path)) {
                    agentWorkspace_->updateMessage(index, message);
                    queueLiveGitRefresh(message);
                }
            });
    connect(agentManager_, &AgentSessionManager::workingDetailChanged, this,
            [this](const QString& path, const QString& detail) {
                if (showsWorktree(path))
                    agentWorkspace_->setWorkingDetail(detail);
            });
    connect(agentManager_, &AgentSessionManager::sessionStateChanged, this,
            [this](const QString& path, const QString& title, const QString& status,
                   const bool running) {
                updateAgentAvailable();
                scheduleSidebarRefresh();
                if (showsWorktree(path)) {
                    agentWorkspace_->setUnsentTurn(agentManager_->unsentTurn(path));
                    agentWorkspace_->setSessionState(
                        title,
                        agentManager_->worktreeExists(agentWorkspace_->executionPath())
                            ? status
                            : QStringLiteral("Worktree missing"),
                        running);
                    agentWorkspace_->setWorkingDetail(agentManager_->workingDetail(path));
                }
            });
    connect(agentManager_, &AgentSessionManager::conversationsChanged, this,
            [this](const QString& path, const QVariantList& conversations) {
                if (showsWorktree(path))
                    agentWorkspace_->setConversations(conversations);
                WaitingBadge::instance().report(this, gitPathForWindow(path),
                                                WaitingBadge::countWaiting(conversations));
                // The sidebar lists every repository's conversations, not only this worktree's.
                scheduleSidebarRefresh();
            });
    connect(agentManager_, &AgentSessionManager::conversationConfigurationApplyFinished, this,
            [this](const QString& path, const QString& conversationId, const QString& error) {
                if (showsWorktree(path) &&
                    agentManager_->activeConversationId(path) == conversationId)
                    agentWorkspace_->finishModelConfiguration(error);
            });
    connect(agentManager_, &AgentSessionManager::conversationConfigurationChanged, this,
            [this](const QString& path, const QVariantMap& configuration) {
                if (showsWorktree(path)) {
                    agentWorkspace_->setConversationConfiguration(configuration);
                }
            });
    connect(agentManager_, &AgentSessionManager::activityChanged, this, [this] {
        refreshAgentWorktrees();
        // A completed agent turn may have created or removed linked worktrees.
        git_->scheduleRefresh(200);
    });
    connect(agentManager_, &AgentSessionManager::errorOccurred, this,
            [this](const QString& message) { statusBar()->showMessage(message, 7000); });
    connect(
        agentManager_, &AgentSessionManager::conversationForkFinished, this,
        [this](const QString& path, const QString&, const QString& forkId, const QString& error) {
            if (forkId.isEmpty()) {
                statusBar()->showMessage(tr("Unable to fork the conversation: %1").arg(error),
                                         7000);
                return;
            }
            openSidebarConversation(path, forkId);
            statusBar()->showMessage(tr("Forked the conversation."), 5000);
        });
    connect(agentManager_, &AgentSessionManager::conversationDeletionFinished, this,
            [this](const QString& path, const QString&, const QString& error) {
                if (!error.isEmpty()) {
                    clearPendingWorktreeDeletion();
                    ask([=, this] {
                        auto* notice = new QMessageBox(QMessageBox::Warning,
                                                       tr("Unable to delete conversation"), error,
                                                       QMessageBox::Ok, host_->dialogParent());
                        notice->setObjectName(QStringLiteral("conversationDeletionError"));
                        notice->setAttribute(Qt::WA_DeleteOnClose);
                        notice->open();
                    });
                    return;
                }
                if (pendingDeleteConversationPath_.isEmpty() ||
                    gitPathForWindow(pendingDeleteConversationPath_) != gitPathForWindow(path))
                    return;
                pendingDeleteConversationPath_.clear();
                removeNextPendingLinkedWorktree();
            });
}

void MainWindow::createAgentWorktree() {
    if (workspaceRoot_.isEmpty()) {
        QMessageBox::warning(host_->dialogParent(), QStringLiteral("Unable to create worktree"),
                             QStringLiteral("Open a Git repository first."));
        return;
    }

    // A shortcut can ask again while the card is open.
    if (agentDialogOpen(host_->dialogParent(), QStringLiteral("agentWorktreeDialogCard")))
        return;
    const auto unavailable = machineWorktreesUnavailableReason();
    if (!unavailable.isEmpty() && refuseOnMachine(tr("Creating a worktree"), unavailable))
        return;
    const QString repositoryPath = workspaceRoot_;
    auto* form = new AgentWorktreeDialog(
        repositoryPath, nullptr, AgentWorktreeDialog::Purpose::Worktree,
        machine_.isRemote() ? primaryWorktreePath() : QString{}, {}, machineBranchSource());
    connect(form->present(host_->dialogParent()), &faifo::Dialog::accepted, this,
            [this, form, repositoryPath] {
                // The folder can change while the card is open.
                if (workspaceRoot_ != repositoryPath)
                    return;
                openCreatedWorktree_ = form->startConversation();
                agentWorktreeCreator_->create(repositoryPath, primaryWorktreePath(),
                                              form->branchName(), form->baseBranch());
            });
}

QString MainWindow::primaryWorktreePath() const {
    for (const GitWorktree& worktree : worktrees_) {
        if (!worktree.bare) {
            return worktree.path;
        }
    }
    // A linked checkout can be active while Git discovers its worktree list.
    return repositoryDisplayRoot_.isEmpty() ? workspaceRoot_ : repositoryDisplayRoot_;
}

void MainWindow::startNewAgentConversation() {
    if (agentManager_ == nullptr || agentWorkspace_ == nullptr)
        return;
    const QString activePath = agentWorkspace_->activePath();
    // On a machine its daemon says what a repository is; an older one only starts conversations.
    const bool onMachine = machine_.isRemote();
    const bool repositoryOpen =
        onMachine ? machineWorktreesUnavailableReason().isEmpty() &&
                        machineRepositories_.contains(machineRepositoryOf(workspaceRoot_))
                  : QFileInfo(QDir(workspaceRoot_).filePath(QStringLiteral(".git"))).exists();
    if (workspaceRoot_.isEmpty() || !repositoryOpen) {
        agentManager_->newSession(activePath);
        return;
    }
    // A shortcut can ask again while the card is open.
    if (agentDialogOpen(host_->dialogParent(), QStringLiteral("agentConversationDialogCard")))
        return;
    const QString repositoryPath = workspaceRoot_;
    // The sidebar selects by the conversation on screen, which can sit in another
    // worktree of this repository than the open folder; the dialog opens on the
    // same one, so it never starts somewhere the reader is not.
    const QString anchorPath = !activePath.isEmpty() && (onMachine || QFileInfo(activePath).isDir())
                                   ? activePath
                                   : repositoryPath;
    QVector<GitWorktree> choices;
    for (const GitWorktree& worktree : std::as_const(worktrees_)) {
        if (worktree.bare || worktree.prunable || worktree.path.isEmpty() ||
            (!onMachine && !QFileInfo(worktree.path).isDir()))
            continue;
        choices.append(worktree);
    }
    auto* form =
        new AgentWorktreeDialog(anchorPath, nullptr, AgentWorktreeDialog::Purpose::Conversation,
                                primaryWorktreePath(), choices, machineBranchSource());
    // Worktrees made outside FaifoCode (another agent, a terminal) change nothing the
    // repository watcher sees, so the cached list can miss them: list them again and
    // update the form in place rather than delay it.
    connect(git_, &GitService::worktreesChanged, form, &AgentWorktreeDialog::setWorktrees);
    connect(form->present(host_->dialogParent()), &faifo::Dialog::accepted, this,
            [this, form, repositoryPath] {
                // The worktree list belongs to the repository the card opened on.
                if (workspaceRoot_ != repositoryPath)
                    return;
                if (!form->createWorktree()) {
                    const QString selected = form->selectedWorktreePath();
                    if (machine_.isRemote() && !selected.isEmpty()) {
                        withMachineWorktree(selected, machineRepositoryOf(repositoryPath),
                                            [this](const QString& path) {
                                                switchToWorktree(path);
                                                agentManager_->newSession(path);
                                            });
                        return;
                    }
                    if (!selected.isEmpty())
                        switchToWorktree(selected);
                    agentManager_->newSession(selected.isEmpty() ? agentWorkspace_->activePath()
                                                                 : selected);
                    return;
                }
                pendingConversationWorktree_ = true;
                // A new worktree is cut from a branch, not from another worktree: Git resolves
                // the base ref the same way in any checkout of the repository.
                agentWorktreeCreator_->create(primaryWorktreePath(), primaryWorktreePath(),
                                              form->branchName(), form->baseBranch());
            });
    git_->refresh();
}

void MainWindow::setAgentWorkspaceVisible(const bool visible) {
    // ADR 0119: under a remote machine every way in shows that machine's workspace, and every
    // other workspace hides it through here.
    if (visible && selectedMachineId_ != QStringLiteral("local")) {
        setMachineWorkspaceVisible(true);
        return;
    }
    if (!visible)
        setMachineWorkspaceVisible(false);
    if (!visible && compactConversationWindow_)
        setCompactConversationWindow(false);
    // Sidebar navigation selects its target after showing the workspace. When
    // it already shows this workspace, activating the previous session resets
    // and hydrates a transcript that will immediately be replaced. A retained
    // missing-worktree conversation still needs its view path restored.
    const QString activePath = workspaceRoot_.isEmpty() ? QDir::homePath() : workspaceRoot_;
    if (visible && agentWorkspaceMode_ && agentWorkspace_ != nullptr &&
        agentWorkspace_->activePath() == activePath)
        return;
    if (!visible) {
        if (!agentWorkspaceMode_) {
            return;
        }
        if (agentWorkspace_ != nullptr) {
            agentWorkspace_->hide();
        }
        if (agentDetailPane_ != nullptr) {
            agentDetailPane_->hide();
        }
        editorSplit_->show();
        terminalAction_->setEnabled(true);
        agentWorkspaceMode_ = false;
        syncPullRequestScope();
        const QSignalBlocker blocker(agentWorkspaceAction_);
        agentWorkspaceAction_->setChecked(false);
        applyConversationView();
        updateAgentDetailTabs();
        applySidebarVisibility();
        return;
    }

    hideUtilityWorkspaces();
    setRemoteWorkspaceVisible(false);
    setAtlasWorkspaceVisible(false);
    ensureAgentWorkspace();
    if (explorer_ != nullptr) {
        explorer_->hide();
    }
    if (gitChanges_ != nullptr) {
        gitChanges_->hide();
    }
    hideSearchPanel();
    if (terminal_ != nullptr) {
        terminal_->hide();
    }
    {
        const QSignalBlocker blocker(terminalAction_);
        terminalAction_->setChecked(false);
    }
    agentWorkspace_->show();
    editorSplit_->hide();
    agentWorkspaceMode_ = true;
    // The desktop shell owns the one shared product sidebar for every mode.
    // AgentWorkspace renders only the conversation surface when embedded here.
    setShellMode(ActivityBar::Mode::AgentWorkspace);
    terminalAction_->setEnabled(true);

    const QSignalBlocker explorerBlocker(explorerAction_);
    const QSignalBlocker sourceControlBlocker(sourceControlAction_);
    const QSignalBlocker agentBlocker(agentWorkspaceAction_);
    explorerAction_->setChecked(false);
    sourceControlAction_->setChecked(false);
    agentWorkspaceAction_->setChecked(true);

    agentWorkspace_->setActivePath(activePath);
    agentManager_->activate(activePath);
    markShownConversationSeen();
    syncPullRequestScope();
    refreshAgentWorktrees();
    if (agentDetailTabs_ != nullptr && agentDetailTabs_->count() > 0) {
        updateAgentDetailTabs();
    } else {
        QList<int> sizes(workspaceSplit_->count(), 0);
        sizes[workspaceSplit_->indexOf(agentWorkspace_)] = qMax(800, workspaceSplit_->width());
        workspaceSplit_->setSizes(sizes);
        agentWorkspace_->focusPrompt();
    }
    // The conversation's own view: Editor and Git put panes beside it again.
    applyConversationView();
}

void MainWindow::syncAgentWorkspaceContext(const bool loadTranscript) {
    if (agentWorkspace_ == nullptr || agentManager_ == nullptr || workspaceRoot_.isEmpty()) {
        return;
    }
    agentWorkspace_->setActivePath(workspaceRoot_);
    agentManager_->activate(workspaceRoot_, loadTranscript, navigatingConversationId_);
    markShownConversationSeen();
    refreshAgentWorktrees();
}

QString MainWindow::shownConversationWorktree() const {
    if (agentWorkspace_ != nullptr && agentWorkspace_->isVisible())
        return agentWorkspace_->activePath();
    const auto* builder = atlasTabs_ != nullptr
                              ? qobject_cast<AtlasBuilderTab*>(atlasTabs_->currentWidget())
                              : nullptr;
    if (builder != nullptr && builder->chatView()->isVisible() && agentManager_ != nullptr &&
        agentManager_->activeConversationId(builder->workspaceRoot()) == builder->conversationId())
        return builder->workspaceRoot();
    return {};
}

// A worktree brought on screen shows its current conversation, whichever way it was picked. A
// folder opened behind the editor shows none. Opening a conversation passes through the worktree
// that was open before, so this waits until the navigation has settled.
void MainWindow::markShownConversationSeen() {
    QTimer::singleShot(0, this, [this] {
        const QString path = shownConversationWorktree();
        if (agentManager_ != nullptr && !path.isEmpty())
            agentManager_->markConversationSeen(path, agentManager_->activeConversationId(path));
    });
}

// What ended behind another page is read once that page is gone.
void MainWindow::markSeenWhenShown(QWidget* transcript) {
    transcript->installEventFilter(
        new ShowFollower(transcript, [this] { markShownConversationSeen(); }));
}

void MainWindow::clearPendingWorktreeDeletion() {
    pendingDeleteConversationPath_.clear();
    pendingDeleteWorktreePaths_.clear();
    pendingDeleteWorktreeIdentities_.clear();
    pendingDeleteWorktreeRepository_.clear();
    pendingDeleteWorktreeSkipped_.clear();
}

void MainWindow::removeNextPendingLinkedWorktree() {
    const QString primary = primaryWorktreePath();
    const QString repository =
        pendingDeleteWorktreeRepository_.isEmpty() ? primary : pendingDeleteWorktreeRepository_;
    while (!pendingDeleteWorktreePaths_.isEmpty()) {
        const QString worktree = pendingDeleteWorktreePaths_.takeFirst();
        if (normalizedPath(worktree) == normalizedPath(primary))
            continue;
        if (!QFileInfo(QDir(worktree).filePath(QStringLiteral(".git"))).isFile())
            continue;
        // The same checks as the sidebar's "Delete worktree…", except that the current
        // worktree is switched away from below instead of refusing.
        const QString blocker = worktreeRemovalBlocker(QFileInfo(worktree).canonicalFilePath());
        if (!blocker.isEmpty()) {
            pendingDeleteWorktreeSkipped_.append(
                tr("%1: %2").arg(QDir::toNativeSeparators(worktree), blocker));
            continue;
        }
        if (normalizedPath(worktree) == normalizedPath(workspaceRoot_) &&
            normalizedPath(primary) != normalizedPath(worktree))
            switchToWorktree(primary);
        agentWorktreeCreator_->remove(repository, worktree,
                                      pendingDeleteWorktreeIdentities_.value(worktree));
        return;
    }
    if (!pendingDeleteWorktreeSkipped_.isEmpty()) {
        // Copied: the question may wait, and the list is cleared below.
        ask([this, skipped = pendingDeleteWorktreeSkipped_] {
            auto* notice = new QMessageBox(
                QMessageBox::Warning, tr("Some worktrees were kept"),
                tr("These worktrees were not deleted:\n%1").arg(skipped.join(QLatin1Char('\n'))),
                QMessageBox::Ok, host_->dialogParent());
            notice->setObjectName(QStringLiteral("worktreeDeletionSkipped"));
            notice->setAttribute(Qt::WA_DeleteOnClose);
            notice->open();
        });
    }
    clearPendingWorktreeDeletion();
    git_->scheduleRefresh(0);
}

void MainWindow::refreshAgentWorktrees() {
    updateAtlasActivity();
    if (agentWorkspace_ == nullptr) {
        return;
    }
    if (machine_.isRemote()) {
        // ADR 0144: the machine's worktrees are its daemon's; none of This Mac's Git state.
        scheduleSidebarRefresh();
        if (agentManager_ != nullptr) {
            const QString path = agentWorkspace_->activePath();
            agentWorkspace_->setSessionState(agentManager_->title(path),
                                             agentManager_->status(path),
                                             agentManager_->isRunning(path));
            agentWorkspace_->setWorkingDetail(agentManager_->workingDetail(path));
        }
        return;
    }
    const QStringList archivedValues =
        QSettings().value(QStringLiteral("agent/archivedWorktrees")).toStringList();
    const QSet<QString> archived(archivedValues.cbegin(), archivedValues.cend());
    QVector<GitWorktree> visibleWorktrees;
    for (const GitWorktree& worktree : std::as_const(worktrees_)) {
        if (worktree.bare || worktree.prunable || !QFileInfo(worktree.path).isDir() ||
            !QFileInfo(QDir(worktree.path).filePath(QStringLiteral(".git"))).exists())
            continue;
        if (!archived.contains(QFileInfo(worktree.path).canonicalFilePath()) ||
            normalizedPath(worktree.path) == normalizedPath(agentWorkspace_->activePath())) {
            visibleWorktrees.append(worktree);
        }
    }
    prioritizeWorktree(visibleWorktrees);
    const QSet<QString> runningPaths =
        agentManager_ == nullptr ? QSet<QString>{} : agentManager_->runningPaths();
    scheduleSidebarRefresh();
    agentWorkspace_->setWorktrees(
        visibleWorktrees,
        agentWorkspace_->activePath().isEmpty()
            ? (workspaceRoot_.isEmpty() ? QDir::homePath() : workspaceRoot_)
            : agentWorkspace_->activePath(),
        runningPaths,
        agentManager_ == nullptr ? QSet<QString>{} : agentManager_->conversationPaths());
    if (agentManager_ != nullptr) {
        const QString path = agentWorkspace_->activePath();
        agentWorkspace_->setSessionState(agentManager_->title(path),
                                         QFileInfo(agentWorkspace_->executionPath()).isDir()
                                             ? agentManager_->status(path)
                                             : QStringLiteral("Worktree missing"),
                                         agentManager_->isRunning(path));
        agentWorkspace_->setWorkingDetail(agentManager_->workingDetail(path));
    }
}

} // namespace faifocode
