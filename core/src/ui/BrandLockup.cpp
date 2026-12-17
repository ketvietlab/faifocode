#include "ui/BrandLockup.h"

#include "FaifoAppearance.h"
#include "FaifoTokens.h"

#include <QFontMetricsF>
#include <QPainter>

namespace faifocode {

namespace {

constexpr qreal markScale = 1.45;    // mark side / wordmark pixel size
constexpr qreal gapScale = 0.12;     // gap / mark side
constexpr qreal letterSpacingScale = -0.015;

// The wordmark: the first part in the text colour, the second in the accent-text token.
const QString wordmarkLead = QStringLiteral("Faifo");

QFont wordmarkFont(qreal pixelSize) {
    QFont font(QStringLiteral("Porto Faifo Sans"));
    font.setWeight(QFont::Bold);
    font.setPixelSize(qMax(1, qRound(pixelSize)));
    return font;
}

} // namespace

BrandLockup::BrandLockup(const Edition edition, QWidget* parent)
    : QWidget(parent), edition_(edition),
      mark_(edition == Edition::Pro ? QStringLiteral(":/brand/faifocode-mark-256.png")
                                    : QStringLiteral(":/brand/faifotext-mark-256.png")) {
    setObjectName(QStringLiteral("brandLockup"));
    setAttribute(Qt::WA_TranslucentBackground);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setAccessibleName(productName());
    auto& appearance = faifo::Appearance::instance();
    connect(&appearance, &faifo::Appearance::themeChanged, this, [this] { update(); });
    connect(&appearance, &faifo::Appearance::zoomChanged, this,
            &BrandLockup::geometryChangedByAppearance);
}

QString BrandLockup::productName() const { return wordmarkLead + wordmarkAccent(); }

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

qreal BrandLockup::markSize() const { return scaledWordSize() * markScale; }

QFont BrandLockup::wordFont() const {
    QFont font = wordmarkFont(scaledWordSize());
    font.setLetterSpacing(QFont::AbsoluteSpacing, scaledWordSize() * letterSpacingScale);
    return font;
}

QString BrandLockup::wordmarkAccent() const {
    return edition_ == Edition::Pro ? QStringLiteral("Code") : QStringLiteral("Text");
}

QColor BrandLockup::textColor() const {
    return faifo::Tokens::color(u"text-main", faifo::Appearance::instance().theme());
}

QColor BrandLockup::brandColor() const {
    return faifo::Tokens::color(u"accent-text", faifo::Appearance::instance().theme());
}

QSizeF BrandLockup::contentSize() const {
    const QFontMetricsF word(wordFont());
    return {markSize() * (1 + gapScale) + word.horizontalAdvance(productName()),
            qMax(markSize(), word.height())};
}

QSize BrandLockup::sizeHint() const {
    const QSizeF size = contentSize();
    return {qCeil(size.width()), qCeil(size.height())};
}

QRectF BrandLockup::markRect() const {
    return {0, (height() - markSize()) / 2, markSize(), markSize()};
}

QRectF BrandLockup::wordRect() const {
    const QFontMetricsF word(wordFont());
    const qreal wordHeight = word.height();
    return {markSize() * (1 + gapScale), (height() - wordHeight) / 2,
            word.horizontalAdvance(productName()), wordHeight};
}

void BrandLockup::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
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
                     wordmarkAccent());
}

} // namespace faifocode
