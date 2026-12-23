#include "terminal_app/settings/ProfileListView.h"

#include "terminal/TerminalProfileStore.h"
#include "terminal_app/TerminalAppearance.h"
#include "ui/theme/ThemeSchemeController.h"

#include "FaifoAppearance.h"
#include "FaifoRecipes.h"

#include <QPainter>
#include <QSignalBlocker>
#include <QStyledItemDelegate>
#include <QTimer>

namespace faifocode {
namespace {

constexpr int idRole = Qt::UserRole;
constexpr int defaultRole = Qt::UserRole + 1;

// Kit navigation rows (faifo::navItemRecipe) drawn by a delegate, so the list keeps its drag and
// drop, which rows built from widgets would lose.
class RowDelegate final : public QStyledItemDelegate {
  public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override {
        const auto& appearance = faifo::Appearance::instance();
        const auto recipe = faifo::navItemRecipe(false, {}, appearance.theme());
        return {0, qRound(appearance.scaled(recipe.height)) + 2};
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        const auto& appearance = faifo::Appearance::instance();
        const bool selected = option.state.testFlag(QStyle::State_Selected);
        faifo::InteractionState state;
        state.hovered = option.state.testFlag(QStyle::State_MouseOver);
        const auto recipe = faifo::navItemRecipe(selected, state, appearance.theme());
        const QRectF row = QRectF(option.rect).adjusted(0, 1, 0, -1);
        const qreal radius = appearance.scaled(recipe.radius);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(Qt::NoPen);
        painter->setBrush(recipe.background);
        painter->drawRoundedRect(row, radius, radius);

        const auto scheme = terminalProfileScheme(
            TerminalProfileStore::shared().profile(index.data(idRole).toString()));
        const qreal side = appearance.scaled(recipe.iconSize);
        qreal left = row.left() + appearance.scaled(recipe.paddingInline);
        qreal right = row.right() - appearance.scaled(recipe.paddingInline);
        const QRectF chip(qRound(left) + 0.5, qRound(row.center().y() - side / 2) + 0.5, side - 1,
                          side - 1);
        painter->setPen(recipe.countBorder);
        painter->setBrush(scheme.terminal.value(QStringLiteral("bg")));
        painter->drawRoundedRect(chip, 3, 3);
        painter->fillRect(QRectF(chip.left() + 4, chip.top() + 4, 2, chip.height() - 8),
                          scheme.terminal.value(QStringLiteral("cursor")));
        painter->fillRect(QRectF(chip.left() + 8, chip.bottom() - 5, chip.width() - 11, 1.5),
                          scheme.terminal.value(QStringLiteral("fg")));
        left += side + appearance.scaled(recipe.spacing);

        QFont font = option.font;
        if (index.data(defaultRole).toBool()) {
            font.setPixelSize(qRound(appearance.scaled(recipe.countFontPixels)));
            painter->setFont(font);
            painter->setPen(recipe.kbdText);
            const QString label = QStringLiteral("Default");
            const qreal width = QFontMetricsF(font).horizontalAdvance(label);
            painter->drawText(QRectF(right - width, row.top(), width, row.height()),
                              Qt::AlignVCenter | Qt::AlignRight, label);
            right -= width + appearance.scaled(recipe.spacing);
        }
        font.setPixelSize(qRound(appearance.scaled(recipe.fontPixels)));
        font.setWeight(QFont::Weight(recipe.fontWeight));
        painter->setFont(font);
        painter->setPen(recipe.text);
        const QRectF label(left, row.top(), right - left, row.height());
        painter->drawText(
            label, Qt::AlignVCenter | Qt::AlignLeft,
            QFontMetricsF(font).elidedText(index.data().toString(), Qt::ElideRight, label.width()));
        // Like faifo::NavItem, the ring follows keyboard focus only.
        if (selected && option.state.testFlag(QStyle::State_HasFocus) &&
            option.state.testFlag(QStyle::State_KeyboardFocusChange)) {
            const QColor ring =
                faifo::navItemRecipe(true, {.focused = true}, appearance.theme()).focusRing;
            painter->setPen(QPen(ring, 2));
            painter->setBrush(Qt::NoBrush);
            painter->drawRoundedRect(row.adjusted(1, 1, -1, -1), radius - 1, radius - 1);
        }
        painter->restore();
    }
};

} // namespace

ProfileListView::ProfileListView(QWidget* parent) : QListWidget(parent) {
    setObjectName(QStringLiteral("profileList"));
    setAccessibleName(QStringLiteral("Profiles"));
    setItemDelegate(new RowDelegate(this));
    setFrameShape(QFrame::NoFrame);
    setMouseTracking(true);
    setDragDropMode(QAbstractItemView::InternalMove);
    setDefaultDropAction(Qt::MoveAction);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    viewport()->setAutoFillBackground(false);
    connect(this, &QListWidget::currentItemChanged, this,
            [this] { emit profileSelected(currentId()); });
    // The view finishes its own move first; the order is saved once it has.
    connect(model(), &QAbstractItemModel::rowsMoved, this,
            [this](const QModelIndex&, const int from, int, const QModelIndex&, const int before) {
                const int to = before > from ? before - 1 : before;
                const QString id = item(to)->data(idRole).toString();
                QTimer::singleShot(0, this,
                                   [id, to] { TerminalProfileStore::shared().move(id, to); });
            });
    connect(terminalSchemes(), &ThemeSchemeController::applied, viewport(),
            qOverload<>(&QWidget::update));
}

void ProfileListView::reload(const QString& currentId) {
    const QSignalBlocker blocker(this);
    clear();
    const auto& store = TerminalProfileStore::shared();
    for (const TerminalProfile& profile : store.profiles()) {
        auto* item = new QListWidgetItem(profile.name, this);
        item->setData(idRole, profile.id);
        item->setData(defaultRole, profile.id == store.defaultId());
        item->setFlags(item->flags() & ~Qt::ItemIsDropEnabled);
        if (profile.id == currentId)
            setCurrentItem(item);
    }
}

QString ProfileListView::currentId() const {
    const QListWidgetItem* item = currentItem();
    return item == nullptr ? QString() : item->data(idRole).toString();
}

} // namespace faifocode
