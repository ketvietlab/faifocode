#include "remote/PairingQrCode.h"

#include "qrcodegen.hpp"

#include <QtTest>

#include <cstdint>
#include <vector>

using faifocode::makePairingQrCode;

// The portable renderer (PairingQrCode.cpp). macOS draws with CoreImage instead.
class PairingQrCodeTest final : public QObject {
    Q_OBJECT

  private slots:
    void drawsTheEncodedModulesInsideAQuietZone() {
        const QString link = QStringLiteral("ketplus://pair?ticket=fixture&secret=%1&kv=2")
                                 .arg(QString(43, QLatin1Char('a')));
        const QByteArray utf8 = link.toUtf8();
        const auto qr = qrcodegen::QrCode::encodeBinary(
            std::vector<std::uint8_t>(utf8.begin(), utf8.end()), qrcodegen::QrCode::Ecc::MEDIUM);
        const int modules = qr.getSize() + 8;
        const int scale = 220 / modules;
        QVERIFY(scale >= 2);

        const QImage image = makePairingQrCode(link, 220);
        QCOMPARE(image.size(), QSize(modules * scale, modules * scale));
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                // getModule() is false outside the code, which is the quiet zone.
                const bool dark = qr.getModule(x / scale - 4, y / scale - 4);
                if (image.pixelColor(x, y) != QColor(dark ? Qt::black : Qt::white))
                    QFAIL(qPrintable(QStringLiteral("Wrong pixel at %1,%2").arg(x).arg(y)));
            }
        }
    }

    void refusesWhatItCannotDraw() {
        QVERIFY(makePairingQrCode({}, 220).isNull());
        QVERIFY(makePairingQrCode(QStringLiteral("ketplus://pair"), 32).isNull());
        QVERIFY(makePairingQrCode(QString(4000, QLatin1Char('a')), 220).isNull());
    }
};

QTEST_MAIN(PairingQrCodeTest)
#include "PairingQrCodeTest.moc"
