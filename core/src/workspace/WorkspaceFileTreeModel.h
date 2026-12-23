#pragma once

#include <QAbstractItemModel>
#include <QPointer>

#include <memory>
#include <vector>

namespace faifocode {

class WorkspaceFileSystem;

// ADR 0144 phase 3: the Explorer's tree for a folder on another machine, read through its
// WorkspaceFileSystem. Its top-level rows are the folder's entries; a folder lists its entries
// when the tree first expands it. Folders come first, then files, each in natural name order.
class WorkspaceFileTreeModel final : public QAbstractItemModel {
    Q_OBJECT

  public:
    explicit WorkspaceFileTreeModel(WorkspaceFileSystem* fileSystem, QObject* parent = nullptr);
    ~WorkspaceFileTreeModel() override;

    void setRootPath(const QString& path);
    [[nodiscard]] QString rootPath() const;
    void setShowHidden(bool show);
    // Lists every folder already listed again, keeping the rows that are still there.
    void refresh();
    // Lists `directory` again when its entries are shown.
    void refreshDirectory(const QString& directory);

    [[nodiscard]] QString filePath(const QModelIndex& index) const;
    [[nodiscard]] bool isDir(const QModelIndex& index) const;
    // Invalid for the root folder and for an entry whose folder has not been listed yet.
    [[nodiscard]] QModelIndex index(const QString& path) const;

    [[nodiscard]] QModelIndex index(int row, int column,
                                    const QModelIndex& parent = {}) const override;
    [[nodiscard]] QModelIndex parent(const QModelIndex& child) const override;
    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] int columnCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] bool setData(const QModelIndex& index, const QVariant& value, int role) override;
    [[nodiscard]] Qt::ItemFlags flags(const QModelIndex& index) const override;
    [[nodiscard]] bool hasChildren(const QModelIndex& parent = {}) const override;
    [[nodiscard]] bool canFetchMore(const QModelIndex& parent) const override;
    void fetchMore(const QModelIndex& parent) override;

  signals:
    // `path`'s entries are in the model.
    void directoryLoaded(const QString& path);
    // After an inline rename, as QFileSystemModel reports one.
    void fileRenamed(const QString& directory, const QString& oldName, const QString& newName);
    void operationFailed(const QString& title, const QString& message);

  private:
    struct Node;
    struct Entry;

    [[nodiscard]] Node* nodeAt(const QModelIndex& index) const;
    [[nodiscard]] QModelIndex indexOf(Node* node) const;
    [[nodiscard]] QString pathOf(const Node* node) const;
    [[nodiscard]] Node* nodeFor(const QString& path) const;
    void load(Node* node);
    // Tells the file system which folders' entries the tree holds.
    void reportShown();
    void apply(Node* node, std::vector<Entry> entries);

    QPointer<WorkspaceFileSystem> fileSystem_;
    std::unique_ptr<Node> root_;
    bool showHidden_{false};
    // Bumped when the root changes, so a listing of the previous folder is dropped.
    quint64 generation_{0};
};

} // namespace faifocode
