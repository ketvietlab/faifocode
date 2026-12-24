#include "app/MainWindow.h"

#include "FaifoAppearance.h"

#include "workspace/SearchPanel.h"

#include "app/SettingsDialog.h"
#include "editor/EditorWidget.h"
#include "editor/TabPaths.h"
#include "git/GitChangesPanel.h"
#include "git/GitDiffView.h"
#include "git/GitService.h"
#include "preview/MarkdownPreviewPane.h"
#include "terminal/TerminalPanel.h"
#include "terminal/notice/DesktopNotifier.h"
#include "ui/FindReplaceBar.h"
#include "ui/Theme.h"
#include "workspace/ExplorerPanel.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QKeySequence>
#include <QLabel>
#include <QList>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QToolButton>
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

TerminalPanel* MainWindow::ensureTerminal() {
    if (terminal_ != nullptr) {
        return terminal_;
    }

    terminal_ = new TerminalPanel(mainSplit_);
    terminal_->applyColorScheme(theme_.colorScheme());
    terminal_->setTypography(appearanceSettings_.terminal.fontSizePixels,
                             appearanceSettings_.terminal.lineHeightPixels,
                             appearanceSettings_.terminalFontFamily);
    mainSplit_->addWidget(terminal_);
    mainSplit_->setStretchFactor(mainSplit_->indexOf(editorSplit_), 1);
    mainSplit_->setStretchFactor(mainSplit_->indexOf(terminal_), 0);
    connect(terminal_, &TerminalPanel::closeRequested, this, [this] { setTerminalVisible(false); });
    connect(terminal_, &TerminalPanel::statusMessageRequested, this,
            [this](const QString& message) { statusBar()->showMessage(message, 5000); });
    connect(terminal_, &TerminalPanel::fileLinkActivated, this,
            [this](const QString& path, const int line) { openDefinitionLocation(path, line); });
    if (DesktopNotifier::shared() != nullptr) {
        terminal_->enableCommandNotices();
        connect(terminal_, &TerminalPanel::showRequested, this, [this] {
            setWindowState(windowState() & ~Qt::WindowMinimized);
            raise();
            activateWindow();
            setTerminalVisible(true);
        });
    }
    return terminal_;
}

void MainWindow::setTerminalVisible(const bool visible) {
    if (visible)
        showEditorSurface();
    if (visible) {
        auto* terminal = ensureTerminal();
        terminal->show();
        const int availableHeight = qMax(420, mainSplit_->height());
        const int terminalHeight = qBound(160, availableHeight / 3, 300);
        mainSplit_->setSizes({availableHeight - terminalHeight, terminalHeight});
        terminal->start(workspaceRoot_.isEmpty() ? QDir::homePath() : workspaceRoot_);
        terminal->focusTerminal();
        const QSignalBlocker blocker(terminalAction_);
        terminalAction_->setChecked(true);
        return;
    }

    if (terminal_ != nullptr) {
        terminal_->hide();
    }
    const QSignalBlocker blocker(terminalAction_);
    terminalAction_->setChecked(false);
    if (auto* editor = currentEditor()) {
        editor->setFocus();
    }
}

void MainWindow::focusTerminal() { setTerminalVisible(true); }

ExplorerPanel* MainWindow::ensureExplorer() {
    if (explorer_ != nullptr) {
        return explorer_;
    }

    explorer_ = new ExplorerPanel(workspaceSplit_);
    workspaceSplit_->insertWidget(0, explorer_);
    workspaceSplit_->setStretchFactor(workspaceSplit_->indexOf(explorer_), 0);
    workspaceSplit_->setStretchFactor(workspaceSplit_->indexOf(editorColumn_), 1);

    connect(explorer_, &ExplorerPanel::fileOpenRequested, this, &MainWindow::previewFile);
    connect(explorer_, &ExplorerPanel::fileKeepRequested, this, &MainWindow::openFile);
    connect(explorer_, &ExplorerPanel::gitDiffRequested, this,
            [this](const QString& path) { requestFileDiff(path); });
    connect(explorer_, &ExplorerPanel::openFolderRequested, this, &MainWindow::chooseFolder);
    connect(explorer_, &ExplorerPanel::pathRenamed, this,
            [this](const QString& from, const QString& to) {
                for (EditorWidget* editor : tab_paths::retarget(tabs_, from, to)) {
                    editor->configureLexerForPath(editor->document().filePath());
                    editor->applyColorScheme(theme_.colorScheme());
                    updateTabTitle(editor);
                }
            });
    // Clean tabs of a trashed file close; tabs with edits stay, as the confirmation said.
    connect(explorer_, &ExplorerPanel::pathTrashed, this, [this](const QString& path) {
        for (EditorWidget* editor : tab_paths::editorsWithin(tabs_, path)) {
            if (!editor->document().isModified()) {
                closeTab(tabs_->indexOf(editor));
            }
        }
    });
    explorer_->setUnsavedTabsQuery([this](const QString& path) {
        const auto editors = tab_paths::editorsWithin(tabs_, path);
        return static_cast<int>(std::count_if(editors.cbegin(), editors.cend(), [](auto* editor) {
            return editor->document().isModified();
        }));
    });

    if (!workspaceRoot_.isEmpty()) {
        explorer_->setRootPath(workspaceRoot_);
    }
    return explorer_;
}

void MainWindow::setExplorerVisible(bool visible) {
    const auto activity = qScopeGuard([this] { refreshActivityBar(); });
    visible = panelStaysLeavingSettings(explorerAction_, visible);
    if (visible)
        showEditorSurface();
    if (visible) {
        auto* explorer = ensureExplorer();
        if (gitChanges_ != nullptr) {
            gitChanges_->hide();
        }
        if (searchPanel_ != nullptr) {
            searchPanel_->hide();
            const QSignalBlocker searchBlocker(searchPanelAction_);
            searchPanelAction_->setChecked(false);
        }
        explorer->show();
        QList<int> sizes(workspaceSplit_->count(), 0);
        // One width for the Explorer and Source Control, as they were last dragged.
        const int width = navigationWidth_.shown();
        sizes[workspaceSplit_->indexOf(explorer)] = width;
        sizes[workspaceSplit_->indexOf(editorColumn_)] =
            qMax(420, workspaceSplit_->width() - width);
        workspaceSplit_->setSizes(sizes);
        const QSignalBlocker explorerBlocker(explorerAction_);
        const QSignalBlocker sourceControlBlocker(sourceControlAction_);
        explorerAction_->setChecked(true);
        sourceControlAction_->setChecked(false);
        explorer->focusTree();
    } else if (explorer_ != nullptr) {
        explorer_->hide();
        const QSignalBlocker blocker(explorerAction_);
        explorerAction_->setChecked(false);
        if (auto* editor = currentEditor()) {
            editor->setFocus();
        }
    }
}

void MainWindow::focusExplorer() { setExplorerVisible(true); }

GitChangesPanel* MainWindow::ensureGitChanges() {
    if (gitChanges_ != nullptr) {
        return gitChanges_;
    }

    gitChanges_ = new GitChangesPanel(workspaceSplit_);
    workspaceSplit_->insertWidget(0, gitChanges_);
    workspaceSplit_->setStretchFactor(workspaceSplit_->indexOf(gitChanges_), 0);
    workspaceSplit_->setStretchFactor(workspaceSplit_->indexOf(editorColumn_), 1);
    connect(gitChanges_, &GitChangesPanel::diffRequested, this,
            [this](const QString& path, const GitDiffMode mode) { requestFileDiff(path, mode); });
    connect(gitChanges_, &GitChangesPanel::fileOpenRequested, this, &MainWindow::openFile);
    connect(gitChanges_, &GitChangesPanel::refreshRequested, git_, &GitService::refresh);
    connect(gitChanges_, &GitChangesPanel::stageRequested, git_, &GitService::stageFile);
    connect(gitChanges_, &GitChangesPanel::unstageRequested, git_, &GitService::unstageFile);
    connect(gitChanges_, &GitChangesPanel::discardRequested, git_, &GitService::discardFile);
    connect(gitChanges_, &GitChangesPanel::commitRequested, git_, &GitService::commitStaged);
    connect(git_, &GitService::mutationRunningChanged, gitChanges_,
            &GitChangesPanel::setMutationRunning);
    connect(git_, &GitService::mutationFinished, gitChanges_, &GitChangesPanel::mutationFinished);
    gitChanges_->setMutationRunning(git_->mutationRunning());
    connect(git_, &GitService::statusOutdatedChanged, gitChanges_,
            &GitChangesPanel::setStatusOutdated);
    gitChanges_->setStatusOutdated(git_->statusOutdated());
    connect(gitChanges_, &GitChangesPanel::hideRequested, this,
            [this] { setSourceControlVisible(false); });
    gitChanges_->setSnapshot(gitSnapshot_);
    return gitChanges_;
}

void MainWindow::setSourceControlVisible(bool visible) {
    const auto activity = qScopeGuard([this] { refreshActivityBar(); });
    visible = panelStaysLeavingSettings(sourceControlAction_, visible);
    if (visible)
        showEditorSurface();
    if (visible) {
        auto* changes = ensureGitChanges();
        if (explorer_ != nullptr) {
            explorer_->hide();
        }
        if (searchPanel_ != nullptr) {
            searchPanel_->hide();
            const QSignalBlocker searchBlocker(searchPanelAction_);
            searchPanelAction_->setChecked(false);
        }
        changes->show();
        QList<int> sizes(workspaceSplit_->count(), 0);
        // One width for the Explorer and Source Control, as they were last dragged.
        const int width = navigationWidth_.shown();
        sizes[workspaceSplit_->indexOf(changes)] = width;
        sizes[workspaceSplit_->indexOf(editorColumn_)] =
            qMax(420, workspaceSplit_->width() - width);
        workspaceSplit_->setSizes(sizes);
        const QSignalBlocker explorerBlocker(explorerAction_);
        const QSignalBlocker sourceControlBlocker(sourceControlAction_);
        explorerAction_->setChecked(false);
        sourceControlAction_->setChecked(true);
        changes->focusChanges();
        git_->scheduleRefresh(0);
    } else if (gitChanges_ != nullptr) {
        gitChanges_->hide();
        const QSignalBlocker blocker(sourceControlAction_);
        sourceControlAction_->setChecked(false);
        if (auto* editor = currentEditor()) {
            editor->setFocus();
        }
    }
}

} // namespace faifocode
