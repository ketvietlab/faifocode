#include "remote/PairingQrCode.h"

#include "qrcodegen.hpp"

#include <QByteArray>
#include <QPainter>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace faifocode {

QImage makePairingQrCode(const QString& value, const int pixels) {
    if (value.isEmpty() || pixels < 64)
        return {};
    const QByteArray utf8 = value.toUtf8();
    try {
        const auto qr = qrcodegen::QrCode::encodeBinary(
            std::vector<std::uint8_t>(utf8.begin(), utf8.end()), qrcodegen::QrCode::Ecc::MEDIUM);
        // The four light modules a scanner needs around the code.
        constexpr int quietZone = 4;
        const int modules = qr.getSize() + 2 * quietZone;
        // Whole pixels per module, so every module keeps the same width.
        const int scale = std::max(1, pixels / modules);
        QImage image(modules * scale, modules * scale, QImage::Format_RGB32);
        image.fill(Qt::white);
        QPainter painter(&image);
        for (int y = 0; y < qr.getSize(); ++y)
            for (int x = 0; x < qr.getSize(); ++x)
                if (qr.getModule(x, y))
                    painter.fillRect((x + quietZone) * scale, (y + quietZone) * scale, scale, scale,
                                     Qt::black);
        return image;
    } catch (const qrcodegen::data_too_long&) {
        return {};
    }
}

} // namespace faifocode
