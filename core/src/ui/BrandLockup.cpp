#include "ui/BrandLockup.h"

#include "FaifoAppearance.h"
#include "FaifoTokens.h"

#include <QFontMetricsF>
#include <QPainter>
#include <QSvgRenderer>

namespace faifocode {

namespace {

constexpr qreal boxScale = 1.45; // box height (and mark side) / word size
constexpr qreal gapScale = 0.12; // gap / mark side
constexpr qreal letterSpacingScale = -0.015;

// FaifoText's wordmark: the first part in the text colour, the second in the accent-text token.
const QString wordmarkLead = QStringLiteral("Faifo");
const QString wordmarkAccent = QStringLiteral("Text");

QFont wordmarkFont(qreal pixelSize) {
    QFont font(QStringLiteral("Porto Faifo Sans"));
    font.setWeight(QFont::Bold);
    font.setPixelSize(qMax(1, qRound(pixelSize)));
    return font;
}

} // namespace

BrandLockup::BrandLockup(const Edition edition, QWidget* parent)
    : QWidget(parent), edition_(edition) {
    if (edition == Edition::Pro) {
        logo_ = new QSvgRenderer(this);
        loadLogo();
    } else {
        mark_.load(QStringLiteral(":/brand/faifotext-mark-256.png"));
    }
    setObjectName(QStringLiteral("brandLockup"));
    setAttribute(Qt::WA_TranslucentBackground);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setAccessibleName(productName());
    auto& appearance = faifo::Appearance::instance();
    connect(&appearance, &faifo::Appearance::themeChanged, this, [this] {
        loadLogo();
        update();
    });
    connect(&appearance, &faifo::Appearance::zoomChanged, this,
            &BrandLockup::geometryChangedByAppearance);
}

QString BrandLockup::productName() const {
    return edition_ == Edition::Pro ? QStringLiteral("FaifoCode") : wordmarkLead + wordmarkAccent;
}

// The logo is drawn once for light and once for dark grounds.
void BrandLockup::loadLogo() {
    if (!logo_)
        return;
    const bool dark = faifo::Appearance::instance().theme() == faifo::Theme::Dark;
    logo_->load(dark ? QStringLiteral(":/brand/faifocode-logo-dark.svg")
                     : QStringLiteral(":/brand/faifocode-logo-light.svg"));
}

void BrandLockup::setWordSize(const qreal logicalPixels) {
    if (qFuzzyCompare(wordSize_, logicalPixels))
        return;
    wordSize_ = logicalPixels;
    geometryChangedByAppearance();
}

void BrandLockup::geometryChangedByAppearance() {
    updateGeometry();
    resize(sizeHint());
    update();
}

qreal BrandLockup::scaledWordSize() const {
    return faifo::Appearance::instance().scaled(wordSize_);
}

qreal BrandLockup::boxHeight() const { return scaledWordSize() * boxScale; }

QFont BrandLockup::wordFont() const {
    QFont font = wordmarkFont(scaledWordSize());
    font.setLetterSpacing(QFont::AbsoluteSpacing, scaledWordSize() * letterSpacingScale);
    return font;
}

QColor BrandLockup::textColor() const {
    return faifo::Tokens::color(u"text-main", faifo::Appearance::instance().theme());
}

QColor BrandLockup::brandColor() const {
    return faifo::Tokens::color(u"accent-text", faifo::Appearance::instance().theme());
}

QSizeF BrandLockup::contentSize() const {
    if (logo_) {
        const QSizeF drawing = logo_->viewBoxF().size();
        return {drawing.isEmpty() ? 0 : boxHeight() * drawing.width() / drawing.height(),
                boxHeight()};
    }
    const QFontMetricsF word(wordFont());
    return {boxHeight() * (1 + gapScale) + word.horizontalAdvance(productName()),
            qMax(boxHeight(), word.height())};
}

QSize BrandLockup::sizeHint() const {
    const QSizeF size = contentSize();
    return {qCeil(size.width()), qCeil(size.height())};
}

QRectF BrandLockup::markRect() const {
    if (logo_)
        return {};
    return {0, (height() - boxHeight()) / 2, boxHeight(), boxHeight()};
}

QRectF BrandLockup::wordRect() const {
    if (logo_) {
        const QSizeF logo = contentSize();
        return {QPointF(0, (height() - logo.height()) / 2), logo};
    }
    const QFontMetricsF word(wordFont());
    const qreal wordHeight = word.height();
    return {boxHeight() * (1 + gapScale), (height() - wordHeight) / 2,
            word.horizontalAdvance(productName()), wordHeight};
}

void BrandLockup::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    if (logo_)
        logo_->render(&painter, wordRect());
    else
        paintMarkAndWordmark(painter);
}

void BrandLockup::paintMarkAndWordmark(QPainter& painter) {
    if (!mark_.isNull()) {
        const QRectF mark = markRect();
        const QTransform toDevice = painter.deviceTransform();
        const qreal scale = toDevice.m11();
        const int side = qMax(1, qRound(mark.width() * scale));
        // Filter the full source area when shrinking, then blit at native pixel size.
        if (renderedMark_.width() != side || renderedMark_.devicePixelRatio() != scale) {
            renderedMark_ = QPixmap::fromImage(
                mark_.scaled(side, side, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
            renderedMark_.setDevicePixelRatio(scale);
        }
        const QPointF position = toDevice.map(mark.topLeft());
        painter.drawPixmap(toDevice.inverted().map(QPointF(position.toPoint())), renderedMark_);
    }

    const QFont font = wordFont();
    const QFontMetricsF metrics(font);
    const QRectF word = wordRect();
    const qreal baseline = word.top() + metrics.ascent();
    painter.setFont(font);
    painter.setPen(textColor());
    painter.drawText(QPointF(word.left(), baseline), wordmarkLead);
    painter.setPen(brandColor());
    painter.drawText(QPointF(word.left() + metrics.horizontalAdvance(wordmarkLead), baseline),
                     wordmarkAccent);
}

} // namespace faifocode
