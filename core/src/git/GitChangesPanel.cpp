#include "git/GitChangesPanel.h"
#include "core/WorkspaceFileSystem.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoChrome.h"
#include "FaifoControlRecipes.h"
#include "FaifoEmptyState.h"
#include "FaifoIcon.h"
#include "FaifoIcons.h"
#include "FaifoSurfaceRecipes.h"
#include "ui/MessageDialog.h"
#include "ui/Theme.h"
#include "workspace/TreeRowColumns.h"
#include <QAbstractItemView>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QSet>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>
#include <algorithm>
#include <functional>
#include <utility>
#include <vector>

namespace faifocode {
namespace {

constexpr int pathRole = Qt::UserRole;
constexpr int diffModeRole = Qt::UserRole + 1;
constexpr int subtitleRole = Qt::UserRole + 2;
constexpr int countRole = Qt::UserRole + 3;
constexpr int untrackedRole = Qt::UserRole + 4;
constexpr int revisionRole = Qt::UserRole + 8;
constexpr int kindRole = Qt::UserRole + 5;
constexpr int depthRole = Qt::UserRole + 6;
constexpr int folderKeyRole = Qt::UserRole + 7;

// A group header ("Changes"), a folder from the changed paths, or a changed file.
enum class RowKind { Group, Folder, File };

RowKind rowKind(const QModelIndex& index) {
    return index.parent().isValid()
               ? static_cast<RowKind>(index.siblingAtColumn(0).data(kindRole).toInt())
               : RowKind::Group;
}

bool isFile(const QTreeWidgetItem* item) {
    return item != nullptr && item->parent() != nullptr &&
           static_cast<RowKind>(item->data(0, kindRole).toInt()) == RowKind::File;
}

bool isFolder(const QTreeWidgetItem* item) {
    return item != nullptr && item->parent() != nullptr &&
           static_cast<RowKind>(item->data(0, kindRole).toInt()) == RowKind::Folder;
}

// Visits every row under the groups, depth first.
template <typename Visit> void forEachRow(QTreeWidgetItem* parent, Visit&& visit) {
    for (int child = 0; child < parent->childCount(); ++child) {
        auto* item = parent->child(child);
        visit(item);
        forEachRow(item, visit);
    }
}

// The kit row recipes rendered over the Git item model keep keyboard selection and
// refresh identity without allocating a FileRow widget for every changed file.
class SourceControlDelegate final : public QStyledItemDelegate {
  public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex& index) const override {
        auto& a = faifo::Appearance::instance();
        const auto kind = rowKind(index);
        const auto file = faifo::fileRowRecipe(false, {}, a.theme());
        const qreal height = kind == RowKind::Group
                                 ? faifo::groupHeaderRecipe(false, {}, a.theme()).height
                             : kind == RowKind::Folder ? file.folderHeight
                                                       : file.height;
        return {0, qRound(a.scaled(height))};
    }
    void paint(QPainter* p, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        auto& a = faifo::Appearance::instance();
        const auto px = [&a](qreal n) { return qRound(a.scaled(n)); };
        const auto kind = rowKind(index);
        const bool group = kind == RowKind::Group;
        const bool folder = kind == RowKind::Folder;
        if ((group || folder) && index.column() != 0)
            return;
        const bool selected = option.state.testFlag(QStyle::State_Selected);
        const auto r = faifo::fileRowRecipe(selected,
                                            {option.state.testFlag(QStyle::State_MouseOver), false,
                                             true, option.state.testFlag(QStyle::State_HasFocus)},
                                            a.theme());
        const auto g = faifo::groupHeaderRecipe(false, {}, a.theme());
        p->save();
        p->setClipRect(option.rect);
        p->fillRect(option.rect, r.background);
        QFont font = option.font;
        font.setPixelSize(px(group ? g.fontPixels : r.fontPixels));
        font.setWeight(group ? QFont::Weight(g.fontWeight) : QFont::Normal);
        p->setFont(font);
        if (index.column() == 1) {
            p->setPen(themeTokenColor(index.siblingAtColumn(0).data(diffModeRole).toInt() ==
                                              int(GitDiffMode::Staged)
                                          ? QStringLiteral("positive")
                                          : QStringLiteral("warning"),
                                      a.theme() == faifo::Theme::Dark));
            p->drawText(option.rect, Qt::AlignCenter, index.data().toString());
        } else {
            const int icon = px(group ? g.iconSize : r.iconSize);
            const qreal ratio = p->device()->devicePixelRatioF();
            const bool open = option.state.testFlag(QStyle::State_Open);
            const int left = option.rect.left();
            const int centre = option.rect.center().y();
            int textX = 0;
            QString title = index.data().toString();
            if (group) {
                const auto columns = tree_rows::sourceControlColumns(r, g, px);
                p->drawPixmap(left + columns.groupChevron, centre - icon / 2,
                              faifo::Icons::pixmap(faifo::Icons::codeForLucide(
                                                       open ? u"chevron-down" : u"chevron-right"),
                                                   icon, ratio, g.text));
                textX = columns.groupText;
                title += QStringLiteral("  %1").arg(index.data(countRole).toInt());
            } else {
                // Folders and files as in the Explorer: a file keeps the folder's chevron slot
                // free, and each ancestor folder leaves a faint guide.
                const int depth = index.siblingAtColumn(0).data(depthRole).toInt();
                const auto columns = tree_rows::explorerColumns(r, depth, px);
                const QColor guide = tree_rows::indentGuideColor(a.theme());
                for (int level = 0; level < depth; ++level)
                    p->fillRect(QRect(left + tree_rows::indentGuide(r, level, px),
                                      option.rect.top(), 1, option.rect.height()),
                                guide);
                if (folder) {
                    const int chevron = px(r.chevronSize);
                    p->drawPixmap(
                        left + columns.chevron, centre - chevron / 2,
                        faifo::Icons::pixmap(
                            faifo::Icons::codeForLucide(open ? u"chevron-down" : u"chevron-right"),
                            chevron, ratio, r.text));
                }
                const QString code = faifo::Icons::codeForLucide(!folder ? u"file"
                                                                 : open  ? u"folder-open"
                                                                         : u"folder");
                p->drawPixmap(left + columns.icon, centre - icon / 2,
                              faifo::Icons::pixmap(code, icon, ratio, r.text));
                textX = columns.text;
            }
            const QRect text = option.rect.adjusted(textX, 0, -px(r.spacing), 0);
            p->setPen(group ? g.text : r.text);
            p->drawText(text, Qt::AlignLeft | Qt::AlignVCenter,
                        QFontMetrics(font).elidedText(title, Qt::ElideMiddle, text.width()));
        }
        if (r.focusRing.alpha()) {
            p->setPen(r.focusRing);
            p->setBrush(Qt::NoBrush);
            p->drawRect(option.rect.adjusted(0, 0, -1, -1));
        }
        p->restore();
    }
};

QString statusLabel(const GitFileStatus& status, const GitDiffMode mode) {
    if (status.untracked) {
        return QStringLiteral("U");
    }

    const QChar code = mode == GitDiffMode::Staged ? status.indexCode : status.worktreeCode;
    if (code == QLatin1Char('?')) {
        return QStringLiteral("U");
    }
    return QString(code);
}

// A renamed file names where it came from beside its new name.
QString fileLabel(const GitFileStatus& status) {
    const QString name = QFileInfo(status.path).fileName();
    return status.originalPath.isEmpty()
               ? name
               : QStringLiteral("%1  ←  %2").arg(name, status.originalPath);
}

// The changed paths of one group as folders: a folder with a single subfolder and no files
// of its own folds into "src / agent / qml", as in the mock.
struct FolderNode final {
    std::vector<std::pair<QString, FolderNode>> folders;
    QVector<const GitFileStatus*> files;

    FolderNode& folder(const QString& name) {
        for (auto& [existing, node] : folders)
            if (existing == name)
                return node;
        return folders.emplace_back(name, FolderNode{}).second;
    }
};

FolderNode folderTree(const QVector<const GitFileStatus*>& files) {
    FolderNode root;
    for (const auto* status : files) {
        FolderNode* node = &root;
        const QStringList parts = status->path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
        for (qsizetype part = 0; part + 1 < parts.size(); ++part)
            node = &node->folder(parts.at(part));
        node->files.append(status);
    }
    return root;
}

} // namespace

GitChangesPanel::GitChangesPanel(QWidget* parent)
    : QWidget(parent), repositoryLabel_(new QLabel(this)), branchLabel_(new QLabel(this)),
      repositorySummary_(new QWidget(this)), empty_(new faifo::EmptyState),
      pages_(new QStackedWidget(this)), tree_(new QTreeWidget(this)) {
    setProperty("kvRole", QStringLiteral("explorer"));
    setAttribute(Qt::WA_StyledBackground, true);
    setMinimumWidth(210);

    repositoryLabel_->setObjectName(QStringLiteral("sourceControlRepositoryName"));
    repositoryLabel_->setProperty("kvRole", QStringLiteral("gitRepositoryName"));
    branchLabel_->setObjectName(QStringLiteral("sourceControlBranch"));
    branchLabel_->setProperty("kvRole", QStringLiteral("gitRepositoryBranch"));
    branchLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

    auto* header = new faifo::PaneHeader(tr("SOURCE CONTROL"), {}, this);
    header->setObjectName(QStringLiteral("sourceControlHeader"));
    auto* refreshButton =
        new faifo::IconButton(faifo::Icons::icon(faifo::Icons::codeForLucide(u"refresh-cw")),
                              tr("Refresh Git status"), header);
    header->actions()->addWidget(refreshButton);

    auto* repositoryLayout = new QHBoxLayout(repositorySummary_);
    repositoryLayout->setContentsMargins(14, 10, 14, 19);
    repositoryLayout->setSpacing(8);
    repositoryLayout->addWidget(
        new faifo::Icon(faifo::Icons::codeForLucide(u"folder"), 18, repositorySummary_), 0,
        Qt::AlignTop);
    auto* repositoryText = new QVBoxLayout;
    repositoryText->setContentsMargins(0, 0, 0, 0);
    repositoryText->setSpacing(4);
    repositoryText->addWidget(repositoryLabel_);
    repositoryText->addWidget(branchLabel_);
    repositoryLayout->addLayout(repositoryText, 1);

    empty_->setObjectName(QStringLiteral("sourceControlEmpty"));
    empty_->layout()->setContentsMargins(12, 0, 12, 0);

    tree_->setProperty("kvRole", QStringLiteral("gitChanges"));
    tree_->setObjectName(QStringLiteral("sourceControlFiles"));
    tree_->setHeaderHidden(true);
    tree_->setRootIsDecorated(false);
    tree_->setIndentation(0);
    tree_->setUniformRowHeights(false);
    tree_->setItemDelegate(new SourceControlDelegate(tree_));
    tree_->setSelectionMode(QAbstractItemView::SingleSelection);
    tree_->setContextMenuPolicy(Qt::CustomContextMenu);
    tree_->setColumnCount(2);
    tree_->header()->setStretchLastSection(false);
    tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tree_->header()->setSectionResizeMode(1, QHeaderView::Fixed);
    tree_->header()->resizeSection(1, qRound(faifo::Appearance::instance().scaled(32)));
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, tree_, [this] {
        tree_->header()->resizeSection(1, qRound(faifo::Appearance::instance().scaled(32)));
        tree_->doItemsLayout();
    });

    pages_->addWidget(empty_);
    pages_->addWidget(tree_);
    pages_->setCurrentWidget(empty_);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(header);
    layout->addWidget(repositorySummary_);
    createCommitControls(layout);
    layout->addWidget(pages_, 1);

    connect(refreshButton, &QAbstractButton::clicked, this, &GitChangesPanel::refreshRequested);
    connect(tree_, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) {
        if (item != nullptr && !isFile(item)) {
            item->setExpanded(!item->isExpanded());
            return;
        }
        requestItemDiff(item);
    });
    // A folder the user closed stays closed when Git refreshes the list.
    connect(tree_, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem* item) {
        if (isFolder(item))
            collapsedFolders_.insert(item->data(0, folderKeyRole).toString());
    });
    connect(tree_, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* item) {
        if (isFolder(item))
            collapsedFolders_.remove(item->data(0, folderKeyRole).toString());
    });
    connect(tree_, &QTreeWidget::itemActivated, this,
            [this](QTreeWidgetItem* item) { openItem(item); });
    connect(tree_, &QTreeWidget::customContextMenuRequested, this,
            &GitChangesPanel::showContextMenu);

    setSnapshot({});
}

void GitChangesPanel::setSnapshot(const GitSnapshot& snapshot) {
    hasStagedChanges_ = std::any_of(snapshot.files.cbegin(), snapshot.files.cend(),
                                    [](const auto& file) { return file.hasStagedChange(); });
    updateCommitEnabled();
    // Refreshes run on every save and Git change; keep the user's place in the list.
    const QTreeWidgetItem* previous = tree_->currentItem();
    const bool hadFile = isFile(previous);
    const QString selectedPath = hadFile ? previous->data(0, pathRole).toString() : QString{};
    const int selectedMode = hadFile ? previous->data(0, diffModeRole).toInt() : -1;
    const int scrollPosition = tree_->verticalScrollBar()->value();
    tree_->clear();

    // Nothing can be committed without Git.
    commitControls_->setVisible(!snapshot.gitMissing);
    if (!snapshot.isRepository()) {
        repositoryLabel_->clear();
        branchLabel_->clear();
        repositorySummary_->hide();
        if (snapshot.gitMissing)
            showGitMissing();
        else
            showEmpty(QStringLiteral("No Git repository"));
        return;
    }

    repositorySummary_->show();
    repositoryLabel_->setText(QFileInfo(snapshot.repositoryRoot).fileName());
    branchLabel_->setText(snapshot.branch.isEmpty() ? snapshot.head.left(8) : snapshot.branch);
    branchLabel_->setToolTip(hintPath(snapshot.repositoryRoot));

    QVector<const GitFileStatus*> staged;
    QVector<const GitFileStatus*> unstaged;
    staged.reserve(snapshot.files.size());
    unstaged.reserve(snapshot.files.size());
    for (const auto& file : snapshot.files) {
        if (file.hasStagedChange()) {
            staged.append(&file);
        }
        if (file.hasUnstagedChange()) {
            unstaged.append(&file);
        }
    }

    if (staged.isEmpty() && unstaged.isEmpty()) {
        showEmpty(QStringLiteral("No changes"));
        return;
    }

    addGroup(QStringLiteral("Changes"), unstaged, GitDiffMode::Unstaged, snapshot.repositoryRoot);
    addGroup(QStringLiteral("Staged Changes"), staged, GitDiffMode::Staged,
             snapshot.repositoryRoot);
    // Opening rows emits itemExpanded, which must not forget the folders the user closed.
    const QSet<QString> collapsed = collapsedFolders_;
    {
        const QSignalBlocker blocker(tree_);
        tree_->expandAll();
        for (int group = 0; group < tree_->topLevelItemCount(); ++group)
            forEachRow(tree_->topLevelItem(group), [&collapsed](QTreeWidgetItem* item) {
                if (isFolder(item) && collapsed.contains(item->data(0, folderKeyRole).toString()))
                    item->setExpanded(false);
            });
    }
    pages_->setCurrentWidget(tree_);
    if (hadFile) {
        for (int group = 0; group < tree_->topLevelItemCount(); ++group)
            forEachRow(tree_->topLevelItem(group), [&](QTreeWidgetItem* item) {
                if (isFile(item) && item->data(0, pathRole).toString() == selectedPath &&
                    item->data(0, diffModeRole).toInt() == selectedMode)
                    tree_->setCurrentItem(item);
            });
    }
    tree_->verticalScrollBar()->setValue(scrollPosition);
}

void GitChangesPanel::focusChanges() {
    tree_->setFocus();
    if (isFile(tree_->currentItem()))
        return;
    // The first file in reading order, opening its folders if the user closed them.
    for (QTreeWidgetItemIterator it(tree_); *it != nullptr; ++it) {
        if (isFile(*it)) {
            for (auto* parent = (*it)->parent(); parent != nullptr; parent = parent->parent())
                parent->setExpanded(true);
            tree_->setCurrentItem(*it);
            return;
        }
    }
}

void GitChangesPanel::addGroup(const QString& title, const QVector<const GitFileStatus*>& files,
                               const GitDiffMode mode, const QString& repositoryRoot) {
    if (files.isEmpty()) {
        return;
    }

    auto* group = new QTreeWidgetItem(tree_);
    group->setText(0, title);
    group->setData(0, countRole, files.size());
    group->setFirstColumnSpanned(true);
    group->setFlags(Qt::ItemIsEnabled);
    group->setSizeHint(0, QSize(0, 40));

    const QString groupKey = QString::number(static_cast<int>(mode));
    const auto addFile = [&](QTreeWidgetItem* parent, const GitFileStatus& status,
                             const int depth) {
        auto* item = new QTreeWidgetItem(parent);
        const QString absolutePath = QDir(repositoryRoot).filePath(status.path);
        const QString folder = QFileInfo(status.path).path();
        item->setText(0, fileLabel(status));
        item->setData(0, subtitleRole, folder == QStringLiteral(".") ? QString{} : folder);
        item->setText(1, statusLabel(status, mode));
        item->setTextAlignment(1, Qt::AlignCenter);
        item->setData(0, kindRole, static_cast<int>(RowKind::File));
        item->setData(0, depthRole, depth);
        item->setData(0, pathRole, absolutePath);
        item->setData(0, diffModeRole, static_cast<int>(mode));
        item->setData(0, untrackedRole, status.untracked);
        item->setData(0, revisionRole, status.revision);
        item->setToolTip(0, hintPath(absolutePath));
        item->setToolTip(1, mode == GitDiffMode::Staged ? QStringLiteral("Staged change")
                                                        : QStringLiteral("Working tree change"));
    };
    std::function<void(QTreeWidgetItem*, FolderNode&, int, const QString&)> addFolder =
        [&](QTreeWidgetItem* parent, FolderNode& node, const int depth, const QString& path) {
            std::sort(node.folders.begin(), node.folders.end(),
                      [](const auto& left, const auto& right) {
                          return QString::compare(left.first, right.first, Qt::CaseInsensitive) < 0;
                      });
            for (auto& [name, child] : node.folders) {
                QString label = name;
                QString childPath = path.isEmpty() ? name : path + QLatin1Char('/') + name;
                FolderNode* folded = &child;
                while (folded->files.isEmpty() && folded->folders.size() == 1) {
                    auto& only = folded->folders.front();
                    label += QStringLiteral(" / ") + only.first;
                    childPath += QLatin1Char('/') + only.first;
                    folded = &only.second;
                }
                auto* item = new QTreeWidgetItem(parent);
                item->setText(0, label);
                item->setFirstColumnSpanned(true);
                item->setFlags(Qt::ItemIsEnabled);
                item->setData(0, kindRole, static_cast<int>(RowKind::Folder));
                item->setData(0, depthRole, depth);
                item->setData(0, folderKeyRole, groupKey + QLatin1Char(':') + childPath);
                item->setToolTip(0, hintPath(childPath));
                addFolder(item, *folded, depth + 1, childPath);
            }
            for (const auto* status : node.files)
                addFile(parent, *status, depth);
        };
    FolderNode root = folderTree(files);
    addFolder(group, root, 0, {});
}

void GitChangesPanel::setFileSystem(WorkspaceFileSystem* fileSystem) { fileSystem_ = fileSystem; }

QString GitChangesPanel::hintPath(const QString& path) const {
    // Only this computer's paths take this computer's separators.
    return fileSystem_ ? path : QDir::toNativeSeparators(path);
}

bool GitChangesPanel::openable(const QString& path) const {
    if (!fileSystem_)
        return QFileInfo::exists(path);
    const auto status = fileSystem_->stat(path);
    return status.ok && status.exists && !status.directory;
}

void GitChangesPanel::showContextMenu(const QPoint& position) {
    auto* item = tree_->itemAt(position);
    if (!isFile(item)) {
        return;
    }
    tree_->setCurrentItem(item);

    const QString path = item->data(0, pathRole).toString();
    const auto mode = static_cast<GitDiffMode>(item->data(0, diffModeRole).toInt());
    // The nested menu event loop can deliver a refresh that deletes the item.
    QMenu menu;
    auto* diffAction = menu.addAction(QStringLiteral("View Diff"));
    connect(diffAction, &QAction::triggered, this,
            [this, path, mode] { emit diffRequested(path, mode); });
    auto* openAction = menu.addAction(QStringLiteral("Open File"));
    openAction->setEnabled(openable(path));
    connect(openAction, &QAction::triggered, this, [this, path] {
        if (openable(path))
            emit fileOpenRequested(path);
    });
    auto* stageAction =
        menu.addAction(mode == GitDiffMode::Staged ? tr("Unstage File") : tr("Stage File"));
    stageAction->setEnabled(!mutationRunning_);
    connect(stageAction, &QAction::triggered, this, [this, path, mode] {
        if (mode == GitDiffMode::Staged)
            emit unstageRequested(path);
        else
            emit stageRequested(path);
    });
    if (mode != GitDiffMode::Staged) {
        const bool untracked = item->data(0, untrackedRole).toBool();
        auto* discardAction = menu.addAction(tr("Discard Changes"));
        // The revision is read now: a refresh while the question is open must not widen the answer.
        const QString revision = item->data(0, revisionRole).toString();
        const bool supported = !fileSystem_ || !revision.isEmpty();
        discardAction->setEnabled(!mutationRunning_ && supported);
        if (!supported) {
            menu.setToolTipsVisible(true);
            discardAction->setToolTip(tr("%1 can't discard this change from here. Update "
                                         "FaifoEngine there, or use a terminal.")
                                          .arg(fileSystem_->machineName()));
        }
        connect(discardAction, &QAction::triggered, this, [this, path, untracked, revision] {
            // A new file goes to the Trash; a tracked one returns to its staged or committed
            // text, which nothing can undo.
            const QString name = QFileInfo(path).fileName();
            const auto answer = message_dialog::warning(
                this, tr("Discard Changes"),
                untracked && fileSystem_ ? tr("Move the new file %1 to the Trash on %2?")
                                               .arg(name, fileSystem_->machineName())
                : untracked ? tr("Move the new file %1 to the Trash?").arg(name)
                            : tr("Discard the changes to %1? This can't be undone.").arg(name),
                QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel);
            if (answer == QMessageBox::Discard)
                emit discardRequested(path, revision);
        });
    }
    menu.addSeparator();
    auto* copyPathAction = menu.addAction(QStringLiteral("Copy Path"));
    connect(copyPathAction, &QAction::triggered, this,
            [path] { QApplication::clipboard()->setText(path); });
    menu.exec(tree_->viewport()->mapToGlobal(position));
}

void GitChangesPanel::requestItemDiff(QTreeWidgetItem* item) {
    if (!isFile(item)) {
        return;
    }
    emit diffRequested(item->data(0, pathRole).toString(),
                       static_cast<GitDiffMode>(item->data(0, diffModeRole).toInt()));
}

void GitChangesPanel::openItem(QTreeWidgetItem* item) {
    if (!isFile(item)) {
        return;
    }
    const QString path = item->data(0, pathRole).toString();
    if (openable(path)) {
        emit fileOpenRequested(path);
    }
}

} // namespace faifocode
