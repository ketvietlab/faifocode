#pragma once

#include <QImage>
#include <QPixmap>
#include <QWidget>

class QSvgRenderer;

namespace faifocode {

// The product's logo at the interface zoom, in the colours of the theme. FaifoCode is one drawn
// word (assets/brand/faifocode-logo-*.svg); FaifoText is its mark and a typed wordmark. Both
// fill a box of the same height, so they sit in the same layouts.
class BrandLockup : public QWidget {
    Q_OBJECT

  public:
    enum class Edition { Lite, Pro };

    explicit BrandLockup(Edition edition, QWidget* parent = nullptr);

    [[nodiscard]] Edition edition() const { return edition_; }
    // The type size the logo stands beside at 100% zoom; the mock's sidebar uses 17.
    void setWordSize(qreal logicalPixels);
    [[nodiscard]] qreal wordSize() const { return wordSize_; }
    [[nodiscard]] QString productName() const;

    // Geometry at the current zoom, exposed for tests.
    [[nodiscard]] qreal scaledWordSize() const;
    [[nodiscard]] qreal boxHeight() const;
    [[nodiscard]] QRectF markRect() const; // empty for FaifoCode, which has no mark
    [[nodiscard]] QRectF wordRect() const;
    [[nodiscard]] QFont wordFont() const;
    [[nodiscard]] QColor textColor() const;
    [[nodiscard]] QColor brandColor() const;

    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override { return sizeHint(); }

  protected:
    void paintEvent(QPaintEvent* event) override;

  private:
    [[nodiscard]] QSizeF contentSize() const;
    void loadLogo();
    void paintMarkAndWordmark(QPainter& painter);
    void geometryChangedByAppearance();

    Edition edition_;
    qreal wordSize_ = 17;
    QSvgRenderer* logo_{nullptr}; // FaifoCode only
    QImage mark_;                 // FaifoText only
    QPixmap renderedMark_;
};

} // namespace faifocode
