#include "terminal_app/inspector/ProcessListView.h"
#include "terminal/TerminalTitle.h"

#include "FaifoAppearance.h"
#include "FaifoRecipes.h"

#include <QPainter>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStyledItemDelegate>

namespace faifocode {
namespace {

constexpr int pidRole = Qt::UserRole;
constexpr int activeRole = Qt::UserRole + 1;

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
        const qreal gap = appearance.scaled(recipe.spacing);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(Qt::NoPen);
        painter->setBrush(recipe.background);
        painter->drawRoundedRect(row, radius, radius);

        QFont font = option.font;
        font.setPixelSize(qRound(appearance.scaled(recipe.fontPixels)));
        const qreal left = row.left() + appearance.scaled(recipe.paddingInline);
        qreal right = row.right() - appearance.scaled(recipe.paddingInline);
        const auto fromRight = [&](const QString& text, const QColor& color, const qreal column) {
            painter->setFont(font);
            painter->setPen(color);
            painter->drawText(QRectF(right - column, row.top(), column, row.height()),
                              Qt::AlignVCenter | Qt::AlignRight, text);
            right -= column + gap;
        };
        // One pid column for every row, so the marks line up.
        fromRight(QString::number(index.data(pidRole).toLongLong()), recipe.text,
                  QFontMetricsF(font).horizontalAdvance(QStringLiteral("000000")));
        if (index.data(activeRole).toBool()) {
            const auto badge = faifo::badgeRecipe(faifo::BadgeTone::Accent, appearance.theme());
            const QString label = QStringLiteral("Foreground");
            QFont badgeFont = font;
            badgeFont.setPixelSize(qRound(appearance.scaled(badge.fontPixels)));
            badgeFont.setWeight(QFont::Weight(badge.fontWeight));
            const qreal width = QFontMetricsF(badgeFont).horizontalAdvance(label) +
                                2 * appearance.scaled(badge.paddingInline);
            const qreal height = appearance.scaled(badge.height);
            const QRectF pill(right - width, row.center().y() - height / 2, width, height);
            const qreal pillRadius = qMin(appearance.scaled(badge.radius), height / 2);
            painter->setPen(Qt::NoPen);
            painter->setBrush(badge.background);
            painter->drawRoundedRect(pill, pillRadius, pillRadius);
            painter->setFont(badgeFont);
            painter->setPen(badge.text);
            painter->drawText(pill, Qt::AlignCenter, label);
            right -= width + gap;
        }
        font.setWeight(QFont::Weight(recipe.fontWeight));
        painter->setFont(font);
        painter->setPen(recipe.text);
        const QRectF name(left, row.top(), right - left, row.height());
        painter->drawText(
            name, Qt::AlignVCenter | Qt::AlignLeft,
            QFontMetricsF(font).elidedText(index.data().toString(), Qt::ElideMiddle, name.width()));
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

ProcessListView::ProcessListView(QWidget* parent) : QListWidget(parent) {
    setObjectName(QStringLiteral("inspectorProcesses"));
    setAccessibleName(QStringLiteral("Processes"));
    setItemDelegate(new RowDelegate(this));
    setFrameShape(QFrame::NoFrame);
    setMouseTracking(true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    viewport()->setAutoFillBackground(false);
}

void ProcessListView::setProcesses(const QList<TerminalProcess>& processes) {
    if (processes == processes_)
        return;
    const TerminalProcess kept = selected();
    const int scrolled = verticalScrollBar()->value();
    {
        const QSignalBlocker blocker(this);
        clear();
        processes_ = processes;
        for (const TerminalProcess& process : processes_) {
            const QString name = terminalTitleText(process.name); // A program chooses its name.
            auto* item = new QListWidgetItem(name, this);
            item->setData(pidRole, process.pid);
            item->setData(activeRole, process.foreground);
            item->setData(
                Qt::AccessibleTextRole,
                QStringLiteral("%1, process %2%3")
                    .arg(name)
                    .arg(process.pid)
                    .arg(process.foreground ? QStringLiteral(", foreground") : QString()));
            if (process.isStill(kept))
                setCurrentItem(item);
        }
    }
    verticalScrollBar()->setValue(scrolled);
    emit itemSelectionChanged();
}

TerminalProcess ProcessListView::selected() const {
    // Not the current row: Command-click clears the selection and leaves the row current.
    const QList<QListWidgetItem*> items = selectedItems();
    const int chosen = items.isEmpty() ? -1 : row(items.constFirst());
    return chosen < 0 || chosen >= processes_.size() ? TerminalProcess() : processes_.at(chosen);
}

} // namespace faifocode
