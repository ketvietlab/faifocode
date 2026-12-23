#include "workspace/ExplorerPanel.h"

#include "core/WorkspaceFileSystem.h"
#include "workspace/WorkspaceFileTreeModel.h"

#include "FaifoButton.h"
#include "FaifoChrome.h"
#include "FaifoEmptyState.h"
#include "FaifoFileRow.h"
#include "FaifoIcons.h"
#include "ui/MessageDialog.h"
#include <QAbstractItemModel>
#include <QAbstractItemView>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileIconProvider>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>

#include <utility>

namespace faifocode {
namespace {

QDir::Filters explorerFilters(const bool showHiddenFiles) {
    auto filters = QDir::AllEntries | QDir::AllDirs | QDir::NoDotAndDotDot;
    if (showHiddenFiles) {
        filters |= QDir::Hidden | QDir::System;
    }
    return filters;
}

} // namespace

ExplorerPanel::ExplorerPanel(QWidget* parent)
    : QWidget(parent), model_(createModel()), tree_(new QTreeView(this)),
      pages_(new QStackedWidget(this)), emptyPage_(new QWidget(this)),
      rootRow_(new faifo::FileRow({}, faifo::FileRow::Kind::Folder, 0, this)) {
    setProperty("kvRole", QStringLiteral("explorer"));
    setAttribute(Qt::WA_StyledBackground, true);
    setMinimumWidth(190);

    model_->setReadOnly(false);
    connect(model_, &QFileSystemModel::fileRenamed, this,
            [this](const QString& directory, const QString& oldName, const QString& newName) {
                emit pathRenamed(QDir(directory).filePath(oldName),
                                 QDir(directory).filePath(newName));
            });
    model_->setFilter(explorerFilters(false));
    model_->setRootPath(QString());
    model_->iconProvider()->setOptions(QFileIconProvider::DontUseCustomDirectoryIcons);

    tree_->setObjectName(QStringLiteral("explorerTree"));
    tree_->setModel(model_);
    installRowDelegate();
    tree_->setHeaderHidden(true);
    tree_->setAnimated(false);
    tree_->setExpandsOnDoubleClick(false);
    // The delegate draws the kit's indent and chevrons (ExplorerPanelRows.cpp).
    tree_->setIndentation(0);
    tree_->setRootIsDecorated(false);
    tree_->setUniformRowHeights(true);
    tree_->setSortingEnabled(true);
    tree_->sortByColumn(0, Qt::AscendingOrder);
    tree_->setSelectionMode(QAbstractItemView::SingleSelection);
    tree_->setEditTriggers(QAbstractItemView::EditKeyPressed);
    tree_->setContextMenuPolicy(Qt::CustomContextMenu);
    // Dragging an entry onto a folder moves it there; holding Option (Ctrl elsewhere) copies.
    // Files dropped from Finder are copied in.
    tree_->setDragDropMode(QAbstractItemView::DragDrop);
    tree_->setDefaultDropAction(Qt::MoveAction);
    tree_->setDropIndicatorShown(true);
    tree_->installEventFilter(this);
    for (int column = 1; column < model_->columnCount(); ++column) {
        tree_->hideColumn(column);
    }

    // As the mock's EXPLORER pane: refresh in the header; New File, New Folder and Collapse
    // Folders are in the context menu, and the activity bar hides the pane.
    auto* header = new faifo::PaneHeader(tr("EXPLORER"), {}, this);
    auto* refreshButton =
        new faifo::IconButton(faifo::Icons::icon(faifo::Icons::codeForLucide(u"refresh-cw")),
                              tr("Refresh Explorer"), header);
    refreshButton->setObjectName(QStringLiteral("refreshExplorer"));
    header->actions()->addWidget(refreshButton);
    // The open folder's name above the tree, with no chevron or icon so the narrow pane keeps
    // its width for the entries; clicking it still folds the tree away.
    rootRow_->setObjectName(QStringLiteral("explorerRoot"));
    rootRow_->setIconsVisible(false);
    rootRow_->setChecked(true);
    rootRow_->setContextMenuPolicy(Qt::CustomContextMenu);
    rootRow_->hide();
    auto* emptyState =
        new faifo::EmptyState(faifo::Icons::codeForLucide(u"folder"), tr("No folder open"),
                              tr("Open a folder to browse files."), emptyPage_);
    auto* openButton = emptyState->setAction(tr("Open Folder"));
    auto* emptyLayout = new QVBoxLayout(emptyPage_);
    emptyLayout->setContentsMargins(0, 0, 0, 0);
    emptyLayout->addWidget(emptyState);

    pages_->addWidget(emptyPage_);
    pages_->addWidget(tree_);
    pages_->setCurrentWidget(emptyPage_);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(header);
    layout->addWidget(rootRow_);
    layout->addWidget(pages_, 1);

    connect(tree_, &QTreeView::clicked, this, &ExplorerPanel::activateIndex);
    connect(tree_, &QTreeView::doubleClicked, this, [this](const QModelIndex& index) {
        if (const QString path = pathAt(index); isFile(path))
            emit fileKeepRequested(path);
    });
    connect(tree_, &QTreeView::customContextMenuRequested, this, &ExplorerPanel::showContextMenu);
    connect(openButton, &QAbstractButton::clicked, this, &ExplorerPanel::openFolderRequested);
    connect(refreshButton, &QAbstractButton::clicked, this, &ExplorerPanel::refresh);
    connect(rootRow_, &QAbstractButton::toggled, tree_, &QWidget::setVisible);
    connect(rootRow_, &QWidget::customContextMenuRequested, this, [this](const QPoint& position) {
        // The folder itself: no row of the tree is the target.
        tree_->setCurrentIndex({});
        showContextMenu(tree_->viewport()->mapFrom(rootRow_, position));
    });
    connect(model_, &QFileSystemModel::directoryLoaded, this, [this](const QString&) {
        if (!pendingReveal_.isEmpty() && tryRevealPath(pendingReveal_)) {
            pendingReveal_.clear();
        }
    });
}

QString ExplorerPanel::rootPath() const { return rootPath_; }

void ExplorerPanel::setRootPath(const QString& path) {
    // A machine's folder is not on This Mac's disk; its listing says whether it is there.
    if (!onMachine() && !QFileInfo(path).isDir()) {
        return;
    }

    if (entryRow_)
        entryRow_->hide();
    if (path.isEmpty()) {
        // The machine's window has no folder open any more; nothing of the last one stays.
        rootPath_.clear();
        pendingReveal_.clear();
        rootPending_ = false;
        machineModel_->setRootPath({});
        rootRow_->hide();
        pages_->setCurrentWidget(emptyPage_);
        return;
    }
    rootPath_ = absolutePath(path);
    const QFileInfo root(rootPath_);
    pendingReveal_.clear();
    rootRow_->setText(root.fileName().isEmpty() ? rootPath_ : root.fileName());
    rootRow_->setAccessibleName(root.fileName().isEmpty() ? rootPath_ : root.fileName());
    rootRow_->setToolTip(onMachine() ? rootPath_ : QDir::toNativeSeparators(rootPath_));
    rootRow_->setChecked(true);
    rootRow_->show();
    pages_->setCurrentWidget(tree_);
    // Only a panel someone hid waits; one that was never shown (a window still being built)
    // loads at once, so it is ready when its window appears.
    rootPending_ = true;
    if (!(isHidden() && testAttribute(Qt::WA_WState_ExplicitShowHide)))
        applyPendingRoot();
}

void ExplorerPanel::applyPendingRoot() {
    if (!rootPending_)
        return;
    rootPending_ = false;
    if (onMachine()) {
        machineModel_->setRootPath(rootPath_);
        tree_->setRootIndex({});
        return;
    }
    tree_->setRootIndex(model_->setRootPath(rootPath_));
}

void ExplorerPanel::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (!rootPending_)
        return;
    applyPendingRoot();
    // revealPath clears pendingReveal_ first, so pass a copy rather than the member.
    if (!pendingReveal_.isEmpty())
        revealPath(std::exchange(pendingReveal_, {}));
}

void ExplorerPanel::revealPath(const QString& path) {
    pendingReveal_.clear();
    if (path.isEmpty() || rootPath_.isEmpty()) {
        return;
    }
    if (rootPending_) {
        // The tree still shows the previous folder; reveal once the panel loads this one.
        pendingReveal_ = absolutePath(path);
        return;
    }
    const QString target = absolutePath(path);
    if (target != rootPath_ && !target.startsWith(rootPath_ + QLatin1Char('/'))) {
        // A file outside the open folder has nothing to select here.
        return;
    }
    // A collapsed root hides the tree; open it so the revealed file is on screen.
    rootRow_->setChecked(true);
    if (!tryRevealPath(target)) {
        // The folders on the way are still loading; directoryLoaded finishes the job.
        pendingReveal_ = target;
    }
}

bool ExplorerPanel::tryRevealPath(const QString& path) {
    // Ask for each folder from the root down, so the model starts loading them in order.
    const QString relative = QDir(rootPath_).relativeFilePath(path);
    QString walked = rootPath_;
    for (const QString& part : relative.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
        walked += QLatin1Char('/') + part;
        const QModelIndex index = indexOfPath(walked);
        if (!index.isValid()) {
            return false;
        }
        if (walked != path) {
            tree_->setExpanded(index, true);
        }
    }

    const QModelIndex index = indexOfPath(path);
    if (!index.isValid()) {
        return false;
    }
    const QSignalBlocker blocker(tree_->selectionModel());
    tree_->setCurrentIndex(index);
    tree_->scrollTo(index, QAbstractItemView::EnsureVisible);
    return true;
}

void ExplorerPanel::focusTree() {
    applyPendingRoot();
    tree_->setFocus();
    if (!tree_->currentIndex().isValid() && tree_->model()->rowCount(tree_->rootIndex()) > 0) {
        tree_->setCurrentIndex(tree_->model()->index(0, 0, tree_->rootIndex()));
    }
}

void ExplorerPanel::activateIndex(const QModelIndex& index) {
    const QString path = pathAt(index);
    if (isFolder(path)) {
        tree_->setExpanded(index, !tree_->isExpanded(index));
    } else if (isFile(path)) {
        emit fileOpenRequested(path);
    }
}

void ExplorerPanel::showContextMenu(const QPoint& position) {
    const QModelIndex index = tree_->indexAt(position);
    if (index.isValid()) {
        tree_->setCurrentIndex(index);
    }
    const QString path = selectedPath();

    QMenu menu(this);
    if (isFile(path)) {
        auto* openAction = menu.addAction(QStringLiteral("Open"));
        connect(openAction, &QAction::triggered, this, [this, index] { activateIndex(index); });
        if (!onMachine()) {
            auto* diffAction = menu.addAction(QStringLiteral("View Git Diff"));
            connect(diffAction, &QAction::triggered, this,
                    [this, path] { emit gitDiffRequested(path); });
        }
        menu.addSeparator();
    }

    auto* newFileAction = menu.addAction(QStringLiteral("New File…"));
    connect(newFileAction, &QAction::triggered, this, [this] { createEntry(false); });
    auto* newFolderAction = menu.addAction(QStringLiteral("New Folder…"));
    connect(newFolderAction, &QAction::triggered, this, [this] { createEntry(true); });

    menu.addSeparator();
    if (!onMachine() && index.isValid() && path != rootPath_) {
        auto* cutAction = menu.addAction(QStringLiteral("Cut"));
        cutAction->setShortcut(QKeySequence::Cut);
        connect(cutAction, &QAction::triggered, this, [this] { copySelectedToClipboard(true); });
        auto* copyAction = menu.addAction(QStringLiteral("Copy"));
        copyAction->setShortcut(QKeySequence::Copy);
        connect(copyAction, &QAction::triggered, this, [this] { copySelectedToClipboard(false); });
    }
    if (!onMachine()) {
        auto* pasteAction = menu.addAction(QStringLiteral("Paste"));
        pasteAction->setShortcut(QKeySequence::Paste);
        pasteAction->setEnabled(canPaste());
        connect(pasteAction, &QAction::triggered, this, &ExplorerPanel::pasteFromClipboard);
    }

    if (index.isValid() && path != rootPath_) {
        menu.addSeparator();
        auto* renameAction = menu.addAction(QStringLiteral("Rename"));
        connect(renameAction, &QAction::triggered, this, &ExplorerPanel::renameSelected);
        auto* trashAction = menu.addAction(QStringLiteral("Move to Trash"));
        connect(trashAction, &QAction::triggered, this, &ExplorerPanel::moveSelectedToTrash);
    }

    menu.addSeparator();
    if (!onMachine()) {
        auto* containingFolderAction = menu.addAction(QStringLiteral("Open Containing Folder"));
        connect(containingFolderAction, &QAction::triggered, this,
                &ExplorerPanel::openContainingFolder);
    }
    auto* copyPathAction = menu.addAction(QStringLiteral("Copy Path"));
    connect(copyPathAction, &QAction::triggered, this, &ExplorerPanel::copySelectedPath);
    auto* copyRelativePathAction = menu.addAction(QStringLiteral("Copy Relative Path"));
    connect(copyRelativePathAction, &QAction::triggered, this,
            &ExplorerPanel::copySelectedRelativePath);

    menu.addSeparator();
    auto* hiddenAction = menu.addAction(QStringLiteral("Show Hidden Files"));
    hiddenAction->setCheckable(true);
    hiddenAction->setChecked(showHiddenFiles_);
    connect(hiddenAction, &QAction::toggled, this, &ExplorerPanel::setShowHiddenFiles);
    auto* collapseAction = menu.addAction(QStringLiteral("Collapse Folders"));
    connect(collapseAction, &QAction::triggered, tree_, &QTreeView::collapseAll);
    auto* refreshAction = menu.addAction(QStringLiteral("Refresh"));
    connect(refreshAction, &QAction::triggered, this, &ExplorerPanel::refresh);

    menu.exec(tree_->viewport()->mapToGlobal(position));
}

void ExplorerPanel::renameSelected() {
    const QModelIndex index = tree_->currentIndex();
    if (index.isValid() && pathAt(index) != rootPath_) {
        tree_->edit(index);
    }
}

void ExplorerPanel::moveSelectedToTrash() {
    const QString path = selectedPath();
    if (path.isEmpty() || path == rootPath_) {
        return;
    }
    QString question = QStringLiteral("Move “%1” to Trash?").arg(QFileInfo(path).fileName());
    if (onMachine())
        question = tr("Move “%1” to the Trash on %2?")
                       .arg(QFileInfo(path).fileName(), fileSystem_->machineName());
    if (const int unsaved = unsavedTabs_ ? unsavedTabs_(path) : 0; unsaved > 0) {
        question +=
            QStringLiteral("\n\n%1 open %2 unsaved changes. %3 open, and saving "
                           "writes the file again.")
                .arg(unsaved)
                .arg(unsaved == 1 ? QStringLiteral("tab has") : QStringLiteral("tabs have"))
                .arg(unsaved == 1 ? QStringLiteral("It stays") : QStringLiteral("They stay"));
    }
    const auto answer =
        message_dialog::question(this, QStringLiteral("Move to Trash"), question,
                                 QMessageBox::Cancel | QMessageBox::Yes, QMessageBox::Cancel);
    if (answer != QMessageBox::Yes) {
        return;
    }
    if (onMachine()) {
        trashOnMachine(path);
        return;
    }
    if (!QFile::moveToTrash(path)) {
        message_dialog::critical(this, QStringLiteral("Move to Trash"),
                                 QStringLiteral("Unable to move this item to Trash."));
        return;
    }
    emit pathTrashed(path);
}

void ExplorerPanel::setUnsavedTabsQuery(std::function<int(const QString& path)> query) {
    unsavedTabs_ = std::move(query);
}

void ExplorerPanel::openContainingFolder() {
    const QFileInfo entry(selectedPath());
    const QString path = entry.isDir() ? entry.absoluteFilePath() : entry.absolutePath();
    if (!path.isEmpty()) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(path));
    }
}

void ExplorerPanel::copySelectedPath() {
    const QString path = selectedPath();
    if (!path.isEmpty()) {
        QApplication::clipboard()->setText(path);
    }
}

// The path from the open folder, with `/` separators, as VS Code copies it.
void ExplorerPanel::copySelectedRelativePath() {
    const QString path = selectedPath();
    if (path.isEmpty() || rootPath_.isEmpty())
        return;
    const QString relative = QDir(rootPath_).relativeFilePath(path);
    QApplication::clipboard()->setText(QDir::fromNativeSeparators(relative));
}

void ExplorerPanel::setShowHiddenFiles(const bool show) {
    showHiddenFiles_ = show;
    if (onMachine())
        machineModel_->setShowHidden(show);
    model_->setFilter(explorerFilters(showHiddenFiles_));
}

void ExplorerPanel::refresh() {
    if (onMachine()) {
        machineModel_->refresh();
        return;
    }
    if (!rootPath_.isEmpty()) {
        rootPending_ = false;
        tree_->setRootIndex(model_->setRootPath(rootPath_));
        tree_->viewport()->update();
    }
}

QString ExplorerPanel::selectedPath() const {
    const QModelIndex index = tree_->currentIndex();
    return index.isValid() ? pathAt(index) : rootPath_;
}

QString ExplorerPanel::targetDirectory() const {
    const QString path = selectedPath();
    if (isFolder(path)) {
        return absolutePath(path);
    }
    if (isFile(path)) {
        return QFileInfo(absolutePath(path)).path();
    }
    return rootPath_;
}

} // namespace faifocode
