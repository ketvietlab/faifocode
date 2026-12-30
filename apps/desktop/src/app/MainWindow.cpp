#include "app/MainWindow.h"
#include "app/WorkbenchHost.h"

#include "app/MachineSearch.h"
#include "app/SettingsWorkspacePage.h"

#include "app/RepositoryRouter.h"
#include "app/SettingsWorkspacePage.h"
#include "app/SpotlightDialog.h"
#include "app/WindowFrame.h"
#include "app/WorkspacePullRequestFeed.h"
#include "atlas/AtlasTab.h"
#include "editor/DiskChangePrompt.h"
#include "editor/DocumentFormatControls.h"
#include "machine/MachineComposition.h"
#include "machine/MachineConversationActions.h"
#include "machine/MachineWorkspaceView.h"
#include "workspace/AtlasIndex.h"

#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/CodexRateLimits.h"
#include "app/SettingsDialog.h"
#include "editor/EditorSplitPane.h"
#include "editor/EditorWidget.h"
#include "editor/ImageView.h"
#include "git/GitChangesPanel.h"
#include "git/GitDiffView.h"
#include "git/GitService.h"
#include "index/SymbolIndex.h"
#include "preview/MarkdownPreviewPane.h"
#include "terminal/TerminalPanel.h"
#include "ui/FindReplaceBar.h"
#include "ui/InterfaceZoom.h"
#include "ui/Theme.h"
#include "ui/TitleBand.h"
#include "update/AppUpdater.h"
#include "workspace/ActivityBar.h"
#include "workspace/ExplorerPanel.h"
#include "workspace/SearchPanel.h"
#include "workspace/SidebarRepositoryList.h"

#include "FaifoToast.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QKeySequence>
#include <QLabel>
#include <QList>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QProcess>
#include <QSettings>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>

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

} // namespace

MainWindow::MainWindow(ThemeManager& theme, QWidget* parent)
    : MainWindow(theme, WindowMachine{}, parent) {}

MainWindow::MainWindow(ThemeManager& theme, WindowMachine machine, QWidget* parent)
    : MainWindow(theme, std::move(machine), nullptr, parent, {}) {}

MainWindow::MainWindow(ThemeManager& theme, WindowMachine machine, WorkbenchHost& host,
                       QWidget* parent, const std::function<void(MainWindow*)>& built)
    : MainWindow(theme, std::move(machine), &host, parent, built) {}

MainWindow::MainWindow(ThemeManager& theme, WindowMachine machine, WorkbenchHost* host,
                       QWidget* parent, const std::function<void(MainWindow*)>& built)
    : QMainWindow(parent), theme_(theme), appearanceSettings_(AppearanceSettings::load()),
      viewOptions_(EditorViewOptions::load()), activityBar_(new ActivityBar(this)),
      mainSplit_(new QSplitter(Qt::Vertical, this)),
      workspaceSplit_(new QSplitter(Qt::Horizontal, mainSplit_)),
      editorSplit_(new QSplitter(Qt::Horizontal, workspaceSplit_)), tabs_(new QTabWidget),
      findBar_(new FindReplaceBar),
      cursorPositionLabel_(new QLabel(QStringLiteral("Ln 1, Col 1"), this)),
      documentStateLabel_(new QLabel(QStringLiteral("New"), this)),
      gitButton_(new QToolButton(this)) {
    workbenches().append(this);
    WindowFrame* ownFrame = nullptr;
    if (host == nullptr) {
        ownFrame = new WindowFrame(this);
        host_ = ownFrame;
    } else {
        host_ = host;
        setWindowFlags(Qt::Widget);
        setAttribute(Qt::WA_ContentsMarginsRespectsSafeArea, false);
        // The window's menu bar shows these menus.
        menuBar()->setNativeMenuBar(false);
        menuBar()->hide();
    }
    if (built)
        built(this);
    // First: setting up Teams, Schedules and the account reads the window's machine.
    machine_ = std::move(machine);
    repositoryLookupPool_.setMaxThreadCount(2);
    theme_.setInterfaceScale(appearanceSettings_.interfaceFontSizePixels,
                             appearanceSettings_.interfaceZoomPercent);
    atlasIndex_ = new AtlasIndex(this);
    connect(atlasIndex_, &AtlasIndex::changed, this, &MainWindow::populateSpotlight);
    if (machine_.isRemote())
        setupMachineAtlas();
    refreshAtlasIndex();
    mainSplit_->setObjectName(QStringLiteral("mainSplit"));
    editorSplit_->setObjectName(QStringLiteral("editorSplit"));

    tabs_->setDocumentMode(true);
    tabs_->setMovable(true);
    tabs_->setTabsClosable(true);
    tabs_->tabBar()->setContextMenuPolicy(Qt::CustomContextMenu);

    editorPane_ = new QWidget(editorSplit_);
    auto* editorPane = editorPane_;
    auto* centralLayout = new QVBoxLayout(editorPane);
    centralLayout->setContentsMargins(0, 0, 0, 0);
    centralLayout->setSpacing(0);
    documentSplit_ = new QSplitter(Qt::Horizontal, editorPane);
    documentSplit_->setObjectName(QStringLiteral("documentSplit"));
    documentSplit_->setChildrenCollapsible(false);
    documentSplit_->setHandleWidth(1);
    documentSplit_->addWidget(tabs_);
    centralLayout->addWidget(documentSplit_, 1);
    centralLayout->addWidget(findBar_);
    editorSplit_->setChildrenCollapsible(false);
    editorSplit_->setHandleWidth(1);
    editorSplit_->addWidget(editorPane);
    workspaceSplit_->setChildrenCollapsible(false);
    workspaceSplit_->setHandleWidth(1);
    workspaceSplit_->setMinimumSize(320, 240);
    connect(workspaceSplit_, &QSplitter::splitterMoved, this, [this] {
        navigationWidth_.remember(workspaceSplit_, explorer_);
        navigationWidth_.remember(workspaceSplit_, gitChanges_);
    });
    workspaceSplit_->addWidget(editorSplit_);
    mainSplit_->setChildrenCollapsible(false);
    mainSplit_->setHandleWidth(1);
    mainSplit_->addWidget(workspaceSplit_);
    mainSplit_->setStretchFactor(0, 1);
    auto* central = new QWidget(this);
    auto* shellLayout = new QHBoxLayout(central);
    shellLayout->setContentsMargins(0, 0, 0, 0);
    shellLayout->setSpacing(0);
    shellLayout->addWidget(activityBar_);
    auto* productSurface = new QWidget(central);
    productSurface->setObjectName(QStringLiteral("productSurface"));
    productSurface->setAttribute(Qt::WA_StyledBackground, true);
    productSurface->setStyleSheet(QStringLiteral("QWidget#productSurface { background: %1; }")
                                      .arg(theme_.palette().pageBackground));
    auto* productLayout = new QVBoxLayout(productSurface);
    productLayout->setContentsMargins(0, 0, 0, 0);
    productLayout->setSpacing(0);
    productBand_ = new TitleBand(TitleBand::Surface::Page, productSurface);
    productBand_->setObjectName(QStringLiteral("productTitleBand"));
    productBand_->hide();
    productLayout->addWidget(productBand_);
    productLayout->addWidget(mainSplit_, 1);
    shellLayout->addWidget(productSurface, 1);
    setCentralWidget(central);

    git_ = new GitService(this);
    gitSnapshot_ = git_->snapshot(); // Says when Git is missing, before any folder opens.
    createActions();
    if (ownFrame != nullptr)
        ownFrame->setupChrome();
    setupWindowChrome();
    activityBar_->applyZoom(theme_.interfaceZoomPercent());
    connect(activityBar_, &ActivityBar::repositoryRequested, this, &MainWindow::chooseFolder);
    connect(activityBar_, &ActivityBar::machineRequested, this, &MainWindow::selectMachine);
    connect(activityBar_, &ActivityBar::repositoryActivationRequested, this,
            [this](const QString& path) {
                // Open in this window; the sidebar spans repositories.
                if (gitPathForWindow(path) != activeSidebarRepository())
                    openFolder(path);
            });
    connect(activityBar_, &ActivityBar::newConversationRequested, this,
            [this](const QString& repositoryPath) {
                if (selectedMachineId_ != QStringLiteral("local")) {
                    setMachineWorkspaceVisible(true);
                    if (machines_->shown())
                        machines_->existingView()->startNewConversation(repositoryPath);
                    return;
                }
                // The action is offered on every repository; open another one in this window.
                // Without its worktree form, a machine starts the conversation in the
                // repository itself, not in the worktree on screen.
                const bool hasForm =
                    !machine_.isRemote() ||
                    (machineWorktreesUnavailableReason().isEmpty() &&
                     machineRepositories_.contains(machineRepositoryOf(repositoryPath)));
                const QString current = hasForm || agentWorkspace_ == nullptr
                                            ? activeSidebarRepository()
                                            : gitPathForWindow(agentWorkspace_->activePath());
                if (!repositoryPath.isEmpty() && gitPathForWindow(repositoryPath) != current)
                    openFolder(repositoryPath);
                setAgentWorkspaceVisible(true);
                startNewAgentConversation();
            });
    connect(activityBar_, &ActivityBar::conversationRequested, this,
            &MainWindow::openSidebarConversation);
    connect(activityBar_, &ActivityBar::conversationContextMenuRequested, this,
            [this](const QString& worktreePath, const QString& conversationId) {
                if (selectedMachineId_ != QStringLiteral("local")) {
                    showMachineConversationMenu(machines_, conversationId, this);
                    return;
                }
                ensureAgentWorkspace();
                showAgentConversationContextMenu(gitPathForWindow(worktreePath), conversationId);
            });
    connect(activityBar_->repositoryList(), &SidebarRepositoryList::selectionContextMenuRequested,
            this, &MainWindow::showSidebarSelectionMenu);
    connect(activityBar_, &ActivityBar::conversationRenameRequested, this,
            [this](const QString& worktreePath, const QString& conversationId) {
                if (selectedMachineId_ != QStringLiteral("local")) {
                    renameMachineConversation(machines_, conversationId, this);
                    return;
                }
                ensureAgentWorkspace();
                // Leave the double-click event before running the modal dialog.
                QMetaObject::invokeMethod(
                    this,
                    [this, path = gitPathForWindow(worktreePath), conversationId] {
                        renameAgentConversation(path, conversationId);
                    },
                    Qt::QueuedConnection);
            });
    connect(activityBar_, &ActivityBar::settingsRequested, this, &MainWindow::showSettings);
    setupTeams();
    setupAttention();
    setupRepositoryRemoval();
    setupSchedules();
    // The status bar shows only with the editor; elsewhere its messages show as the mock's
    // app-wide toasts, so the Agent Workspace, Worktrees and Settings still give feedback.
    connect(statusBar(), &QStatusBar::messageChanged, this, [this](const QString& message) {
        // "Ready" is the status bar's idle text, not something that happened: opening the
        // app in the Agent Workspace showed it as a toast.
        // Settings covers the status bar.
        if (!message.isEmpty() && (!statusBar()->isVisible() || settingsWorkspaceMode_) &&
            message != QStringLiteral("Ready"))
            // Neutral: a status message may be a failure, never shown as a success.
            faifo::Toast::showMessage(this, message, faifo::ToastTone::Neutral);
    });
    connect(activityBar_, &ActivityBar::settingsSectionRequested, this,
            &MainWindow::showSettingsSection);
    connect(activityBar_, &ActivityBar::updatesRequested, this, [this] {
        auto& updater = AppUpdater::instance();
        // A check would clear the failure the sidebar reports before anyone read it.
        if (updater.installsInApp() &&
            (!updater.errorText().isEmpty() || !updater.noticeText().isEmpty()))
            showUpdateSettings();
        else
            checkForUpdates();
    });
    const auto showPendingUpdate = [this] {
        using State = ActivityBar::UpdateState;
        auto& updater = AppUpdater::instance();
        // The same order as the Updates page.
        State state = State::Offered;
        QString reason;
        if (updater.installing()) {
            state = State::Installing;
            reason = updater.overdueText();
        } else if (reason = updater.errorText(); !reason.isEmpty())
            state = State::Failed;
        else if (reason = updater.waitingReason(); !reason.isEmpty())
            state = State::Waiting;
        else if (reason = updater.noticeText(); !reason.isEmpty())
            state = State::Cancelled;
        activityBar_->setPendingUpdate(updater.pendingVersion(), updater.pendingVersionDownloaded(),
                                       state, reason);
    };
    connect(&AppUpdater::instance(), &AppUpdater::pendingVersionChanged, activityBar_,
            showPendingUpdate);
    connect(&AppUpdater::instance(), &AppUpdater::stateChanged, activityBar_, showPendingUpdate);
    showPendingUpdate();
    connect(activityBar_, &ActivityBar::identityRequested, this,
            [this] { setRemoteWorkspaceVisible(true); });
    connect(activityBar_, &ActivityBar::connectionsCloseRequested, this,
            &MainWindow::closeConnections);
    connect(activityBar_, &ActivityBar::modeRequested, this, [this](const ActivityBar::Mode mode) {
        switch (mode) {
        case ActivityBar::Mode::Explorer:
            setExplorerVisible(true);
            break;
        case ActivityBar::Mode::Search:
            setSearchPanelVisible(true);
            break;
        case ActivityBar::Mode::SourceControl:
            setSourceControlVisible(true);
            break;
        case ActivityBar::Mode::AgentWorkspace:
            setAgentWorkspaceVisible(true);
            break;
        case ActivityBar::Mode::Atlas:
            setAtlasWorkspaceVisible(true);
            break;
        case ActivityBar::Mode::Remote:
            setRemoteWorkspaceVisible(true);
            break;
        case ActivityBar::Mode::Settings:
            showSettings();
            break;
        }
    });
    statusBar()->setSizeGripEnabled(false);
    statusBar()->setContentsMargins(sidebarInWindow_ ? 0 : activityBar_->width(), 0, 0, 0);
    connect(activityBar_, &ActivityBar::sidebarWidthChanged, this, [this](const int width) {
        statusBar()->setContentsMargins(sidebarShown() && !sidebarInWindow_ ? width : 0, 0, 0, 0);
    });
    statusBar()->showMessage(QStringLiteral("Ready"));
    gitButton_->setProperty("kvRole", QStringLiteral("statusGit"));
    gitButton_->setPopupMode(QToolButton::InstantPopup);
    // The status bar keeps Git status actions; switching worktrees stays in the Git menu.
    auto* statusGitMenu = new QMenu(this);
    statusGitMenu->setObjectName(QStringLiteral("statusGitMenu"));
    connect(statusGitMenu, &QMenu::aboutToShow, this, [this, statusGitMenu] {
        updateGitActions();
        git_->scheduleRefresh(0);
        statusGitMenu->clear();
        for (QAction* action : gitMenu_->actions()) {
            if (action != worktreeMenu_->menuAction()) {
                statusGitMenu->addAction(action);
            }
        }
        const auto actions = statusGitMenu->actions();
        if (!actions.isEmpty() && actions.last()->isSeparator()) {
            statusGitMenu->removeAction(actions.last());
        }
    });
    gitButton_->setMenu(statusGitMenu);
    gitButton_->setToolTip(QStringLiteral("Git repository"));
    gitButton_->setAccessibleName(QStringLiteral("Git repository"));
    gitButton_->hide();
    statusBar()->addPermanentWidget(gitButton_);
    for (QLabel* label : {documentStateLabel_, cursorPositionLabel_}) {
        label->setProperty("kvRole", QStringLiteral("status"));
        statusBar()->addPermanentWidget(label);
    }
    const auto addStatusButton = [this](QMenu* menu, const QString& accessibleName) {
        auto* button = new QToolButton(this);
        button->setProperty("kvRole", QStringLiteral("statusButton"));
        button->setPopupMode(QToolButton::InstantPopup);
        button->setMenu(menu);
        button->setToolTip(accessibleName);
        button->setAccessibleName(accessibleName);
        statusBar()->addPermanentWidget(button);
        return button;
    };
    format_->addStatusButtons(addStatusButton);

    connect(tabs_, &QTabWidget::tabCloseRequested, this,
            [this](const int index) { closeTab(index); });
    connect(tabs_->tabBar(), &QTabBar::customContextMenuRequested, this,
            &MainWindow::showTabContextMenu);
    connect(tabs_, &QTabWidget::currentChanged, this, [this] {
        // Switching tabs targets the tab editor, so the newly current tab is activated.
        splitFocused_ = false;
        updateAtlasActivity();
        activateCurrentTab();
        rememberActiveFileForWorktree();
        updateEditorActions();
        updateDocumentState();
        updateGitActions();
        updateMarkdownPreview();
        trackNavigation(currentEditor());
        if (findBar_->isVisible() && highlightTimer_ != nullptr) {
            highlightTimer_->start();
        }
    });
    connect(findBar_, &FindReplaceBar::findRequested, this, &MainWindow::findNext);
    connect(findBar_, &FindReplaceBar::replaceRequested, this, &MainWindow::replaceCurrentMatch);
    connect(findBar_, &FindReplaceBar::replaceAllRequested, this, &MainWindow::replaceAllMatches);
    connect(findBar_, &FindReplaceBar::closeRequested, this, [this] {
        highlightTimer_->stop();
        clearMatchHighlights();
        if (auto* editor = currentEditor()) {
            editor->setFocus();
        }
    });

    // Debounce match highlighting so typing a query never rescans on every key.
    highlightTimer_ = new QTimer(this);
    highlightTimer_->setSingleShot(true);
    highlightTimer_->setInterval(200);
    connect(highlightTimer_, &QTimer::timeout, this, [this] { refreshMatchHighlights(); });
    connect(findBar_, &FindReplaceBar::queryChanged, highlightTimer_, qOverload<>(&QTimer::start));
    connect(findBar_, &FindReplaceBar::searchOptionsChanged, this, [this] {
        if (auto* editor = currentEditor()) {
            if (!findBar_->inSelection()) {
                editor->clearSearchScope();
            } else if (!editor->hasSearchScope()) {
                editor->setSearchScopeToSelection();
            }
        }
        highlightTimer_->start();
    });
    connect(QApplication::clipboard(), &QClipboard::dataChanged, this,
            &MainWindow::updateEditorActions);
    // Editing commands follow whichever editor view the user focused last.
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget* old, QWidget* now) {
        // Entering or leaving an agent workspace changes who takes the editing commands.
        if (agentWorkspaceContaining(old) != nullptr || agentWorkspaceContaining(now) != nullptr)
            updateEditorActions();
        if (now == nullptr || splitPane_ == nullptr) {
            return;
        }
        if (now == splitPane_ || splitPane_->isAncestorOf(now)) {
            splitFocused_ = true;
        } else if (now == tabs_ || tabs_->isAncestorOf(now)) {
            splitFocused_ = false;
        } else {
            return;
        }
        updateEditorActions();
        updateDocumentState();
    });

    connect(&theme_, &ThemeManager::themeChanged, this, [this, productSurface] {
        activityBar_->applyZoom(theme_.interfaceZoomPercent());
        productSurface->setStyleSheet(QStringLiteral("QWidget#productSurface { background: %1; }")
                                          .arg(theme_.palette().pageBackground));
        applyThemeToEditors();
    });
    connect(git_, &GitService::snapshotChanged, this, &MainWindow::updateGitSnapshot);
    connect(git_, &GitService::worktreesChanged, this, &MainWindow::updateWorktrees);
    connect(git_, &GitService::diffReady, this,
            [this](const QString& path, const GitDiffMode mode, const QString& diff,
                   const QString& error) {
                machineDiff_.reset();
                const bool fromAgent = agentDiffRequests_.remove(gitPathForWindow(path));
                if (!error.isEmpty()) {
                    // Routine (outside the repository, git stderr): no modal dialog.
                    statusBar()->showMessage(
                        QStringLiteral("Unable to show Git diff: %1").arg(error), 6000);
                } else if (diff.isEmpty() && fromAgent && !machine_.isRemote() &&
                           QFileInfo(path).isFile()) {
                    openFile(path);
                } else if (diff.isEmpty() && fromAgent && machine_.isRemote()) {
                    // The same for a machine's file, once this answer is handled: opening asks
                    // the machine and waits.
                    QTimer::singleShot(0, this, [this, path] { openMachineFile(path, 0, true); });
                } else if (diff.isEmpty()) {
                    statusBar()->showMessage(QStringLiteral("No changes for this file."), 3000);
                } else {
                    showDiff(path, mode, diff);
                }
            });
    connect(git_, &GitService::errorOccurred, this, [this](const QString& error) {
        refreshAgentWorktrees();
        if (!error.isEmpty()) {
            statusBar()->showMessage(error, 4000);
        }
    });
    // Qt reports the application as active before it tells the newly focused window. A machine's
    // files are asked about in an event loop, which could delete that window under Qt, so the
    // tabs wait until the focus change is over.
    openFilesTimer_ = new QTimer(this);
    openFilesTimer_->setSingleShot(true);
    openFilesTimer_->setInterval(0);
    connect(openFilesTimer_, &QTimer::timeout, this, &MainWindow::refreshOpenFiles);
    connect(qApp, &QApplication::applicationStateChanged, this,
            [this](const Qt::ApplicationState state) {
                if (state == Qt::ApplicationActive) {
                    openFilesTimer_->start();
                    git_->scheduleRefresh(0);
                    refreshAgentWorktrees();
                }
            });

    createNewDocument();
    updateEditorActions();
    // The sidebar lists every repository's conversations in every mode. A window that opens in
    // the editor still loads them; the agent pane stays hidden until it is opened.
    QTimer::singleShot(0, this, [this] { ensureAgentSessions(); });
    if (qEnvironmentVariableIsSet("FAIFOCODE_OPEN_REMOTE_WORKSPACE")) {
        QTimer::singleShot(0, this, [this] { setRemoteWorkspaceVisible(true); });
    }
    if (machine_.isRemote())
        setupMachineWindow();
}

MainWindow::~MainWindow() {
    workbenches().removeOne(this);
    leaveAttention();
    // The daemon client goes with the child objects, and the feed then reports it gone.
    if (pullRequestFeed_ != nullptr)
        disconnect(pullRequestFeed_, nullptr, this, nullptr);
    // Stop the file index and workspace search workers first: they post results back to
    // this window, so they must finish before anything else is torn down.
    cancelWorkspaceSearch();
    if (machineFileList_ != nullptr) {
        machineFileList_->cancel();
    }
    if (symbolIndexCancelled_ != nullptr) {
        symbolIndexCancelled_->store(true);
    }
    if (symbolIndexThread_ != nullptr) {
        symbolIndexThread_->wait();
    }
    if (workspaceIndexCancelled_ != nullptr) {
        workspaceIndexCancelled_->store(true);
    }
    if (workspaceIndexThread_ != nullptr) {
        workspaceIndexThread_->wait();
    }
    // Child services can still be probing Git when the window closes. Stop
    // them while the event application and their owners are alive; QObject's
    // later child teardown must not destroy a running process.
    for (auto* process : findChildren<QProcess*>()) {
        if (process->state() == QProcess::NotRunning)
            continue;
        process->terminate();
        if (!process->waitForFinished(250)) {
            process->kill();
            process->waitForFinished();
        }
    }
    repositoryLookupPool_.clear();
    repositoryLookupPool_.waitForDone();
}

void MainWindow::openFile(const QString& filePath) {
    setSettingsWorkspaceVisible(false);
    if (atlasWorkspaceMode_)
        setExplorerVisible(true);
    if (showAgentFile(filePath))
        return;
    // ADR 0144 phase 3: a machine's paths are only cleaned, never resolved on This Mac.
    const auto windowPath = [this](const QString& path) {
        return machine_.isRemote() ? QDir::cleanPath(path) : normalizedPath(path);
    };
    const QString absolutePath = windowPath(filePath);
    if (opensAsImage(absolutePath) && openImageTab(absolutePath))
        return;
    for (int index = 0; index < tabs_->count(); ++index) {
        auto* existing = qobject_cast<EditorWidget*>(tabs_->widget(index));
        if (existing != nullptr && !existing->document().isUntitled() &&
            windowPath(existing->document().filePath()) == absolutePath) {
            const auto refreshed = existing->refreshFromDisk();
            if (!refreshed.ok)
                QMessageBox::warning(host_->dialogParent(),
                                     QStringLiteral("Unable to refresh file"), refreshed.error);
            tabs_->setCurrentIndex(index);
            return;
        }
    }

    EditorWidget* initialEditor = nullptr;
    if (tabs_->count() == 1) {
        auto* candidate = qobject_cast<EditorWidget*>(tabs_->widget(0));
        if (candidate != nullptr && candidate->document().isUntitled() &&
            !candidate->document().isModified()) {
            initialEditor = candidate;
        }
    }

    auto* editor = createEditor();
    const auto result = editor->loadFile(absolutePath);
    if (!result.ok) {
        QMessageBox::critical(host_->dialogParent(), QStringLiteral("Unable to open file"),
                              result.error);
        editor->deleteLater();
        return;
    }

    if (initialEditor != nullptr) {
        tabs_->removeTab(tabs_->indexOf(initialEditor));
        initialEditor->deleteLater();
    }

    editor->applyColorScheme(theme_.colorScheme());
    const int index = tabs_->addTab(editor, editor->document().displayName());
    configureTabCloseButton(index, editor);
    tabs_->setCurrentIndex(index);
    if (!machine_.isRemote())
        rememberRecentFile(absolutePath);
    if (editor->isLargeFileMode()) {
        statusBar()->showMessage(
            QStringLiteral("Large file mode: syntax highlighting and undo are disabled"), 5000);
    }
}

// An image opens read-only in its own tab rather than as text.
bool MainWindow::openImageTab(const QString& absolutePath) {
    if (auto* existing = ImageView::findIn(tabs_, absolutePath)) {
        tabs_->setCurrentWidget(existing);
        reloadImageView(existing);
        return true;
    }
    bool openAsText = false;
    auto* view = loadImageView(absolutePath, &openAsText);
    if (view == nullptr)
        return !openAsText;
    if (tabs_->count() == 1) {
        auto* initial = qobject_cast<EditorWidget*>(tabs_->widget(0));
        if (initial != nullptr && initial->document().isUntitled() &&
            !initial->document().isModified()) {
            tabs_->removeTab(0);
            initial->deleteLater();
        }
    }
    const int index = tabs_->addTab(view, view->displayName());
    tabs_->setTabToolTip(index, absolutePath);
    configureTabCloseButton(index, view, view->displayName());
    tabs_->setCurrentIndex(index);
    if (!machine_.isRemote())
        rememberRecentFile(absolutePath);
    return true;
}

void MainWindow::openFolder(const QString& folderPath) {
    openWorkspaceFolder(folderPath, !restoringWorkspaceState_);
}

void MainWindow::openWorkspaceFolder(const QString& folderPath, const bool explicitlyOpened) {
    if (machine_.isRemote()) {
        // ADR 0144: a folder on the machine. Its conversations open here and its Files read the
        // machine, as do Source Control and Atlas; nothing of it is resolved on This Mac or
        // remembered among This Mac's recent folders.
        Q_UNUSED(explicitlyOpened)
        workspaceRoot_ = QDir::cleanPath(folderPath);
        repositoryDisplayRoot_ = machineRepositoryByWorktree_.value(workspaceRoot_, workspaceRoot_);
        fileContextRoot_.clear();
        forgetMachineDiff();
        resetMachineSearch();
        git_->setWorkspacePath(workspaceRoot_);
        if (explorer_ != nullptr)
            explorer_->setRootPath(workspaceRoot_);
        scheduleSidebarRefresh(true);
        ensureAgentWorkspace();
        syncAgentWorkspaceContext(true);
        host_->setTitle(this, QStringLiteral("%1 — %2 — FaifoCode")
                                  .arg(QFileInfo(workspaceRoot_).fileName(), machine_.name));
        refreshAtlasIndex();
        return;
    }
    const QFileInfo folder(folderPath);
    if (!folder.isDir()) {
        QMessageBox::critical(host_->dialogParent(), QStringLiteral("Unable to open folder"),
                              QStringLiteral("The selected path is not a folder."));
        return;
    }

    rememberActiveFileForWorktree();
    workspaceRoot_ = normalizedPath(folder.absoluteFilePath());
    fileContextRoot_.clear();
    const QString cachedRepositoryRoot = RepositoryRouter::cachedRepositoryRoot(workspaceRoot_);
    repositoryDisplayRoot_ = cachedRepositoryRoot.isEmpty() ? workspaceRoot_ : cachedRepositoryRoot;
    rememberRecentFolder(workspaceRoot_);
    if (explicitlyOpened)
        restoreSidebarRepository(workspaceRoot_);
    scheduleSidebarRefresh(true);
    workspaceFilesIndexedAt_ = 0;
    const bool keepAgentWorkspace = agentWorkspaceMode_;
    auto* explorer = ensureExplorer();
    explorer->setRootPath(workspaceRoot_);
    git_->setWorkspacePath(workspaceRoot_);
    if (keepAgentWorkspace) {
        ensureAgentWorkspace();
        explorer->hide();
    } else {
        setExplorerVisible(true);
    }
    // Activating the conversation may move Files and Source Control to its execution
    // worktree, so it runs after the folder's own Git path is set and wins over it.
    syncAgentWorkspaceContext(keepAgentWorkspace);
    host_->setTitle(this, QStringLiteral("%1 — FaifoCode").arg(folder.fileName()));
    statusBar()->showMessage(QStringLiteral("Opened %1").arg(workspaceRoot_), 2500);
    if (!suppressWorkspaceRestore_ && !restoringWorkspaceState_) {
        restoreWorkspaceState();
    }
    emit repositoryOpened(workspaceRoot_);
    refreshAtlasIndex();
}

void MainWindow::setShellMode(const ActivityBar::Mode mode) {
    if (compactConversationWindow_ && mode != ActivityBar::Mode::AgentWorkspace)
        setCompactConversationWindow(false);
    if (mode != ActivityBar::Mode::Search)
        hideSearchPanel();
    if (mode != ActivityBar::Mode::Settings)
        hideUtilityWorkspaces();
    shellMode_ = mode;
    host_->setMode(this, mode);
    // Search keeps the editor on screen, so its encoding/EOL/language controls stay reachable.
    const bool explorerStatus =
        mode == ActivityBar::Mode::Explorer || mode == ActivityBar::Mode::Search;
    statusBar()->setVisible(explorerStatus);
    applySidebarVisibility();
}

bool MainWindow::restoreLastWorkspace() {
    if (machine_.isRemote())
        return false;
    const QString path = QSettings().value(QStringLiteral("workspace/lastRoot")).toString();
    if (path.isEmpty() || !QFileInfo(path).isDir()) {
        return false;
    }
    openWorkspaceFolder(path, false);
    return true;
}

bool MainWindow::confirmDocumentsBeforeQuit() {
    for (int index = 0; index < tabs_->count(); ++index) {
        auto* editor = qobject_cast<EditorWidget*>(tabs_->widget(index));
        if (editor != nullptr && !maybeCloseEditor(editor))
            return false;
    }
    if (agentDetailTabs_ != nullptr) {
        for (int index = 0; index < agentDetailTabs_->count(); ++index) {
            auto* editor = qobject_cast<EditorWidget*>(agentDetailTabs_->widget(index));
            if (editor != nullptr && !maybeCloseEditor(editor))
                return false;
        }
    }
    saveWorkspaceState();
    return true;
}

QList<MainWindow*>& MainWindow::workbenches() {
    static QList<MainWindow*> all;
    return all;
}

QList<MainWindow*> MainWindow::all() { return workbenches(); }

MainWindow* MainWindow::containing(QWidget* widget) {
    for (; widget != nullptr; widget = widget->parentWidget())
        if (auto* workbench = qobject_cast<MainWindow*>(widget))
            return workbench;
    return nullptr;
}

void MainWindow::bringToFront() { host_->show(this); }

void MainWindow::ask(std::function<void()> question) { host_->ask(this, std::move(question)); }

void MainWindow::frontChanged(const bool inFront) {
    if (inFront)
        applySidebarVisibility();
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (confirmDocumentsBeforeQuit())
        event->accept();
    else
        event->ignore();
}

} // namespace faifocode
