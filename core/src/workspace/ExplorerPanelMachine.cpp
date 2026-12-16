#include "core/WorkspaceFileSystem.h"
#include "ui/MessageDialog.h"
#include "workspace/ExplorerPanel.h"
#include "workspace/WorkspaceFileTreeModel.h"
#include <QDir>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QTreeView>

// ADR 0144 phase 3: the Explorer of a folder on another machine.
namespace faifocode {

void ExplorerPanel::setFileSystem(WorkspaceFileSystem* fileSystem) {
    fileSystem_ = fileSystem;
    auto* previous = machineModel_;
    machineModel_ = nullptr;
    if (fileSystem != nullptr) {
        machineModel_ = new WorkspaceFileTreeModel(fileSystem, this);
        connect(machineModel_, &WorkspaceFileTreeModel::fileRenamed, this,
                [this](const QString& directory, const QString& oldName, const QString& newName) {
                    emit pathRenamed(QDir(directory).filePath(oldName),
                                     QDir(directory).filePath(newName));
                });
        // After the inline editor has closed, not inside its commit.
        connect(
            machineModel_, &WorkspaceFileTreeModel::operationFailed, this,
            [this](const QString& title, const QString& message) {
                message_dialog::critical(this, title, message);
            },
            Qt::QueuedConnection);
        connect(machineModel_, &WorkspaceFileTreeModel::directoryLoaded, this, [this] {
            if (!pendingReveal_.isEmpty() && tryRevealPath(pendingReveal_))
                pendingReveal_.clear();
        });
        machineModel_->setShowHidden(showHiddenFiles_);
        tree_->setModel(machineModel_);
        tree_->setDragDropMode(QAbstractItemView::NoDragDrop);
    } else {
        tree_->setModel(model_);
        tree_->setDragDropMode(QAbstractItemView::DragDrop);
        for (int column = 1; column < model_->columnCount(); ++column)
            tree_->hideColumn(column);
    }
    delete previous;
    if (!rootPath_.isEmpty()) {
        rootPending_ = true;
        applyPendingRoot();
    }
}

QString ExplorerPanel::pathAt(const QModelIndex& index) const {
    return onMachine() ? machineModel_->filePath(index) : model_->filePath(index);
}

bool ExplorerPanel::isDirectoryAt(const QModelIndex& index) const {
    return onMachine() ? machineModel_->isDir(index) : model_->isDir(index);
}

QModelIndex ExplorerPanel::indexOfPath(const QString& path) const {
    return onMachine() ? machineModel_->index(path) : model_->index(path);
}

bool ExplorerPanel::isFolder(const QString& path) const {
    if (!onMachine())
        return QFileInfo(path).isDir();
    if (absolutePath(path) == rootPath_)
        return true;
    const QModelIndex index = machineModel_->index(path);
    return index.isValid() && machineModel_->isDir(index);
}

bool ExplorerPanel::isFile(const QString& path) const {
    if (!onMachine())
        return QFileInfo(path).isFile();
    const QModelIndex index = machineModel_->index(path);
    return index.isValid() && !machineModel_->isDir(index);
}

// A machine's paths are its own: cleaned, never resolved against This Mac.
QString ExplorerPanel::absolutePath(const QString& path) const {
    return onMachine() ? QDir::cleanPath(path) : QFileInfo(path).absoluteFilePath();
}

bool ExplorerPanel::createOnMachine(const QString& path, const bool directory, QString* error) {
    const auto result =
        directory ? fileSystem_->makeDirectory(path) : fileSystem_->write(path, {}, {}, true);
    if (!result.ok)
        *error = result.error;
    return result.ok;
}

void ExplorerPanel::trashOnMachine(const QString& path) {
    const auto result = fileSystem_->moveToTrash(path);
    if (!result.ok) {
        message_dialog::critical(this, tr("Move to Trash"), result.error);
        return;
    }
    emit pathTrashed(path);
}

} // namespace faifocode
