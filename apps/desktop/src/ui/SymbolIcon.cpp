#include "ui/SymbolIcon.h"
#include "FaifoAppearance.h"
#include "FaifoIcons.h"
#include "FaifoRecipes.h"
#include <QPainter>
namespace faifocode::symbol_icon {
QPixmap pixmap(const QByteArray& name, const QColor& color, const QSize& size,
               qreal devicePixelRatio) {
    const QString key = QString::fromUtf8(name);
    const QString code = faifo::Icons::contains(key) ? key : faifo::Icons::codeForLucide(key);
    if (code.isEmpty()) {
        qWarning("Unknown symbol name: %s", name.constData());
        return {};
    }
    return faifo::Icons::pixmap(code, qMin(size.width(), size.height()), devicePixelRatio, color);
}
void paint(QPainter& painter, const QByteArray& name, const QColor& color, const QRectF& rect) {
    const qreal dpr = painter.device() ? painter.device()->devicePixelRatioF() : 1.0;
    const auto image = pixmap(name, color, rect.size().toSize(), dpr);
    const QSizeF logical = image.deviceIndependentSize();
    painter.drawPixmap(rect.center() - QPointF(logical.width() / 2, logical.height() / 2), image);
}
QColor primaryButtonInk() {
    return faifo::buttonRecipe(faifo::ButtonVariant::Primary, faifo::ControlSize::Medium, {},
                               faifo::Appearance::instance().theme())
        .text;
}
} // namespace faifocode::symbol_icon
