#include "ui/SymbolIcon.h"
#include "FaifoIcons.h"
#include <QtTest>
using namespace faifocode;
class SymbolIconTest final : public QObject {
    Q_OBJECT
  private slots:
    void drawsTheKitMasterAtEachScale() {
        for (int box : {12, 14, 16, 18, 20, 24, 32}) {
            for (qreal dpr : {1.0, 2.0}) {
                const auto image = symbol_icon::pixmap("plus", Qt::blue, {box, box}, dpr).toImage();
                QCOMPARE(image.size(), QSize(qRound(box * dpr), qRound(box * dpr)));
                int ink = 0;
                for (int y = 0; y < image.height(); ++y)
                    for (int x = 0; x < image.width(); ++x) {
                        const QColor pixel = image.pixelColor(x, y);
                        if (pixel.alpha() > 128) {
                            ++ink;
                            QCOMPARE(pixel.blue(), 255);
                            QCOMPARE(pixel.red(), 0);
                        }
                    }
                QVERIFY(ink > 0);
                QVERIFY(ink < image.width() * image.height());
            }
        }
    }

    void mapsLegacyNamesWithoutSvgResources() {
        for (const char* name :
             {"plus", "x", "chevron-down", "copy", "git-branch", "network", "bot", "search",
              "square-terminal", "file-code", "shield", "lock"}) {
            const auto code = faifo::Icons::codeForLucide(QString::fromLatin1(name));
            QVERIFY2(!code.isEmpty(), name);
            QVERIFY2(!faifo::Icons::icon(code).isNull(), name);
        }
        QVERIFY(!QFile::exists(QStringLiteral(":/agent/icons/plus.svg")));
        QVERIFY(!QFile::exists(QStringLiteral(":/atlas/icons/plus.svg")));
        // The agent resources are linked, so the removals above are real. The logo is a drawn
        // word, one drawing for light and one for dark grounds; no mark is left beside it.
        for (const char* theme : {"light", "dark"})
            QVERIFY2(QFile::exists(QStringLiteral(":/agent/brand/faifocode-logo-%1.svg")
                                       .arg(QLatin1String(theme))),
                     theme);
        for (const char* mark :
             {"faifocode-mark.png", "faifocode-mark-64.png", "faifocode-mark-128.png"})
            QVERIFY2(!QFile::exists(QStringLiteral(":/agent/icons/%1").arg(QLatin1String(mark))),
                     mark);
        for (const char* old :
             {"faifocode-mark-light.svg", "faifocode-mark-dark.svg", "faifocode-mark-tile.svg"})
            QVERIFY2(!QFile::exists(QStringLiteral(":/agent/icons/%1").arg(QLatin1String(old))),
                     old);
        QVERIFY(!QFile::exists(QStringLiteral(":/agent/brand/faifocode-logo-light.png")));
        QVERIFY(QFile::exists(QStringLiteral(":/agent/BrandLockup.qml")));
    }
};
QTEST_MAIN(SymbolIconTest)
#include "SymbolIconTest.moc"
