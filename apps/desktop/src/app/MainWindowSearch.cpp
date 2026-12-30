#include "app/MachineFileSystem.h"
#include "app/MachineSearch.h"
#include "app/MachineSearchMatcher.h"
#include "app/MainWindow.h"
#include "app/WorkbenchHost.h"

#include "editor/EditorWidget.h"
#include "git/GitChangesPanel.h"
#include "git/GitService.h"
#include "workspace/ActivityBar.h"
#include "workspace/ExplorerPanel.h"
#include "workspace/SearchPanel.h"

#include <QAction>
#include <QDir>
#include <QHash>
#include <QMessageBox>
#include <QPointer>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStatusBar>
#include <QTabWidget>
#include <QThread>

namespace faifocode {
namespace {

constexpr int searchPanelWidth = 320;

} // namespace

SearchPanel* MainWindow::ensureSearchPanel() {
    if (searchPanel_ != nullptr) {
        return searchPanel_;
    }

    searchPanel_ = new SearchPanel(workspaceSplit_);
    searchPanel_->setObjectName(QStringLiteral("searchPanel"));
    workspaceSplit_->insertWidget(0, searchPanel_);
    workspaceSplit_->setStretchFactor(workspaceSplit_->indexOf(searchPanel_), 0);
    workspaceSplit_->setStretchFactor(workspaceSplit_->indexOf(editorSplit_), 1);
    connect(searchPanel_, &SearchPanel::searchRequested, this,
            qOverload<>(&MainWindow::startWorkspaceSearch));
    connect(searchPanel_, &SearchPanel::cancelRequested, this, [this] {
        cancelWorkspaceSearch();
        searchPanel_->setSearching(false);
        // What was found so far stays listed, but Replace All needs every result.
        searchPanel_->setResultsTruncated(true);
        searchPanel_->setStatusText(QStringLiteral("Search cancelled"));
    });
    connect(searchPanel_, &SearchPanel::replaceAllRequested, this, &MainWindow::replaceInWorkspace);
    connect(searchPanel_, &SearchPanel::matchActivated, this, &MainWindow::openSearchMatch);
    applySearchPanelColors();
    return searchPanel_;
}

void MainWindow::setSearchPanelVisible(const bool visible) {
    if (const auto reason = visible ? machineSearchUnavailableReason() : QString{};
        !reason.isEmpty() && refuseOnMachine(tr("Search"), reason))
        return;
    if (visible) {
        setRemoteWorkspaceVisible(false);
        setAtlasWorkspaceVisible(false);
        setAgentWorkspaceVisible(false);
        auto* panel = ensureSearchPanel();
        if (explorer_ != nullptr) {
            explorer_->hide();
        }
        if (gitChanges_ != nullptr) {
            gitChanges_->hide();
        }
        panel->show();
        QList<int> sizes(workspaceSplit_->count(), 0);
        sizes[workspaceSplit_->indexOf(panel)] = searchPanelWidth;
        sizes[workspaceSplit_->indexOf(editorSplit_)] =
            qMax(420, workspaceSplit_->width() - searchPanelWidth);
        workspaceSplit_->setSizes(sizes);
        {
            const QSignalBlocker explorerBlocker(explorerAction_);
            const QSignalBlocker sourceControlBlocker(sourceControlAction_);
            const QSignalBlocker searchBlocker(searchPanelAction_);
            explorerAction_->setChecked(false);
            sourceControlAction_->setChecked(false);
            searchPanelAction_->setChecked(true);
        }
        setShellMode(ActivityBar::Mode::Search);
        const auto* editor = currentEditor();
        panel->focusQuery(editor != nullptr ? editor->selectedText() : QString());
        if (workspaceRoot_.isEmpty()) {
            panel->setStatusText(QStringLiteral("Open a folder to search across its files."));
        }
        return;
    }

    if (searchPanel_ != nullptr) {
        searchPanel_->hide();
    }
    const QSignalBlocker blocker(searchPanelAction_);
    searchPanelAction_->setChecked(false);
    if (auto* editor = currentEditor()) {
        editor->setFocus();
    }
}

void MainWindow::hideSearchPanel() {
    // Used when another workspace mode takes over the sidebar area.
    if (searchPanel_ == nullptr) {
        return;
    }
    searchPanel_->hide();
    const QSignalBlocker blocker(searchPanelAction_);
    searchPanelAction_->setChecked(false);
}

void MainWindow::startWorkspaceSearch() {
    startWorkspaceSearch(ensureSearchPanel()->options(), false);
}

void MainWindow::startWorkspaceSearch(const WorkspaceSearchOptions& options,
                                      const bool definitionSearch) {
    auto* panel = definitionSearch ? nullptr : ensureSearchPanel();
    if (workspaceRoot_.isEmpty()) {
        if (panel != nullptr) {
            panel->setStatusText(QStringLiteral("Open a folder to search across its files."));
        }
        return;
    }

    QString error;
    const QRegularExpression expression = buildSearchExpression(options, &error);
    if (!error.isEmpty()) {
        if (panel != nullptr) {
            panel->setStatusText(error);
        } else {
            statusBar()->showMessage(error, 4000);
        }
        return;
    }
    if (const auto reason = machineSearchUnavailableReason(); !reason.isEmpty()) {
        if (panel != nullptr) {
            panel->setStatusText(reason);
        } else {
            statusBar()->showMessage(reason, 6000);
        }
        return;
    }

    cancelWorkspaceSearch();
    definitionSearch_ = definitionSearch;
    definitionResults_.clear();
    if (panel != nullptr) {
        lastSearchOptions_ = options;
        panel->clearResults();
        panel->setSearching(true);
        panel->setStatusText(QStringLiteral("Searching…"));
    } else {
        if (searchPanel_ != nullptr && searchPanel_->isSearching()) {
            searchPanel_->setSearching(false);
            searchPanel_->setResultsTruncated(true);
            searchPanel_->setStatusText(QStringLiteral("Search cancelled"));
        }
        statusBar()->showMessage(
            QStringLiteral("Looking for a definition of %1…").arg(definitionSymbol_), 2000);
    }

    // Unsaved tab contents, including agent tabs, take precedence over files on disk.
    QHash<QString, QString> openBuffers;
    for (auto* editor : openEditors()) {
        if (editor->isHibernated() || editor->document().isUntitled())
            continue;
        const QString path = gitPathForWindow(editor->document().filePath());
        // The tab that Replace All changes, when the file is open in more than one.
        if (!openBuffers.contains(path) && openEditorForPath(path) == editor)
            openBuffers.insert(path, QString::fromUtf8(editor->text()));
    }

    const QString root = fileContextRoot_.isEmpty() ? workspaceRoot_ : fileContextRoot_;
    const quint64 generation = ++searchGeneration_;
    if (machine_.isRemote()) {
        startMachineSearch(root, options, expression, openBuffers);
        return;
    }
    const auto cancelled = std::make_shared<std::atomic_bool>(false);
    searchCancelled_ = cancelled;
    // The worker reports each file as it is found. cancelWorkspaceSearch() and the
    // destructor wait for it, and stale generations are ignored on arrival.
    const int fileLimit = workspaceFileLimit(root);
    // A recent file list is reused, so a lookup does not walk the tree again.
    const WorkspaceFileList knownFiles = cachedWorkspaceFiles(root);
    auto* thread = QThread::create([this, root, options, expression, openBuffers, cancelled,
                                    generation, fileLimit, knownFiles] {
        const auto onFile = [this, cancelled, generation](const WorkspaceSearchFileResult& file) {
            if (cancelled->load()) {
                return;
            }
            QMetaObject::invokeMethod(
                this,
                [this, generation, file] {
                    if (generation != searchGeneration_) {
                        return;
                    }
                    if (definitionSearch_) {
                        definitionResults_.append(file);
                    } else if (searchPanel_ != nullptr) {
                        searchPanel_->addFileResult(file);
                    }
                },
                Qt::QueuedConnection);
        };
        const WorkspaceSearchSummary summary =
            knownFiles.relativePaths.isEmpty()
                ? searchWorkspace(root, options, expression, openBuffers, cancelled.get(), onFile,
                                  defaultSearchMatchLimit, fileLimit)
                : searchWorkspaceFiles(root, knownFiles, options, expression, openBuffers,
                                       cancelled.get(), onFile);
        const bool wasCancelled = cancelled->load();
        QMetaObject::invokeMethod(
            this,
            [this, generation, summary, wasCancelled] {
                if (generation == searchGeneration_) {
                    finishWorkspaceSearch(summary, wasCancelled);
                }
            },
            Qt::QueuedConnection);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    searchThread_ = thread;
    thread->start(QThread::LowPriority);
}

void MainWindow::cancelWorkspaceSearch() {
    if (searchCancelled_ != nullptr) {
        searchCancelled_->store(true);
    }
    if (searchThread_ != nullptr) {
        searchThread_->wait();
    }
    if (machineTextSearch_ != nullptr) {
        machineTextSearch_->cancel();
        machineMatcher_->cancel();
    }
    ++searchGeneration_;
}

void MainWindow::finishWorkspaceSearch(const WorkspaceSearchSummary& summary,
                                       const bool cancelled) {
    if (definitionSearch_) {
        definitionSearch_ = false;
        if (!cancelled) {
            finishDefinitionSearch();
        }
        definitionResults_.clear();
        return;
    }
    if (searchPanel_ == nullptr) {
        return;
    }
    searchPanel_->setSearching(false);
    searchPanel_->setResultsTruncated(summary.truncated);
    if (cancelled) {
        searchPanel_->setStatusText(QStringLiteral("Search cancelled"));
    } else if (summary.matchCount == 0) {
        searchPanel_->setStatusText(QStringLiteral("No results"));
    } else {
        searchPanel_->setStatusText(
            QStringLiteral("%L1 %2 in %L3 %4%5")
                .arg(summary.matchCount)
                .arg(summary.matchCount == 1 ? QStringLiteral("result") : QStringLiteral("results"))
                .arg(summary.fileCount)
                .arg(summary.fileCount == 1 ? QStringLiteral("file") : QStringLiteral("files"))
                .arg(summary.truncated
                         ? QStringLiteral(" (limit reached; narrow the search to replace)")
                         : QString()));
    }
}

EditorWidget* MainWindow::openEditorForPath(const QString& path) const {
    const QString target = gitPathForWindow(path);
    // The same file can be open in the main tabs and in Agent Workspace. The tab with unsaved
    // text comes first, then one whose text is loaded.
    EditorWidget* found = nullptr;
    for (auto* editor : openEditors()) {
        if (editor == splitEditor_ || editor->document().isUntitled() ||
            gitPathForWindow(editor->document().filePath()) != target)
            continue;
        if (editor->document().isModified())
            return editor;
        if (found == nullptr || (found->isHibernated() && !editor->isHibernated()))
            found = editor;
    }
    return found;
}

void MainWindow::replaceInWorkspace() {
    auto* panel = ensureSearchPanel();
    const QStringList paths = panel->resultPaths();
    if (paths.isEmpty() || panel->isSearching()) {
        return;
    }
    // Replace with exactly what produced the listed results, never a query edited since.
    const WorkspaceSearchOptions options = lastSearchOptions_;
    if (panel->options() != options) {
        panel->setStatusText(QStringLiteral("The search changed. Search again before replacing."));
        return;
    }
    if (panel->resultsTruncated()) {
        panel->setStatusText(QStringLiteral("The results stopped at %L1 matches. Narrow the search "
                                            "before replacing.")
                                 .arg(panel->resultMatchCount()));
        return;
    }
    if (const auto reason = machineSearchUnavailableReason(); !reason.isEmpty()) {
        panel->setStatusText(reason);
        return;
    }
    QString error;
    const QRegularExpression expression = buildSearchExpression(options, &error);
    if (!error.isEmpty()) {
        panel->setStatusText(error);
        return;
    }

    const QString replacement = panel->replacement();
    const auto answer = QMessageBox::question(
        host_->dialogParent(), QStringLiteral("Replace in files"),
        QStringLiteral("Replace %L1 matches in %L2 files with “%3”?\n\n"
                       "Open files change in the editor and can be undone. Other files are "
                       "saved to %4 immediately and cannot be undone.")
            .arg(panel->resultMatchCount())
            .arg(paths.size())
            .arg(replacement, machine_.isRemote() ? machine_.name : QStringLiteral("disk")),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (answer != QMessageBox::Yes) {
        return;
    }

    int totalReplacements = 0;
    int changedFiles = 0;
    QStringList failures;
    // On a machine each file waits for its daemon, and the window may close meanwhile.
    const QPointer<MainWindow> window(this);
    for (const QString& path : paths) {
        if (const auto reason = machineSearchUnavailableReason(); !reason.isEmpty()) {
            failures.append(
                QStringLiteral("%1: %2").arg(QDir(workspaceRoot_).relativeFilePath(path), reason));
            continue;
        }
        int replacements = 0;
        auto* editor = openEditorForPath(path);
        if (editor != nullptr && !editor->isHibernated()) {
            const QString replaced = replaceInText(QString::fromUtf8(editor->text()), expression,
                                                   replacement, options.regex, &replacements);
            if (replacements > 0) {
                editor->replaceAllText(replaced.toUtf8());
            }
        } else {
            // Document keeps the file's encoding and byte order mark when writing back.
            // On a machine, a save names the content just read and fails when the file changed
            // since, so nothing written there meanwhile is lost.
            Document document;
            document.setFileSystem(machineFiles_);
            const auto loaded = document.load(path);
            if (!window)
                return;
            const bool utf8 = document.textEncoding() == TextEncoding::Utf8 ||
                              document.textEncoding() == TextEncoding::Utf8Bom;
            if (!loaded.ok || !utf8) {
                const QString name = QDir(workspaceRoot_).relativeFilePath(path);
                failures.append(machine_.isRemote() && !loaded.ok
                                    ? QStringLiteral("%1: %2").arg(name, loaded.error)
                                    : name);
                continue;
            }
            const QString replaced = replaceInText(QString::fromUtf8(loaded.content), expression,
                                                   replacement, options.regex, &replacements);
            const auto saved =
                replacements > 0 ? document.save(replaced.toUtf8()) : Document::Result{true, {}};
            if (!window)
                return;
            if (!saved.ok) {
                const QString name = QDir(workspaceRoot_).relativeFilePath(path);
                failures.append(
                    machine_.isRemote() ? QStringLiteral("%1: %2").arg(name, saved.error) : name);
                continue;
            }
        }
        if (replacements > 0) {
            totalReplacements += replacements;
            ++changedFiles;
        }
    }

    statusBar()->showMessage(QStringLiteral("Replaced %L1 matches in %L2 files")
                                 .arg(totalReplacements)
                                 .arg(changedFiles),
                             4000);
    if (!failures.isEmpty()) {
        ask([this, failures] {
            QMessageBox::warning(host_->dialogParent(),
                                 QStringLiteral("Some files were not changed"),
                                 QStringLiteral("These files could not be updated:\n%1")
                                     .arg(failures.join(QLatin1Char('\n'))));
        });
    }
    git_->scheduleRefresh();
    startWorkspaceSearch();
}

void MainWindow::openSearchMatch(const QString& path, const int line, const int column,
                                 const int length) {
    if (auto* editor = currentEditor(); editor != nullptr && !editor->isHibernated()) {
        pushNavigationLocation(locationOf(editor));
    }
    restoringNavigation_ = true;
    openFile(path);
    restoringNavigation_ = false;

    auto* editor = currentEditor();
    if (editor == nullptr || editor->isHibernated() ||
        gitPathForWindow(documentOwner()->document().filePath()) != gitPathForWindow(path)) {
        return;
    }
    editor->selectTextRange(line, column, length);
    editor->setFocus();
    lastLocation_ = locationOf(editor);
}

} // namespace faifocode
