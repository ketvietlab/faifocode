#include "editor/MachineImage.h"

#include <QBuffer>
#include <QImageReader>
#include <QPainter>
#include <QSet>
#include <QSvgRenderer>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

namespace faifocode::machine_image {
namespace {
// A vector image states its own size, so a few bytes could ask for gigabytes of pixels.
constexpr int maximumVectorSide = 4096;

// Only a part of the same document or inline data.
bool staysInside(const QString& reference) {
    const QString target = reference.trimmed();
    return target.isEmpty() || target.startsWith(u'#') ||
           target.startsWith(QLatin1String("data:"), Qt::CaseInsensitive);
}

QByteArray selfContained(const QByteArray& svg) {
    QByteArray result;
    QXmlStreamReader reader(svg);
    QXmlStreamWriter writer(&result);
    while (!reader.atEnd()) {
        switch (reader.readNext()) {
        case QXmlStreamReader::StartElement: {
            // Names keep the prefixes they came with: Qt SVG looks for "xlink:href" by that name.
            writer.writeStartElement(reader.qualifiedName().toString());
            for (const QXmlStreamNamespaceDeclaration& declared : reader.namespaceDeclarations())
                writer.writeAttribute(declared.prefix().isEmpty()
                                          ? QStringLiteral("xmlns")
                                          : QStringLiteral("xmlns:") + declared.prefix(),
                                      declared.namespaceUri().toString());
            for (const QXmlStreamAttribute& attribute : reader.attributes()) {
                if (attribute.name().compare(QLatin1String("href"), Qt::CaseInsensitive) == 0 &&
                    !staysInside(attribute.value().toString()))
                    continue;
                writer.writeAttribute(attribute.qualifiedName().toString(),
                                      attribute.value().toString());
            }
            break;
        }
        case QXmlStreamReader::EndElement:
            writer.writeEndElement();
            break;
        case QXmlStreamReader::Characters:
            writer.writeCharacters(reader.text().toString());
            break;
        default: // The document type, processing instructions and comments stay out.
            break;
        }
    }
    return reader.hasError() ? QByteArray{} : result;
}
} // namespace

Decoded raster(const QByteArray& bytes) {
    static const QSet<QByteArray> formats{"png", "jpg", "jpeg", "gif", "webp",
                                          "bmp", "ico", "icns", "tif", "tiff"};
    QBuffer buffer;
    buffer.setData(bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    reader.setAutoTransform(true);
    const QByteArray format = reader.format().toLower();
    if (!formats.contains(format))
        return {{}, {}, QStringLiteral("The file does not contain an image this app can show.")};
    const QImage image = reader.read();
    if (image.isNull())
        return {
            {}, {}, QStringLiteral("The image could not be read: %1").arg(reader.errorString())};
    return {image, format, {}};
}

Decoded vector(const QByteArray& bytes, const qreal pixelRatio) {
    const QByteArray svg = selfContained(bytes);
    QSvgRenderer renderer;
    if (svg.isEmpty() || !renderer.load(svg) || renderer.defaultSize().isEmpty())
        return {{}, {}, QStringLiteral("The SVG image could not be read.")};
    const QSize size = renderer.defaultSize();
    if (size.width() > maximumVectorSide || size.height() > maximumVectorSide)
        return {{}, {}, QStringLiteral("The SVG image is too large to show.")};
    QImage image(size * pixelRatio, QImage::Format_ARGB32_Premultiplied);
    if (image.isNull())
        return {{}, {}, QStringLiteral("The SVG image is too large to show.")};
    image.fill(Qt::transparent);
    QPainter painter(&image);
    renderer.render(&painter);
    painter.end();
    image.setDevicePixelRatio(pixelRatio);
    return {image, "svg", {}};
}

} // namespace faifocode::machine_image
