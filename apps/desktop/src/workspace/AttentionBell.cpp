#include "workspace/AttentionBell.h"

#include "FaifoAppearance.h"
#include "FaifoIcons.h"
#include "FaifoRecipes.h"
#include "FaifoTokens.h"

#include <QFontMetricsF>
#include <QKeyEvent>
#include <QtMath>

namespace faifocode {

AttentionBell::AttentionBell(const QWidget* mate, QWidget* parent)
    : faifo::Button({}, faifo::ButtonVariant::Ghost, parent), mate_(mate) {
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
    const auto selected = faifo::segmentRecipe(true, {}, theme);
    // An icon button's colours, as the sidebar toggle has them, with room for a number.
    auto recipe = faifo::iconButtonRecipe(faifo::ControlSize::Medium, interactionState(), theme);
    recipe.iconSize = selected.iconSize;
    recipe.paddingInline = faifo::Tokens::px(u"space-2");
    recipe.spacing = faifo::Tokens::px(u"space-1");
    recipe.fontWeight = qRound(faifo::Tokens::number(u"weight-semibold"));
    if (isChecked()) {
        recipe.background = selected.background;
        recipe.text = selected.text;
    }
    return recipe;
}

int AttentionBell::widthFor(const QString& count) const {
    const auto r = recipe();
    const auto& appearance = faifo::Appearance::instance();
    QFont text = font();
    text.setPixelSize(qRound(appearance.scaled(r.fontPixels)));
    text.setWeight(QFont::Weight(r.fontWeight));
    qreal width = 2 * appearance.scaled(r.paddingInline) + appearance.scaled(r.iconSize);
    if (!count.isEmpty())
        width += appearance.scaled(r.spacing) + qCeil(QFontMetricsF(text).horizontalAdvance(count));
    return qMax(qCeil(width), mate_->sizeHint().height());
}

int AttentionBell::widestWidth() const { return widthFor(countText(100)); }

QSize AttentionBell::sizeHint() const { return {widthFor(text()), mate_->sizeHint().height()}; }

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
