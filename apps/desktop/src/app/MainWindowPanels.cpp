#include "app/MachineTerminals.h"
#include "app/MainWindow.h"
#include "app/RepositoryRouter.h"
#include "app/SpotlightDialog.h"
#include "app/WorkbenchHost.h"
#include "atlas/AtlasTab.h"
#include "browser/BrowserPageView.h"
#include "browser/BrowserTabs.h"
#include "workspace/AtlasIndex.h"

#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/CodexRateLimits.h"
#include "app/SettingsDialog.h"
#include "editor/EditorWidget.h"
#include "editor/ImageView.h"
#include "git/GitChangesPanel.h"
#include "git/GitDiffView.h"
#include "git/GitService.h"
#include "preview/MarkdownPreviewPane.h"
#include "terminal/TerminalPanel.h"
#include "ui/FindReplaceBar.h"
#include "ui/Theme.h"
#include "workspace/ActivityBar.h"
#include "workspace/ExplorerPanel.h"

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
#include <QSettings>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>

namespace faifocode {

MarkdownPreviewPane* MainWindow::ensureMarkdownPreview() {
    if (markdownPreview_ != nullptr) {
        return markdownPreview_;
    }

    markdownPreview_ = new MarkdownPreviewPane(editorSplit_);
    markdownPreview_->setTypography(appearanceSettings_.preview.fontSizePixels,
                                    appearanceSettings_.preview.lineHeightPixels);
    editorSplit_->addWidget(markdownPreview_);
    editorSplit_->setStretchFactor(0, 1);
    editorSplit_->setStretchFactor(1, 1);
    connect(markdownPreview_, &MarkdownPreviewPane::closeRequested, this,
            [this] { setMarkdownPreviewVisible(false); });
    connect(markdownPreview_, &MarkdownPreviewPane::fileOpenRequested, this, &MainWindow::openFile);
    connect(markdownPreview_, &MarkdownPreviewPane::statusMessageRequested, this,
            [this](const QString& message) { statusBar()->showMessage(message, 7000); });
    return markdownPreview_;
}

void MainWindow::setMarkdownPreviewVisible(const bool visible) {
    if (auto* editor = currentEditor())
        editor->setMarkdownPreviewVisible(visible);
    updateMarkdownPreview();
}

void MainWindow::updateMarkdownPreview() {
    auto* editor = currentEditor();
    const QSignalBlocker blocker(markdownPreviewAction_);
    markdownPreviewAction_->setChecked(editor && editor->isMarkdownPreviewVisible());
    if (editor)
        editor->setPreviewTypography(appearanceSettings_.preview.fontSizePixels,
                                     appearanceSettings_.preview.lineHeightPixels);
}

void MainWindow::applyTerminalTypography(TerminalPanel* terminal) {
    if (terminal == nullptr)
        return;
    const int fontSize = appearanceSettings_.terminal.fontSizePixels;
    terminal->setTypography(fontSize, appearanceSettings_.terminal.lineHeightPixels,
                            appearanceSettings_.terminalFontFamily);
    // The product theme owns the global interface font. A local rule keeps the
    // independently configurable terminal font from inheriting that size.
    terminal->setStyleSheet(
        QStringLiteral("QAbstractScrollArea[kvRole=\"terminalView\"] { font-size: %1px; }")
            .arg(fontSize));
}

TerminalPanel* MainWindow::ensureTerminal() {
    if (terminal_ != nullptr) {
        return terminal_;
    }

    terminal_ = new TerminalPanel(mainSplit_, machineTerminals_ != nullptr
                                                  ? machineTerminals_->backends()
                                                  : TerminalPanel::BackendFactory{});
    terminal_->applyColorScheme(theme_.colorScheme());
    applyTerminalTypography(terminal_);
    offerTerminalText(terminal_);
    mainSplit_->addWidget(terminal_);
    mainSplit_->setStretchFactor(mainSplit_->indexOf(workspaceSplit_), 1);
    mainSplit_->setStretchFactor(mainSplit_->indexOf(terminal_), 0);
    connect(terminal_, &TerminalPanel::closeRequested, this, [this] { setTerminalVisible(false); });
    connect(terminal_, &TerminalPanel::statusMessageRequested, this,
            [this](const QString& message) { statusBar()->showMessage(message, 5000); });
    connect(terminal_, &TerminalPanel::fileLinkActivated, this,
            [this](const QString& path, const int line) {
                openResolvedTranscriptFile(path, line, false);
            });
    return terminal_;
}

void MainWindow::placeFindBar() {
    QWidget* host =
        agentWorkspaceMode_ && agentDetailPane_ != nullptr ? agentDetailPane_ : editorPane_;
    if (findBar_->parentWidget() == host)
        return;
    const bool visible = findBar_->isVisibleTo(findBar_->parentWidget());
    host->layout()->addWidget(findBar_);
    findBar_->setVisible(visible);
}

QTabWidget* MainWindow::ensureAgentDetailTabs() {
    // Every opener comes here, so opening content shows a hidden pane again.
    agentDetailPaneHidden_ = false;
    if (agentDetailTabs_ != nullptr) {
        return agentDetailTabs_;
    }

    agentDetailPane_ = new QWidget(workspaceSplit_);
    agentDetailPane_->setObjectName(QStringLiteral("agentDetailPane"));
    auto* paneLayout = new QVBoxLayout(agentDetailPane_);
    paneLayout->setContentsMargins(0, 0, 0, 0);
    paneLayout->setSpacing(0);
    agentDetailTabs_ = new QTabWidget(agentDetailPane_);
    paneLayout->addWidget(agentDetailTabs_, 1);
    agentDetailTabs_->setObjectName(QStringLiteral("agentDetailTabs"));
    agentDetailTabs_->setProperty("kvRole", QStringLiteral("agentDetailTabs"));
    agentDetailTabs_->setDocumentMode(true);
    agentDetailTabs_->setMovable(true);
    agentDetailTabs_->setTabsClosable(true);
    agentDetailTabs_->tabBar()->setContextMenuPolicy(Qt::CustomContextMenu);
    agentDetailPane_->hide();
    // An explicit minimum lets the splitter go below the tabs' content hint (a diff's toolbar).
    agentDetailPane_->setMinimumWidth(240);
    workspaceSplit_->addWidget(agentDetailPane_);
    connect(workspaceSplit_, &QSplitter::splitterMoved, this, [this] {
        // The share is the Chat view's; Editor and Git lay their columns out themselves.
        if (agentDetailPane_ == nullptr || !agentDetailPane_->isVisible() ||
            conversationViewShown_ != conversation_view::View::Chat)
            return;
        const int total = agentDetailPane_->width() + agentWorkspace_->width();
        if (total > 0)
            agentDetailPaneShare_ = double(agentDetailPane_->width()) / total;
    });
    workspaceSplit_->setStretchFactor(workspaceSplit_->indexOf(agentWorkspace_), 1);
    workspaceSplit_->setStretchFactor(workspaceSplit_->indexOf(agentDetailPane_), 1);
    connect(agentDetailTabs_, &QTabWidget::tabCloseRequested, this,
            &MainWindow::closeAgentDetailTab);
    connect(agentDetailTabs_->tabBar(), &QTabBar::customContextMenuRequested, this,
            &MainWindow::showAgentDetailTabContextMenu);
    connect(agentDetailTabs_, &QTabWidget::currentChanged, this,
            [this] { updateAgentDetailTabs(); });
    installAgentDetailActions();
    return agentDetailTabs_;
}

TerminalPanel* MainWindow::openAgentTerminalTab(const QString& directory,
                                                const QString& terminalId) {
    const QString root = !directory.isEmpty()        ? directory
                         : !workspaceRoot_.isEmpty() ? workspaceRoot_
                                                     : QDir::homePath();
    auto* detailTabs = ensureAgentDetailTabs();
    auto* terminal = new TerminalPanel(detailTabs, machineTerminals_ != nullptr
                                                       ? machineTerminals_->backends(terminalId)
                                                       : TerminalPanel::BackendFactory{});
    // The detail tab is the terminal's tab, so the panel's own tab bar would be a second one.
    terminal->setSingleSession(true);
    terminal->applyColorScheme(theme_.colorScheme());
    applyTerminalTypography(terminal);
    offerTerminalText(terminal);
    terminal->start(root);
    connect(terminal, &TerminalPanel::closeRequested, this, [this, terminal] {
        if (agentDetailTabs_ == nullptr) {
            return;
        }
        const int index = agentDetailTabs_->indexOf(terminal);
        if (index >= 0) {
            closeAgentDetailTab(index);
        }
    });
    connect(terminal, &TerminalPanel::statusMessageRequested, this,
            [this](const QString& message) { statusBar()->showMessage(message, 5000); });
    connect(terminal, &TerminalPanel::fileLinkActivated, this,
            [this](const QString& path, const int line) {
                openResolvedTranscriptFile(path, line, false);
            });

    const int index =
        detailTabs->addTab(terminal, QStringLiteral("Terminal %1").arg(++agentTerminalSerial_));
    detailTabs->setTabToolTip(index, root);
    detailTabs->setCurrentIndex(index);
    updateAgentDetailTabs();
    terminal->focusTerminal();
    return terminal;
}

void MainWindow::closeAgentDetailTab(const int index) {
    if (agentDetailTabs_ == nullptr || index < 0 || index >= agentDetailTabs_->count()) {
        return;
    }
    auto* tab = agentDetailTabs_->widget(index);
    if (auto* editor = qobject_cast<EditorWidget*>(tab);
        editor != nullptr && !maybeCloseEditor(editor)) {
        return;
    }
    // A shell of another machine would go on without its tab.
    if (auto* terminal = qobject_cast<TerminalPanel*>(tab))
        terminal->stop();
    if (auto* page = qobject_cast<browser::BrowserPageView*>(tab); page && browserTabs_)
        browserTabs_->closedByUser(page);
    agentDetailTabs_->removeTab(index);
    tab->deleteLater();
    updateAgentDetailTabs();
    if (agentDetailTabs_->count() == 0 && agentWorkspace_ != nullptr) {
        agentWorkspace_->focusPrompt();
    }
}

void MainWindow::closeOtherAgentDetailTabs(const int keepIndex) {
    if (agentDetailTabs_ == nullptr) {
        return;
    }
    auto* keepTab = agentDetailTabs_->widget(keepIndex);
    if (keepTab == nullptr) {
        return;
    }

    agentDetailTabs_->setCurrentWidget(keepTab);
    for (int index = agentDetailTabs_->count() - 1; index >= 0; --index) {
        auto* tab = agentDetailTabs_->widget(index);
        if (tab == keepTab) {
            continue;
        }
        closeAgentDetailTab(index);
        if (agentDetailTabs_->indexOf(tab) >= 0) {
            return;
        }
    }
}

void MainWindow::closeAllAgentDetailTabs() {
    if (agentDetailTabs_ == nullptr) {
        return;
    }
    for (int index = agentDetailTabs_->count() - 1; index >= 0; --index) {
        auto* tab = agentDetailTabs_->widget(index);
        closeAgentDetailTab(index);
        if (agentDetailTabs_->indexOf(tab) >= 0) {
            return;
        }
    }
}

void MainWindow::showAgentDetailTabContextMenu(const QPoint& position) {
    if (agentDetailTabs_ == nullptr) {
        return;
    }
    auto* tab = agentDetailTabs_->widget(agentDetailTabs_->tabBar()->tabAt(position));
    if (tab == nullptr) {
        return;
    }

    auto* menu = new QMenu(this);
    menu->setObjectName(QStringLiteral("agentDetailTabContextMenu"));
    menu->setAttribute(Qt::WA_DeleteOnClose);
    auto* closeAction = menu->addAction(QStringLiteral("Close"));
    auto* closeOthersAction = menu->addAction(QStringLiteral("Close Other Tabs"));
    auto* closeAllAction = menu->addAction(QStringLiteral("Close All Tabs"));
    closeOthersAction->setEnabled(agentDetailTabs_->count() > 1);

    connect(closeAction, &QAction::triggered, this, [this, tab] {
        if (agentDetailTabs_ != nullptr) {
            closeAgentDetailTab(agentDetailTabs_->indexOf(tab));
        }
    });
    connect(closeOthersAction, &QAction::triggered, this, [this, tab] {
        if (agentDetailTabs_ != nullptr) {
            closeOtherAgentDetailTabs(agentDetailTabs_->indexOf(tab));
        }
    });
    connect(closeAllAction, &QAction::triggered, this, &MainWindow::closeAllAgentDetailTabs);
    for (QAction* action : {closeAction, closeOthersAction, closeAllAction}) {
        connect(action, &QAction::triggered, menu, &QMenu::close);
    }
    menu->popup(agentDetailTabs_->tabBar()->mapToGlobal(position));
}

void MainWindow::updateAgentDetailTabs() {
    updateAtlasActivity();
    if (browserTabs_ != nullptr)
        browserTabs_->refreshLater();
    if (agentDetailTabs_ == nullptr) {
        return;
    }
    const bool hasTabs =
        agentDetailTabs_->count() > 0 && !compactConversationWindow_ && !agentDetailPaneHidden_;
    // The Editor and Git views keep their middle, even without a tab.
    const bool sideView =
        agentWorkspaceMode_ && conversationViewShown_ != conversation_view::View::Chat;
    const bool shown = agentWorkspaceMode_ && (hasTabs || sideView);
    agentDetailPane_->setVisible(shown);
    if (agentWorkspace_ != nullptr)
        agentWorkspace_->setDetailsOpen(shown);
    // Laid out only when the pane appears or leaves: switching or refreshing its tabs keeps the
    // width the user dragged to. It opens at 45% of the workspace, the transcript at 55%.
    if (sideView) {
        layoutConversationView();
    } else if (agentWorkspaceMode_ && agentWorkspace_ != nullptr &&
               shown != agentDetailPaneShown_) {
        QList<int> sizes(workspaceSplit_->count(), 0);
        const int width = qMax(800, workspaceSplit_->width());
        const int detail = hasTabs ? qRound(width * agentDetailPaneShare_) : 0;
        sizes[workspaceSplit_->indexOf(agentWorkspace_)] = width - detail;
        if (hasTabs) {
            sizes[workspaceSplit_->indexOf(agentDetailPane_)] = detail;
        }
        workspaceSplit_->setSizes(sizes);
    }
    agentDetailPaneShown_ = shown;

    bool terminalSelected = false;
    if (hasTabs) {
        terminalSelected =
            qobject_cast<TerminalPanel*>(agentDetailTabs_->currentWidget()) != nullptr;
    }
    const QSignalBlocker blocker(terminalAction_);
    terminalAction_->setChecked(agentWorkspaceMode_ && terminalSelected);
    activateCurrentTab();
    updateEditorActions();
    updateDocumentState();
    trackNavigation(currentEditor());
}

bool MainWindow::showAgentFile(const QString& filePath) {
    if (!agentWorkspaceMode_) {
        return false;
    }

    if (compactConversationWindow_)
        setCompactConversationWindow(false);
    auto* detailTabs = ensureAgentDetailTabs();
    const QString absolutePath = gitPathForWindow(filePath);
    bool openAsText = false;
    if (opensAsImage(absolutePath)) {
        auto* existing = ImageView::findIn(detailTabs, absolutePath);
        auto* view = existing ? existing : loadImageView(absolutePath, &openAsText);
        if (view == nullptr && !openAsText)
            return true;
        if (existing) {
            detailTabs->setCurrentWidget(existing);
            reloadImageView(existing);
        } else if (view) {
            const int index = detailTabs->addTab(view, view->displayName());
            detailTabs->setTabToolTip(index, absolutePath);
            detailTabs->setCurrentIndex(index);
            statusBar()->showMessage(QStringLiteral("Opened %1").arg(absolutePath), 2000);
        }
        updateAgentDetailTabs();
        if (!openAsText)
            return true;
    }
    for (int index = 0; index < detailTabs->count(); ++index) {
        auto* existing = qobject_cast<EditorWidget*>(detailTabs->widget(index));
        if (existing != nullptr && !existing->document().isUntitled() &&
            gitPathForWindow(existing->document().filePath()) == absolutePath) {
            const auto refreshed = existing->refreshFromDisk();
            if (!refreshed.ok)
                QMessageBox::warning(host_->dialogParent(),
                                     QStringLiteral("Unable to refresh file"), refreshed.error);
            detailTabs->setCurrentIndex(index);
            updateAgentDetailTabs();
            return true;
        }
    }

    auto* editor = createEditor();
    const auto result = editor->loadFile(absolutePath);
    if (!result.ok) {
        QMessageBox::critical(host_->dialogParent(), QStringLiteral("Unable to open file"),
                              result.error);
        editor->deleteLater();
        return true;
    }

    editor->applyColorScheme(theme_.colorScheme());
    const int index = detailTabs->addTab(editor, editor->document().displayName());
    detailTabs->setTabToolTip(index, absolutePath);
    detailTabs->setCurrentIndex(index);
    updateAgentDetailTabs();
    statusBar()->showMessage(QStringLiteral("Opened %1").arg(absolutePath), 2000);
    return true;
}

bool MainWindow::showAgentDiff(const QString& filePath, const GitDiffMode mode,
                               const QString& diff) {
    if (!agentWorkspaceMode_) {
        return false;
    }
    auto* detailTabs = ensureAgentDetailTabs();
    const QString absolutePath = gitPathForWindow(filePath);
    for (int index = 0; index < detailTabs->count(); ++index) {
        auto* existing = qobject_cast<GitDiffView*>(detailTabs->widget(index));
        if (existing != nullptr && gitPathForWindow(existing->filePath()) == absolutePath &&
            existing->mode() == mode) {
            existing->setDiff(absolutePath, mode, diff, theme_.palette());
            existing->applyColorScheme(theme_.colorScheme());
            detailTabs->setCurrentIndex(index);
            updateAgentDetailTabs();
            statusBar()->showMessage(QStringLiteral("Updated Git diff"), 2000);
            return true;
        }
    }

    auto* diffView = new GitDiffView(detailTabs);
    diffView->setRemoteFile(machine_.isRemote());
    diffView->applyEditorSettings(appearanceSettings_.editor);
    diffView->setDiff(absolutePath, mode, diff, theme_.palette());
    diffView->applyColorScheme(theme_.colorScheme());
    connect(diffView, &GitDiffView::openFileRequested, this,
            machine_.isRemote() ? &MainWindow::openFileInEditorView : &MainWindow::openFile);
    connect(diffView, &GitDiffView::refreshRequested, this,
            [this](const QString& path, const GitDiffMode requestedMode) {
                requestFileDiff(path, requestedMode);
            });

    const QString displayName = QStringLiteral("%1 Diff").arg(QFileInfo(absolutePath).fileName());
    const int index = detailTabs->addTab(diffView, displayName);
    detailTabs->setTabToolTip(index, absolutePath);
    detailTabs->setCurrentIndex(index);
    updateAgentDetailTabs();
    statusBar()->showMessage(QStringLiteral("Opened Git diff"), 2000);
    return true;
}

void MainWindow::typeInTerminal(const QString& command) {
    // The commands set up This Mac.
    if (refuseOnMachine(tr("Typing this command in the terminal")))
        return;
    // Beside the conversation in Agent Workspace, below the page elsewhere. The command is typed,
    // never run: the user presses Return.
    // Settings covers the window, so it closes first.
    setSettingsWorkspaceVisible(false);
    TerminalPanel* panel = nullptr;
    if (agentWorkspaceMode_) {
        panel = openAgentTerminalTab();
    } else {
        setTerminalVisible(true);
        if (terminal_ == nullptr)
            return;
        terminal_->typeTextInNewTab(command);
        terminal_->focusTerminal();
        return;
    }
    if (panel == nullptr)
        return;
    panel->typeText(command);
    panel->focusTerminal();
}

// Before the shell starts, so that it starts with the size it is shown at.
void MainWindow::showTerminalPanel() {
    ensureTerminal()->show();
    const int availableHeight = qMax(420, mainSplit_->height());
    const int terminalHeight = qBound(160, availableHeight / 3, 300);
    mainSplit_->setSizes({availableHeight - terminalHeight, terminalHeight});
    const QSignalBlocker blocker(terminalAction_);
    terminalAction_->setChecked(true);
}

void MainWindow::setTerminalVisible(const bool visible) {
    if (visible && atlasWorkspaceMode_)
        return;
    if (visible && !machineTerminalOpens())
        return;
    if (visible) {
        if (agentWorkspaceMode_) {
            openAgentTerminalTab();
            return;
        }
        showTerminalPanel();
        terminal_->start(workspaceRoot_.isEmpty() ? QDir::homePath() : workspaceRoot_);
        terminal_->focusTerminal();
        return;
    }

    if (terminal_ != nullptr) {
        terminal_->hide();
    }
    if (agentWorkspaceMode_ && agentDetailTabs_ != nullptr) {
        for (int index = agentDetailTabs_->count() - 1; index >= 0; --index) {
            if (qobject_cast<TerminalPanel*>(agentDetailTabs_->widget(index)) != nullptr) {
                closeAgentDetailTab(index);
            }
        }
        updateAgentDetailTabs();
    }
    const QSignalBlocker blocker(terminalAction_);
    terminalAction_->setChecked(false);
    if (agentWorkspaceMode_ && agentWorkspace_ != nullptr) {
        if (agentDetailTabs_ == nullptr || agentDetailTabs_->count() == 0) {
            QList<int> sizes(workspaceSplit_->count(), 0);
            sizes[workspaceSplit_->indexOf(agentWorkspace_)] = qMax(800, workspaceSplit_->width());
            workspaceSplit_->setSizes(sizes);
            agentWorkspace_->focusPrompt();
        } else {
            updateAgentDetailTabs();
        }
        return;
    }
    if (auto* editor = currentEditor()) {
        editor->setFocus();
    }
}

void MainWindow::focusTerminal() {
    if (agentWorkspaceMode_) {
        if (agentDetailTabs_ != nullptr) {
            for (int index = agentDetailTabs_->count() - 1; index >= 0; --index) {
                auto* terminal = qobject_cast<TerminalPanel*>(agentDetailTabs_->widget(index));
                if (terminal != nullptr) {
                    agentDetailTabs_->setCurrentIndex(index);
                    updateAgentDetailTabs();
                    terminal->focusTerminal();
                    return;
                }
            }
        }
    }
    setTerminalVisible(true);
}

} // namespace faifocode
