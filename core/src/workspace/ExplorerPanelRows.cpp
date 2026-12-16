#include "FaifoAppearance.h"
#include "FaifoIcons.h"
#include "FaifoSurfaceRecipes.h"
#include "FaifoTextField.h"
#include "workspace/ExplorerPanel.h"
#include "workspace/TreeRowColumns.h"
#include <QPainter>
#include <QStyledItemDelegate>
#include <QTreeView>

#include <functional>
#include <utility>
namespace faifocode {
namespace {
// FileRow recipes on a virtualized filesystem model; inline edits keep the model's
// rename operation instead of creating a widget for every file. The folder's name above the tree
// has no icons, so its entries start at depth 0 under that name; folders lead with a chevron
// and read as open while expanded.
class ExplorerRowDelegate final : public QStyledItemDelegate {
  public:
    ExplorerRowDelegate(std::function<bool(const QModelIndex&)> isDir,
                        std::function<QString(const QModelIndex&)> path, QTreeView* tree,
                        const QHash<QString, QString>& statuses, QObject* parent)
        : QStyledItemDelegate(parent), isDir_(std::move(isDir)), path_(std::move(path)),
          tree_(tree), statuses_(statuses) {}
    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex& index) const override {
        auto& a = faifo::Appearance::instance();
        const auto r = faifo::fileRowRecipe(false, {}, a.theme());
        return {0, qRound(a.scaled(isDir_(index) ? r.folderHeight : r.height))};
    }
    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem&,
                          const QModelIndex&) const override {
        return new faifo::TextField(parent);
    }
    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        auto& a = faifo::Appearance::instance();
        const auto px = [&a](qreal v) { return qRound(a.scaled(v)); };
        const bool selected = option.state.testFlag(QStyle::State_Selected);
        const auto r = faifo::fileRowRecipe(selected,
                                            {option.state.testFlag(QStyle::State_MouseOver), false,
                                             true, option.state.testFlag(QStyle::State_HasFocus)},
                                            a.theme());
        painter->save();
        painter->setClipRect(option.rect);
        painter->fillRect(option.rect, r.background);
        const bool folder = isDir_(index);
        const bool open = folder && tree_->isExpanded(index);
        const qreal ratio = painter->device()->devicePixelRatioF();
        const int centre = option.rect.center().y();
        // A file leaves the folder's chevron slot empty, so both kinds share the icon and the
        // name columns at every depth.
        const int rowDepth = depth(index);
        const auto columns = tree_rows::explorerColumns(r, rowDepth, px);
        const int left = option.rect.left();
        const QColor guide = tree_rows::indentGuideColor(a.theme());
        for (int level = 0; level < rowDepth; ++level)
            painter->fillRect(QRect(left + tree_rows::indentGuide(r, level, px), option.rect.top(),
                                    1, option.rect.height()),
                              guide);
        if (folder) {
            const int chevron = px(r.chevronSize);
            const QString code =
                faifo::Icons::codeForLucide(open ? u"chevron-down" : u"chevron-right");
            painter->drawPixmap(left + columns.chevron, centre - chevron / 2,
                                faifo::Icons::pixmap(code, chevron, ratio, r.text));
        }
        const int icon = px(r.iconSize);
        const QString code = faifo::Icons::codeForLucide(!folder ? u"file"
                                                         : open  ? u"folder-open"
                                                                 : u"folder");
        painter->drawPixmap(left + columns.icon, centre - icon / 2,
                            faifo::Icons::pixmap(code, icon, ratio, r.text));
        const int x = left + columns.text;
        const int gap = px(r.folderSpacing);
        const QString status = statuses_.value(path_(index));
        QFont statusFont = option.font;
        statusFont.setPixelSize(px(r.statusPixels));
        const int statusWidth =
            status.isEmpty() ? 0 : QFontMetrics(statusFont).horizontalAdvance(status) + gap;
        const int right = option.rect.right() - px(r.paddingInline);
        QFont font = option.font;
        font.setPixelSize(px(r.fontPixels));
        painter->setFont(font);
        const QRect text(x, option.rect.top(), qMax(0, right - statusWidth - x),
                         option.rect.height());
        painter->setPen(r.text);
        painter->drawText(
            text, Qt::AlignVCenter | Qt::AlignLeft,
            QFontMetrics(font).elidedText(index.data().toString(), Qt::ElideMiddle, text.width()));
        if (!status.isEmpty()) {
            painter->setFont(statusFont);
            painter->setPen(r.status);
            painter->drawText(QRect(x, option.rect.top(), right - x, option.rect.height()),
                              Qt::AlignVCenter | Qt::AlignRight, status);
        }
        if (r.focusRing.alpha()) {
            painter->setPen(r.focusRing);
            painter->setBrush(Qt::NoBrush);
            painter->drawRect(option.rect.adjusted(0, 0, -1, -1));
        }
        painter->restore();
    }

  private:
    // Entries of the open folder are depth 0; the folder itself is the name above the tree.
    int depth(QModelIndex index) const {
        int value = -1;
        for (const auto root = tree_->rootIndex(); index.isValid() && index != root;
             index = index.parent())
            ++value;
        return qMax(0, value);
    }

    std::function<bool(const QModelIndex&)> isDir_;
    std::function<QString(const QModelIndex&)> path_;
    QTreeView* tree_;
    const QHash<QString, QString>& statuses_;
};
} // namespace
void ExplorerPanel::installRowDelegate() {
    tree_->setItemDelegate(new ExplorerRowDelegate(
        [this](const QModelIndex& index) { return isDirectoryAt(index); },
        [this](const QModelIndex& index) { return pathAt(index); }, tree_, fileStatuses_, tree_));
    tree_->setMouseTracking(true);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, tree_,
            [this] { tree_->doItemsLayout(); });
    // The chevron and folder icon follow the expanded state.
    connect(tree_, &QTreeView::expanded, tree_->viewport(), qOverload<>(&QWidget::update));
    connect(tree_, &QTreeView::collapsed, tree_->viewport(), qOverload<>(&QWidget::update));
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, tree_->viewport(),
            qOverload<>(&QWidget::update));
}
void ExplorerPanel::setFileStatuses(const QHash<QString, QString>& statuses) {
    fileStatuses_ = statuses;
    tree_->viewport()->update();
}
} // namespace faifocode
