#include "workspace/WorkspaceFileTreeModel.h"

#include "core/WorkspaceFileSystem.h"
#include <QCollator>
#include <QDir>

#include <algorithm>
#include <utility>

namespace faifocode {

struct WorkspaceFileTreeModel::Entry {
    QString name;
    bool directory{false};
};

struct WorkspaceFileTreeModel::Node {
    QString name;
    bool directory{true};
    Node* parent{nullptr};
    std::vector<std::unique_ptr<Node>> children;
    bool listed{false};
    bool listing{false};
    // The folder changed while it was being listed, so that listing may already be old.
    bool changedWhileListing{false};

    [[nodiscard]] int row() const {
        if (parent == nullptr)
            return 0;
        for (std::size_t index = 0; index < parent->children.size(); ++index)
            if (parent->children[index].get() == this)
                return static_cast<int>(index);
        return 0;
    }
};

namespace {

bool before(const QCollator& collator, const QString& leftName, bool leftDirectory,
            const QString& rightName, bool rightDirectory) {
    if (leftDirectory != rightDirectory)
        return leftDirectory;
    return collator.compare(leftName, rightName) < 0;
}

QCollator naturalCollator() {
    QCollator collator;
    collator.setNumericMode(true);
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    return collator;
}

} // namespace

WorkspaceFileTreeModel::WorkspaceFileTreeModel(WorkspaceFileSystem* fileSystem, QObject* parent)
    : QAbstractItemModel(parent), fileSystem_(fileSystem), root_(std::make_unique<Node>()) {
    if (!fileSystem_)
        return;
    connect(fileSystem_, &WorkspaceFileSystem::directoryChanged, this,
            &WorkspaceFileTreeModel::refreshDirectory);
    connect(fileSystem_, &WorkspaceFileSystem::contentsUnknown, this,
            &WorkspaceFileTreeModel::refresh);
}

WorkspaceFileTreeModel::~WorkspaceFileTreeModel() = default;

void WorkspaceFileTreeModel::setRootPath(const QString& path) {
    beginResetModel();
    ++generation_;
    root_ = std::make_unique<Node>();
    root_->name = QDir::cleanPath(path);
    endResetModel();
    if (root_->name.isEmpty())
        reportShown();
    else
        load(root_.get());
}

QString WorkspaceFileTreeModel::rootPath() const { return root_->name; }

void WorkspaceFileTreeModel::setShowHidden(const bool show) {
    if (showHidden_ == show)
        return;
    showHidden_ = show;
    refresh();
}

void WorkspaceFileTreeModel::refresh() {
    if (root_->name.isEmpty())
        return;
    std::vector<Node*> pending{root_.get()};
    while (!pending.empty()) {
        Node* node = pending.back();
        pending.pop_back();
        if (!node->directory || !node->listed)
            continue;
        load(node);
        for (const auto& child : node->children)
            pending.push_back(child.get());
    }
}

void WorkspaceFileTreeModel::refreshDirectory(const QString& directory) {
    Node* node = nodeFor(directory);
    if (node != nullptr && node->directory && (node->listed || node->listing))
        load(node);
}

void WorkspaceFileTreeModel::reportShown() {
    if (!fileSystem_)
        return;
    QStringList directories;
    std::vector<const Node*> pending{root_.get()};
    while (!pending.empty()) {
        const Node* node = pending.back();
        pending.pop_back();
        if (!node->directory || !node->listed)
            continue;
        directories.append(pathOf(node));
        for (const auto& child : node->children)
            pending.push_back(child.get());
    }
    fileSystem_->showDirectories(directories);
}

QString WorkspaceFileTreeModel::filePath(const QModelIndex& index) const {
    return pathOf(index.isValid() ? nodeAt(index) : root_.get());
}

bool WorkspaceFileTreeModel::isDir(const QModelIndex& index) const {
    return !index.isValid() || nodeAt(index)->directory;
}

QModelIndex WorkspaceFileTreeModel::index(const QString& path) const {
    Node* node = nodeFor(path);
    return node == nullptr ? QModelIndex{} : indexOf(node);
}

QModelIndex WorkspaceFileTreeModel::index(const int row, const int column,
                                          const QModelIndex& parent) const {
    const Node* node = parent.isValid() ? nodeAt(parent) : root_.get();
    if (column != 0 || row < 0 || row >= static_cast<int>(node->children.size()))
        return {};
    return createIndex(row, column, node->children[static_cast<std::size_t>(row)].get());
}

QModelIndex WorkspaceFileTreeModel::parent(const QModelIndex& child) const {
    if (!child.isValid())
        return {};
    Node* parent = nodeAt(child)->parent;
    return parent == root_.get() || parent == nullptr ? QModelIndex{} : indexOf(parent);
}

int WorkspaceFileTreeModel::rowCount(const QModelIndex& parent) const {
    if (parent.column() > 0)
        return 0;
    const Node* node = parent.isValid() ? nodeAt(parent) : root_.get();
    return static_cast<int>(node->children.size());
}

int WorkspaceFileTreeModel::columnCount(const QModelIndex&) const { return 1; }

QVariant WorkspaceFileTreeModel::data(const QModelIndex& index, const int role) const {
    if (!index.isValid())
        return {};
    const Node* node = nodeAt(index);
    if (role == Qt::DisplayRole || role == Qt::EditRole)
        return node->name;
    if (role == Qt::ToolTipRole)
        return pathOf(node);
    return {};
}

bool WorkspaceFileTreeModel::setData(const QModelIndex& index, const QVariant& value,
                                     const int role) {
    if (!index.isValid() || role != Qt::EditRole || !fileSystem_)
        return false;
    Node* node = nodeAt(index);
    const QString name = value.toString().trimmed();
    if (name == node->name)
        return false;
    if (name.isEmpty() || name == "." || name == ".." || name.contains('/') ||
        name.contains('\\')) {
        emit operationFailed(tr("Rename"), tr("Enter a name without slashes."));
        return false;
    }
    const QString directory = pathOf(node->parent);
    const QString oldName = node->name;
    const auto result =
        fileSystem_->rename(QDir(directory).filePath(oldName), QDir(directory).filePath(name));
    if (!result.ok) {
        emit operationFailed(tr("Rename"), result.error);
        return false;
    }
    emit fileRenamed(directory, oldName, name);
    return true;
}

Qt::ItemFlags WorkspaceFileTreeModel::flags(const QModelIndex& index) const {
    if (!index.isValid())
        return Qt::NoItemFlags;
    return Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable |
           (nodeAt(index)->directory ? Qt::NoItemFlags : Qt::ItemNeverHasChildren);
}

bool WorkspaceFileTreeModel::hasChildren(const QModelIndex& parent) const {
    const Node* node = parent.isValid() ? nodeAt(parent) : root_.get();
    return node->directory && (!node->listed || !node->children.empty());
}

bool WorkspaceFileTreeModel::canFetchMore(const QModelIndex& parent) const {
    const Node* node = parent.isValid() ? nodeAt(parent) : root_.get();
    return node->directory && !node->listed && !node->listing && !root_->name.isEmpty();
}

void WorkspaceFileTreeModel::fetchMore(const QModelIndex& parent) {
    load(parent.isValid() ? nodeAt(parent) : root_.get());
}

WorkspaceFileTreeModel::Node* WorkspaceFileTreeModel::nodeAt(const QModelIndex& index) const {
    return static_cast<Node*>(index.internalPointer());
}

QModelIndex WorkspaceFileTreeModel::indexOf(Node* node) const {
    return node == root_.get() ? QModelIndex{} : createIndex(node->row(), 0, node);
}

QString WorkspaceFileTreeModel::pathOf(const Node* node) const {
    QStringList parts;
    for (; node != root_.get() && node != nullptr; node = node->parent)
        parts.prepend(node->name);
    parts.prepend(root_->name);
    return parts.join('/');
}

WorkspaceFileTreeModel::Node* WorkspaceFileTreeModel::nodeFor(const QString& path) const {
    const QString cleaned = QDir::cleanPath(path);
    const QString& root = root_->name;
    if (root.isEmpty())
        return nullptr;
    if (cleaned == root)
        return root_.get();
    const QString prefix = root.endsWith('/') ? root : root + '/';
    if (!cleaned.startsWith(prefix))
        return nullptr;
    Node* node = root_.get();
    for (const QString& part : cleaned.mid(prefix.size()).split('/', Qt::SkipEmptyParts)) {
        const auto found = std::find_if(
            node->children.begin(), node->children.end(),
            [&part](const std::unique_ptr<Node>& child) { return child->name == part; });
        if (found == node->children.end())
            return nullptr;
        node = found->get();
    }
    return node;
}

void WorkspaceFileTreeModel::load(Node* node) {
    if (!fileSystem_)
        return;
    if (node->listing) {
        node->changedWhileListing = true;
        return;
    }
    node->listing = true;
    const QString path = pathOf(node);
    const quint64 generation = generation_;
    fileSystem_->list(path, this, [this, path, generation](const auto& listing) {
        if (generation != generation_)
            return;
        Node* current = nodeFor(path);
        if (current == nullptr)
            return;
        current->listing = false;
        const bool again = std::exchange(current->changedWhileListing, false);
        if (!listing.ok) {
            // A folder removed meanwhile disappears from its parent's next listing.
            current->listed = true;
            reportShown();
            emit directoryLoaded(path);
            return;
        }
        std::vector<Entry> entries;
        for (const auto& entry : listing.entries)
            if (showHidden_ || !entry.name.startsWith('.'))
                entries.push_back({entry.name, entry.directory});
        apply(current, std::move(entries));
        reportShown();
        if (again)
            load(current);
        emit directoryLoaded(path);
    });
}

// Removes the rows that went away and inserts the new ones in order, so expanded folders and
// the selection stay where they are.
void WorkspaceFileTreeModel::apply(Node* node, std::vector<Entry> entries) {
    const QCollator collator = naturalCollator();
    std::sort(entries.begin(), entries.end(), [&collator](const Entry& left, const Entry& right) {
        return before(collator, left.name, left.directory, right.name, right.directory);
    });
    const QModelIndex parent = indexOf(node);
    for (int row = static_cast<int>(node->children.size()) - 1; row >= 0; --row) {
        const Node* child = node->children[static_cast<std::size_t>(row)].get();
        const bool kept = std::any_of(entries.begin(), entries.end(), [child](const Entry& entry) {
            return entry.name == child->name && entry.directory == child->directory;
        });
        if (kept)
            continue;
        beginRemoveRows(parent, row, row);
        node->children.erase(node->children.begin() + row);
        endRemoveRows();
    }
    for (const Entry& entry : entries) {
        const auto present = std::any_of(
            node->children.begin(), node->children.end(),
            [&entry](const std::unique_ptr<Node>& child) { return child->name == entry.name; });
        if (present)
            continue;
        const auto position = std::find_if(node->children.begin(), node->children.end(),
                                           [&collator, &entry](const std::unique_ptr<Node>& child) {
                                               return before(collator, entry.name, entry.directory,
                                                             child->name, child->directory);
                                           });
        const int row = static_cast<int>(position - node->children.begin());
        auto child = std::make_unique<Node>();
        child->name = entry.name;
        child->directory = entry.directory;
        child->parent = node;
        child->listed = !entry.directory;
        beginInsertRows(parent, row, row);
        node->children.insert(node->children.begin() + row, std::move(child));
        endInsertRows();
    }
    node->listed = true;
}

} // namespace faifocode
