#include "terminal/notice/AttentionBadge.h"

#include "FaifoAppearance.h"
#include "FaifoIcons.h"
#include "FaifoTokens.h"

#include <QCoreApplication>
#include <QPainter>

namespace faifocode {
namespace {

constexpr qreal iconPixels = 16;
constexpr qreal platePixels = 28;

QString iconCode(const Attention attention) {
    switch (attention) {
    case Attention::None:
        break;
    case Attention::Bell:
        return QStringLiteral("bell");
    case Attention::Finished:
        return QStringLiteral("info");
    case Attention::Succeeded:
        return QStringLiteral("success");
    case Attention::Failed:
        return QStringLiteral("error");
    }
    return {};
}

QColor iconColor(const Attention attention, const faifo::Theme theme) {
    switch (attention) {
    case Attention::Failed:
        return faifo::Tokens::color(u"danger", theme);
    case Attention::Succeeded:
        return faifo::Tokens::color(u"success", theme);
    case Attention::Bell:
        return faifo::Tokens::color(u"warning", theme);
    default:
        return faifo::Tokens::color(u"text-muted", theme);
    }
}

qreal scaled(const qreal pixels) { return faifo::Appearance::instance().scaled(pixels); }

} // namespace

QString attentionText(const Attention attention) {
    const auto text = [](const char* source) {
        return QCoreApplication::translate("faifocode::AttentionBadge", source);
    };
    switch (attention) {
    case Attention::None:
        break;
    case Attention::Bell:
        return text(QT_TRANSLATE_NOOP("faifocode::AttentionBadge", "The bell rang"));
    case Attention::Finished:
        return text(QT_TRANSLATE_NOOP("faifocode::AttentionBadge", "A command finished"));
    case Attention::Succeeded:
        return text(QT_TRANSLATE_NOOP("faifocode::AttentionBadge", "A command succeeded"));
    case Attention::Failed:
        return text(QT_TRANSLATE_NOOP("faifocode::AttentionBadge", "A command failed"));
    }
    return {};
}

QIcon attentionIcon(const Attention attention) {
    return attention == Attention::None ? QIcon() : faifo::Icons::icon(iconCode(attention));
}

AttentionBadge::AttentionBadge(const Place place, QWidget* parent)
    : QWidget(parent), place_(place) {
    setObjectName(place == Place::Tab ? QStringLiteral("terminalTabBadge")
                                      : QStringLiteral("terminalPaneBadge"));
    // Over a pane it must not take the click that focuses the terminal under it.
    if (place == Place::Pane)
        setAttribute(Qt::WA_TransparentForMouseEvents);
    setFixedSize(sizeHint());
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, this,
            qOverload<>(&QWidget::update));
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this,
            [this] { setFixedSize(sizeHint()); });
}

void AttentionBadge::setAttention(const Attention attention) {
    if (attention_ == attention)
        return;
    attention_ = attention;
    setToolTip(attentionText(attention));
    setAccessibleName(attentionText(attention));
    update();
}

QSize AttentionBadge::sizeHint() const {
    const int side = qRound(scaled(place_ == Place::Tab ? iconPixels : platePixels));
    return {side, side};
}

void AttentionBadge::paintEvent(QPaintEvent*) {
    if (attention_ == Attention::None)
        return;
    const faifo::Theme theme = faifo::Appearance::instance().theme();
    QPainter painter(this);
    if (place_ == Place::Pane) {
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF plate = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        const qreal radius = scaled(faifo::Tokens::px(u"radius-md"));
        // The border token is translucent in dark mode.
        painter.setPen(Qt::NoPen);
        painter.setBrush(faifo::Tokens::color(u"color-surface", theme));
        painter.drawRoundedRect(plate, radius, radius);
        painter.setPen(faifo::Tokens::color(u"border-strong", theme));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(plate, radius, radius);
    }
    const qreal box = scaled(iconPixels);
    const QPointF corner((width() - box) / 2, (height() - box) / 2);
    painter.drawPixmap(QPointF(corner.toPoint()),
                       faifo::Icons::pixmap(iconCode(attention_), box, devicePixelRatioF(),
                                            iconColor(attention_, theme),
                                            faifo::IconWeight::Regular));
}

} // namespace faifocode
