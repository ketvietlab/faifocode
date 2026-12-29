// SPDX-License-Identifier: MPL-2.0
#include "browser/BrowserPageWidgets.h"

#include "FaifoAppearance.h"
#include "FaifoTokens.h"

#include <QPainter>
#include <QPainterPath>
#include <QVariantAnimation>

namespace faifocode::browser {
namespace {

qreal px(const qreal value) { return faifo::Appearance::instance().scaled(value); }

QColor token(const char16_t* name) {
    return faifo::Tokens::color(name, faifo::Appearance::instance().theme());
}

// The light edge that keeps the pointer visible on any page, and the text on the accent.
const QColor edge{Qt::white};

class PointerLabel final : public PageLabel {
  public:
    explicit PointerLabel(QWidget* parent) : PageLabel(nullptr, 12, parent) { setMedium(true); }
    [[nodiscard]] QSize sizeHint() const override {
        const QFontMetrics metrics(textFont());
        return {metrics.horizontalAdvance(text()) + qRound(px(16)),
                metrics.height() + qRound(px(6))};
    }

  protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        painter.setPen(edge);
        painter.setBrush(token(u"accent"));
        painter.drawRoundedRect(box, box.height() / 2, box.height() / 2);
        painter.setFont(textFont());
        painter.setPen(edge);
        painter.drawText(rect(), Qt::AlignCenter, text());
    }
};

} // namespace

PageLabel::PageLabel(const char16_t* color, const int pixels, QWidget* parent)
    : QLabel(parent), color_(color), pixels_(pixels) {
    setTextFormat(Qt::PlainText);
    setWordWrap(true);
}

void PageLabel::setColorToken(const char16_t* color) {
    color_ = color;
    update();
}

void PageLabel::setMedium(const bool medium) {
    medium_ = medium;
    updateGeometry();
}

QFont PageLabel::textFont() const {
    QFont result = font();
    const QString family = faifo::Tokens::availableFamily(u"font-sans");
    if (!family.isEmpty())
        result.setFamily(family);
    result.setPixelSize(qMax(1, qRound(px(pixels_))));
    result.setWeight(medium_ ? QFont::Medium : QFont::Normal);
    return result;
}

QSize PageLabel::sizeHint() const {
    const QFontMetrics metrics(textFont());
    return {metrics.horizontalAdvance(text()) + 2, metrics.height()};
}

int PageLabel::heightForWidth(const int width) const {
    return QFontMetrics(textFont())
        .boundingRect(QRect(0, 0, width, 10000), Qt::AlignHCenter | Qt::TextWordWrap, text())
        .height();
}

void PageLabel::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setFont(textFont());
    painter.setPen(token(color_));
    painter.drawText(rect(), Qt::AlignCenter | Qt::TextWordWrap, text());
}

AgentPointer::AgentPointer(QWidget* parent)
    : QWidget(parent), label_(new PointerLabel(this)), move_(new QVariantAnimation(this)),
      ring_(new QVariantAnimation(this)),
      animated_(!qEnvironmentVariableIsSet("FAIFOCODE_REDUCED_MOTION")) {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    label_->setObjectName(QStringLiteral("browserPointerLabel"));
    label_->setWordWrap(false);
    move_->setDuration(220);
    move_->setEasingCurve(QEasingCurve::OutCubic);
    connect(move_, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
        tip_ = value.toPointF();
        placeLabel();
        update();
    });
    ring_->setDuration(420);
    ring_->setStartValue(0.0);
    ring_->setEndValue(1.0);
    connect(ring_, &QVariantAnimation::valueChanged, this, [this] { update(); });
    connect(ring_, &QVariantAnimation::finished, this, [this] { update(); });
}

void AgentPointer::pointAt(const QPointF& target, const bool travel) {
    target_ = target;
    move_->stop();
    if (travel && placed_ && animated_ && isVisible()) {
        move_->setStartValue(tip_);
        move_->setEndValue(target);
        move_->start();
    } else {
        tip_ = target;
    }
    placed_ = true;
    placeLabel();
    update();
}

void AgentPointer::describe(const QString& agentName, const QString& action) {
    QStringList parts{agentName, action};
    parts.removeAll(QString());
    label_->setText(parts.join(QStringLiteral(" · ")));
    placeLabel();
}

QString AgentPointer::text() const { return label_->text(); }

void AgentPointer::press() {
    if (!animated_)
        return;
    ring_->stop();
    ring_->start();
}

// Beside the dart, on the side that has room.
void AgentPointer::placeLabel() {
    const QSize size = label_->sizeHint();
    const bool before = tip_.x() + px(18) + size.width() > width();
    const bool above = tip_.y() + px(21) + size.height() > height();
    label_->setGeometry(qRound(tip_.x() + (before ? -size.width() - px(4) : px(18))),
                        qRound(tip_.y() + (above ? -size.height() - px(4) : px(21))), size.width(),
                        size.height());
}

void AgentPointer::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    if (ring_->state() == QAbstractAnimation::Running) {
        const qreal progress = ring_->currentValue().toReal();
        const qreal out = QEasingCurve(QEasingCurve::OutCubic).valueForProgress(progress);
        const qreal radius = px(18) * (0.3 + 0.7 * out);
        painter.setOpacity(0.9 * (1 - progress * progress));
        painter.setPen(QPen(token(u"accent"), px(2)));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(tip_, radius, radius);
        painter.setOpacity(1);
    }
    // The tip is at the point itself.
    const qreal unit = px(28) / 24;
    QPainterPath dart(tip_);
    dart.lineTo(tip_ + QPointF(7.2, 20) * unit);
    dart.lineTo(tip_ + QPointF(10.8, 10.8) * unit);
    dart.lineTo(tip_ + QPointF(20, 7.2) * unit);
    dart.closeSubpath();
    painter.setPen(QPen(edge, 2 * unit, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(token(u"accent"));
    painter.drawPath(dart);
}

} // namespace faifocode::browser
