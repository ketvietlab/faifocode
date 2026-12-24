#include "ui/CaptionButtons.h"

#include "FaifoAppearance.h"
#include "FaifoRecipes.h"
#include "FaifoTokens.h"

#include <QHBoxLayout>
#include <QPainter>

#include <utility>

namespace faifocode {

CaptionButton::CaptionButton(const Kind kind, QWidget* parent)
    : QAbstractButton(parent), kind_(kind) {
    // As native caption buttons: the keyboard reaches them through Alt+Space, not by Tab.
    setFocusPolicy(Qt::NoFocus);
    setAttribute(Qt::WA_Hover);
    auto& appearance = faifo::Appearance::instance();
    connect(&appearance, &faifo::Appearance::themeChanged, this, [this] { update(); });
    connect(&appearance, &faifo::Appearance::zoomChanged, this, [this] { update(); });
    switch (kind_) {
    case Kind::Minimize:
        setAccessibleName(tr("Minimize"));
        break;
    case Kind::Maximize:
        setAccessibleName(tr("Maximize"));
        break;
    case Kind::Close:
        setAccessibleName(tr("Close"));
        break;
    }
}

void CaptionButton::setNativeState(const bool hovered, const bool pressed) {
    if (hovered == nativeHovered_ && pressed == nativePressed_)
        return;
    nativeHovered_ = hovered;
    nativePressed_ = pressed;
    update();
}

void CaptionButton::setRestores(const bool restores) {
    if (restores == restores_)
        return;
    restores_ = restores;
    setAccessibleName(restores_ ? tr("Restore") : tr("Maximize"));
    update();
}

void CaptionButton::setQuiet(const bool quiet) {
    if (quiet == quiet_)
        return;
    quiet_ = quiet;
    update();
}

void CaptionButton::paintEvent(QPaintEvent*) {
    const auto theme = faifo::Appearance::instance().theme();
    const bool pressed = nativePressed_ || isDown();
    const bool hovered = pressed || nativeHovered_ || underMouse();
    QPainter painter(this);
    QColor ink = faifo::Tokens::color(quiet_ && !hovered ? u"text-muted" : u"color-ink", theme);
    if (hovered && kind_ == Kind::Close) {
        QColor danger = faifo::Tokens::color(u"color-danger", theme);
        danger.setAlphaF(pressed ? 0.8F : 1.0F);
        painter.fillRect(rect(), danger);
        ink = faifo::Tokens::color(u"color-on-accent", theme);
    } else if (hovered) {
        painter.fillRect(rect(), faifo::Tokens::color(u"color-surface-hover", theme));
        if (pressed)
            painter.fillRect(rect(), faifo::Tokens::color(u"color-surface-hover", theme));
    }

    // Ten-pixel glyphs with hairline strokes, as Windows draws them.
    const qreal zoom = faifo::Appearance::instance().zoom();
    const qreal side = qRound(faifo::Appearance::scale(10, zoom));
    const QRectF box(qRound((width() - side) / 2) + 0.5, qRound((height() - side) / 2) + 0.5, side,
                     side);
    painter.setPen(QPen(ink, 1.0));
    painter.setBrush(Qt::NoBrush);
    switch (kind_) {
    case Kind::Minimize:
        painter.drawLine(QPointF(box.left(), box.center().y() - 0.5 + 0.5),
                         QPointF(box.right(), box.center().y() - 0.5 + 0.5));
        break;
    case Kind::Maximize:
        if (restores_) {
            const qreal offset = qRound(side / 5);
            painter.drawRect(box.adjusted(0, offset, -offset, 0));
            painter.drawPolyline(QPolygonF{box.topLeft() + QPointF(offset, offset),
                                           box.topLeft() + QPointF(offset, 0), box.topRight(),
                                           box.bottomRight() - QPointF(0, offset),
                                           box.bottomRight() - QPointF(offset, offset)});
        } else {
            painter.drawRect(box);
        }
        break;
    case Kind::Close:
        painter.setRenderHint(QPainter::Antialiasing);
        painter.drawLine(box.topLeft(), box.bottomRight());
        painter.drawLine(box.bottomLeft(), box.topRight());
        break;
    }
}

int CaptionButtons::widthFor(const qreal zoom, const int buttons) {
    return buttons * qRound(faifo::Appearance::scale(kButtonWidth, zoom));
}

CaptionButtons::CaptionButtons(QWidget* parent)
    : QWidget(parent), minimize_(new CaptionButton(CaptionButton::Kind::Minimize, this)),
      maximize_(new CaptionButton(CaptionButton::Kind::Maximize, this)),
      close_(new CaptionButton(CaptionButton::Kind::Close, this)) {
    setObjectName(QStringLiteral("captionButtons"));
    minimize_->setObjectName(QStringLiteral("captionMinimize"));
    maximize_->setObjectName(QStringLiteral("captionMaximize"));
    close_->setObjectName(QStringLiteral("captionClose"));
    // It paints its whole area: over a native view there is nothing of this window beneath it.
    setAttribute(Qt::WA_OpaquePaintEvent);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, this,
            [this] { update(); });
}

CaptionButton* CaptionButtons::button(const CaptionButton::Kind kind) const {
    switch (kind) {
    case CaptionButton::Kind::Minimize:
        return minimize_;
    case CaptionButton::Kind::Maximize:
        return maximize_;
    case CaptionButton::Kind::Close:
        break;
    }
    return close_;
}

void CaptionButtons::updateAll() {
    update();
    for (auto* each : {minimize_, maximize_, close_})
        each->update();
}

void CaptionButtons::setKinds(const QList<CaptionButton::Kind>& kinds) {
    if (kinds == kinds_)
        return;
    kinds_ = kinds;
    for (const auto kind :
         {CaptionButton::Kind::Minimize, CaptionButton::Kind::Maximize, CaptionButton::Kind::Close})
        button(kind)->setVisible(kinds_.contains(kind));
    placeButtons();
}

void CaptionButtons::setMaximized(const bool maximized) { maximize_->setRestores(maximized); }

void CaptionButtons::setActive(const bool active) {
    for (auto* each : {minimize_, maximize_, close_})
        each->setQuiet(!active);
}

void CaptionButtons::setSurface(const Surface surface) {
    if (surface == surface_)
        return;
    surface_ = surface;
    updateAll();
}

void CaptionButtons::setOnTabRow(const bool onTabRow) {
    setSurface(onTabRow ? Surface::TabRow : Surface::Page);
}

void CaptionButtons::setDimmed(const bool dimmed) {
    if (dimmed == dimmed_)
        return;
    dimmed_ = dimmed;
    updateAll();
}

void CaptionButtons::paintEvent(QPaintEvent*) {
    // The surface of the row this sits at the end of, and the rule beneath it.
    const auto theme = faifo::Appearance::instance().theme();
    QPainter painter(this);
    QColor surface = faifo::Tokens::color(u"page-bg", theme);
    QColor rule = faifo::Tokens::color(u"panel-border", theme);
    if (surface_ == Surface::TabRow) {
        const auto row = faifo::tabBarRecipe(theme);
        surface = row.background;
        rule = row.border;
    } else if (surface_ == Surface::Sidebar) {
        surface = faifo::Tokens::color(u"sidebar-bg", theme);
    }
    painter.fillRect(rect(), surface);
    if (surface_ != Surface::Sidebar)
        painter.fillRect(QRect(0, height() - 1, width(), 1), rule);
    if (dimmed_)
        painter.fillRect(rect(), faifo::modalBackdrop(theme));
}

void CaptionButtons::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    placeButtons();
}

void CaptionButtons::placeButtons() {
    if (kinds_.isEmpty())
        return;
    const int each = width() / int(kinds_.size());
    int x = 0;
    for (const auto kind : std::as_const(kinds_)) {
        // Above the rule, so a hovered button does not cover it.
        button(kind)->setGeometry(x, 0, each, height() - 1);
        x += each;
    }
}

QIcon appMenuIcon() {
    QPixmap pixmap(64, 64);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    for (const int top : {14, 30, 46})
        painter.fillRect(QRect(8, top, 48, 5), Qt::black);
    painter.end();
    return QIcon(pixmap);
}

} // namespace faifocode
