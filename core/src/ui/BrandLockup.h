#pragma once

#include <QImage>
#include <QPixmap>
#include <QWidget>

namespace faifocode {

// Each product embeds its own mark. The accent colours follow the theme and the wordmark
// scales with the interface zoom.
class BrandLockup : public QWidget {
    Q_OBJECT

  public:
    enum class Edition { Lite, Pro };

    explicit BrandLockup(Edition edition, QWidget* parent = nullptr);

    [[nodiscard]] Edition edition() const { return edition_; }
    // The wordmark's pixel size at 100% zoom; the mock's sidebar uses 17.
    void setWordSize(qreal logicalPixels);
    [[nodiscard]] qreal wordSize() const { return wordSize_; }
    [[nodiscard]] QString productName() const;

    // Geometry at the current zoom, exposed for tests.
    [[nodiscard]] qreal scaledWordSize() const;
    [[nodiscard]] qreal markSize() const;
    [[nodiscard]] QRectF markRect() const;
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
    [[nodiscard]] QString wordmarkAccent() const;
    void geometryChangedByAppearance();

    Edition edition_;
    qreal wordSize_ = 17;
    QImage mark_;
    QPixmap renderedMark_;
};

} // namespace faifocode
