#include "workspace/AttentionBell.h"

#include "FaifoAppearance.h"
#include "FaifoIcons.h"
#include "FaifoRecipes.h"
#include "FaifoTokens.h"
#include "workspace/SidebarChrome.h"

#include <QFontMetricsF>
#include <QKeyEvent>
#include <QPainter>
#include <QtMath>

namespace faifocode {

namespace {
// Logical pixels at 100%; the kit has no token for these. The bell reads first, the number second.
constexpr int kBellIcon = 18;
constexpr int kChipHeight = 15;
constexpr int kCountPixels = 10;
} // namespace

AttentionBell::AttentionBell(QWidget* parent)
    : faifo::Button({}, faifo::ButtonVariant::Ghost, parent) {
    setIcon(faifo::Icons::icon(u"bell"));
    setCheckable(true);
    // As the sidebar toggle: a click leaves the keyboard where it was.
    setFocusPolicy(Qt::TabFocus);
    setAccessibleName(tr("Attention"));
    setCount(0);
}

QString AttentionBell::countText(const int total) {
    if (total <= 0)
        return {};
    return total > 99 ? QStringLiteral("99+") : QString::number(total);
}

void AttentionBell::setCount(const int total) {
    const QString waiting = total <= 0   ? tr("Nothing waits for you")
                            : total == 1 ? tr("1 waiting for you")
                                         : tr("%1 waiting for you").arg(total);
    setAccessibleDescription(waiting);
    setToolTip(tr("Attention: %1").arg(waiting));
    setText(countText(total));
    updateGeometry();
    update();
}

faifo::ButtonRecipe AttentionBell::recipe() const {
    const auto theme = faifo::Appearance::instance().theme();
    // An icon button's colours, as the sidebar toggle has them, with room for a number.
    auto recipe = faifo::iconButtonRecipe(faifo::ControlSize::Medium, interactionState(), theme);
    recipe.iconSize = kBellIcon;
    recipe.fontPixels = kCountPixels;
    recipe.paddingInline = faifo::Tokens::px(u"space-1");
    recipe.spacing = faifo::Tokens::px(u"space-1");
    recipe.fontWeight = qRound(faifo::Tokens::number(u"weight-semibold"));
    if (isChecked())
        sidebar_chrome::light(recipe);
    return recipe;
}

QFont AttentionBell::countFont() const {
    const auto r = recipe();
    QFont text = font();
    text.setPixelSize(qRound(faifo::Appearance::instance().scaled(r.fontPixels)));
    text.setWeight(QFont::Weight(r.fontWeight));
    return text;
}

// A pill, round for one digit. Narrow digits (Segoe UI) would leave two of them in what still reads
// as a circle, so a pill is at least space-1 wider than high.
QSizeF AttentionBell::chipSize(const QString& count) const {
    const auto& appearance = faifo::Appearance::instance();
    const qreal height = qRound(appearance.scaled(kChipHeight));
    if (count.size() == 1)
        return {height, height};
    const qreal text = qCeil(QFontMetricsF(countFont()).horizontalAdvance(count));
    const qreal pad = appearance.scaled(faifo::Tokens::px(u"space-1"));
    return {qMax(height + pad, text + 2 * pad), height};
}

int AttentionBell::widthFor(const QString& count) const {
    const auto r = recipe();
    const auto& appearance = faifo::Appearance::instance();
    qreal width = 2 * appearance.scaled(r.paddingInline) + appearance.scaled(r.iconSize);
    if (!count.isEmpty())
        width += appearance.scaled(r.spacing) + chipSize(count).width();
    return qMax(qCeil(width), side());
}

int AttentionBell::side() {
    return qRound(faifo::Appearance::instance().scaled(faifo::Tokens::px(u"control-height-sm")));
}

int AttentionBell::widestWidth() const { return widthFor(countText(100)); }

QSize AttentionBell::sizeHint() const { return {widthFor(text()), side()}; }

// The kit's button draws its text in the icon's colour, so the chip is painted here.
void AttentionBell::paintEvent(QPaintEvent*) {
    const auto r = recipe();
    const auto& appearance = faifo::Appearance::instance();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setOpacity(r.opacity);
    const qreal radius = appearance.scaled(r.radius);
    painter.setPen(r.border.alpha() ? QPen(r.border, 1) : Qt::NoPen);
    painter.setBrush(r.background);
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
    if (r.focusRing.alpha()) {
        painter.setPen(QPen(r.focusRing, 2));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), radius, radius);
    }

    const int side = qRound(appearance.scaled(r.iconSize));
    const QSizeF chip = text().isEmpty() ? QSizeF() : chipSize(text());
    const qreal gap = text().isEmpty() ? 0 : appearance.scaled(r.spacing);
    qreal x = (width() - side - gap - (text().isEmpty() ? 0 : chip.width())) / 2.0;
    // The kit draws a box between its masters at the smaller one (18 px shows the 16 px bell), so
    // ask for the master one step down (16 px at 100%) at the ratio that fills this box.
    const int master = faifo::Icons::masterSize(side * 8.0 / 9);
    QPixmap bell =
        faifo::Icons::pixmap(u"bell", master, devicePixelRatioF() * side / master, r.text);
    bell.setDevicePixelRatio(devicePixelRatioF());
    painter.drawPixmap(QRect(qRound(x), qRound((height() - side) / 2.0), side, side), bell);
    if (text().isEmpty())
        return;
    x += side + gap;
    const QRectF box(x, qRound((height() - chip.height()) / 2.0), chip.width(), chip.height());
    painter.setPen(Qt::NoPen);
    painter.setBrush(faifo::Tokens::color(u"accent", appearance.theme()));
    painter.drawRoundedRect(box, box.height() / 2, box.height() / 2);
    const QFont font = countFont();
    const QFontMetricsF metrics(font);
    painter.setFont(font);
    painter.setPen(faifo::Tokens::color(u"on-accent", appearance.theme()));
    // Centred on the digits' own height: the line box leaves them off the middle.
    const qreal digits = metrics.tightBoundingRect(QStringLiteral("0")).height();
    painter.drawText(QPointF(box.center().x() - metrics.horizontalAdvance(text()) / 2,
                             box.center().y() + digits / 2),
                     text());
}

// A button answers Space by itself; Enter only inside a dialog.
void AttentionBell::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        if (!event->isAutoRepeat())
            click();
        event->accept();
        return;
    }
    faifo::Button::keyPressEvent(event);
}

} // namespace faifocode
