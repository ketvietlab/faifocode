#pragma once

#include <QByteArray>
#include <QImage>
#include <QString>

// Decodes image bytes another computer sent. Nothing in them can make this computer read a file:
// an SVG loses its document type, processing instructions and every reference outside itself, and
// a raster suffix never reaches the SVG decoder.
namespace faifocode::machine_image {

struct Decoded {
    QImage image; // Null when `error` says why.
    QByteArray format;
    QString error;
};

[[nodiscard]] Decoded raster(const QByteArray& bytes);
[[nodiscard]] Decoded vector(const QByteArray& bytes, qreal pixelRatio);

} // namespace faifocode::machine_image
