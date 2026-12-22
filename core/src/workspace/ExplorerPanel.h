#pragma once

#include <QHash>
#include <QModelIndex>
#include <QPointer>
#include <QWidget>

#include <functional>

class QFileSystemModel;
class QKeyEvent;
class QLabel;
class QLineEdit;
namespace faifo {
class Banner;
class FileRow;
} // namespace faifo
class QStackedWidget;
class QTreeView;

namespace faifocode {

class WorkspaceFileSystem;
class WorkspaceFileTreeModel;

class ExplorerPanel final : public QWidget {
    Q_OBJECT

  public:
    explicit ExplorerPanel(QWidget* parent = nullptr);

    [[nodiscard]] QString rootPath() const;
    // A panel that was hidden with hide() keeps the new root and loads it when it is shown
    // again: loading a folder starts watching it, which on macOS blocks until FSEvents
    // flushes, and nobody sees the tree meanwhile.
    // On a machine an empty path closes the folder, and its folders are watched no more.
    void setRootPath(const QString& path);
    // Expands the folders down to `path` and selects it. Folders load in the background, so
    // a path whose folders are not there yet is revealed once they arrive.
    void revealPath(const QString& path);
    void focusTree();
    void setFileStatuses(const QHash<QString, QString>& statuses);
    // How many open tabs with unsaved edits are at or under a path, so Move to Trash can say.
    void setUnsavedTabsQuery(std::function<int(const QString& path)> query);
    // ADR 0144 phase 3: the folder is on another machine, listed and changed through
    // `fileSystem`. Moving files between machines (drag and drop, the clipboard) and opening
    // Finder are not offered there.
    void setFileSystem(WorkspaceFileSystem* fileSystem);

  public slots:
    void createEntry(bool directory = false);

  signals:
    // A single click. A window that has preview tabs shows the file in one.
    void fileOpenRequested(const QString& path);
    // A double click: the file stays open in its own tab.
    void fileKeepRequested(const QString& path);
    // After an inline rename. Tabs at or under `from` now belong at `to`.
    void pathRenamed(const QString& from, const QString& to);
    // After a file or folder went to the Trash.
    void pathTrashed(const QString& path);
    void gitDiffRequested(const QString& path);
    void openFolderRequested();

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void showEvent(QShowEvent* event) override;

  private:
    void applyPendingRoot();
    void installRowDelegate();
    QHash<QString, QString> fileStatuses_;
    void activateIndex(const QModelIndex& index);
    void showContextMenu(const QPoint& position);
    void commitNewEntry();
    QWidget* entryRow_{nullptr};
    QLineEdit* entryName_{nullptr};
    QLabel* entryLocation_{nullptr};
    faifo::Banner* entryError_{nullptr};
    QString entryParent_;
    bool entryDirectory_{false};
    void renameSelected();
    void moveSelectedToTrash();
    void openContainingFolder();
    void copySelectedPath();
    void copySelectedRelativePath();
    // Copy, Cut and Paste put files on the system clipboard, so Finder can paste them too and
    // files copied there paste here. A cut entry moves when pasted.
    void copySelectedToClipboard(bool cut);
    void pasteFromClipboard();
    [[nodiscard]] bool canPaste() const;
    bool handleClipboardKey(QKeyEvent* event);
    // Moves or copies entries into a folder of the tree; moves report pathRenamed.
    bool transferInto(const QStringList& paths, bool move, const QString& directory);
    QFileSystemModel* createModel();
    // The open folder's entries, whichever model lists them.
    [[nodiscard]] QString pathAt(const QModelIndex& index) const;
    [[nodiscard]] bool isDirectoryAt(const QModelIndex& index) const;
    [[nodiscard]] QModelIndex indexOfPath(const QString& path) const;
    [[nodiscard]] bool isFolder(const QString& path) const;
    [[nodiscard]] bool isFile(const QString& path) const;
    [[nodiscard]] QString absolutePath(const QString& path) const;
    [[nodiscard]] bool onMachine() const { return machineModel_ != nullptr; }
    // Creates or trashes an entry on the machine; false with `error` set when it could not.
    bool createOnMachine(const QString& path, bool directory, QString* error);
    void trashOnMachine(const QString& path);
    void setShowHiddenFiles(bool show);
    void refresh();
    bool tryRevealPath(const QString& path);
    [[nodiscard]] QString selectedPath() const;
    [[nodiscard]] QString targetDirectory() const;

    QFileSystemModel* model_{nullptr};
    QPointer<WorkspaceFileSystem> fileSystem_;
    WorkspaceFileTreeModel* machineModel_{nullptr};
    QTreeView* tree_{nullptr};
    QStackedWidget* pages_{nullptr};
    QWidget* emptyPage_{nullptr};
    faifo::FileRow* rootRow_{nullptr};
    QString rootPath_;
    QString pendingReveal_;
    QString cutPath_;
    bool rootPending_{false};
    bool showHiddenFiles_{false};
    std::function<int(const QString& path)> unsavedTabs_;
};

} // namespace faifocode
