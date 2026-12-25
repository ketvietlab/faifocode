#include "RenamedFont.h"
#include "terminal/TerminalSession.h"
#include "terminal/TerminalView.h"
#include "ui/BundledFonts.h"

#include <QFontMetricsF>
#include <QImage>
#include <QTest>

#include <utility>

namespace faifocode {
namespace {

constexpr int leftPadding = 10;
constexpr int topPadding = 8;
constexpr int lineHeight = 60; // Taller than any size below, so every view has the same rows.
constexpr int defaultSize = 14;

const QString bundled = QStringLiteral("Porto Faifo Mono");

struct Terminal final {
    explicit Terminal(const QString& family, const int size = defaultSize) : view(session) {
        view.resize(600, 200);
        view.setTypography(size, lineHeight, family);
    }

    [[nodiscard]] int cellWidth() const {
        return QFontMetrics(view.font()).horizontalAdvance(QLatin1Char('M'));
    }

    // One character at the start of a row and what it leaves around itself.
    [[nodiscard]] QImage drawn(const QByteArray& style, const char letter = 'M') {
        session.feedOutput("\x1b[0m\x1b[2J\x1b[?25l\x1b[H\x1b[" + style + 'm' + letter + "\x1b[0m");
        const QImage image =
            view.viewport()->grab().toImage().convertToFormat(QImage::Format_RGB32);
        const qreal ratio = image.devicePixelRatio();
        return image.copy(0, qRound(topPadding * ratio), qRound(100 * ratio),
                          qRound(lineHeight * ratio));
    }

    TerminalSession session;
    TerminalView view;
};

// How much of the text colour an image has.
qint64 ink(const QImage& image, const int fromColumn = 0) {
    const QRgb page = image.pixel(0, 0);
    qint64 sum = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = fromColumn; x < image.width(); ++x) {
            const QRgb pixel = image.pixel(x, y);
            sum += std::abs(qRed(pixel) - qRed(page)) + std::abs(qGreen(pixel) - qGreen(page)) +
                   std::abs(qBlue(pixel) - qBlue(page));
        }
    }
    return sum;
}

} // namespace

// Bold cells are drawn in the Bold face the font has, not in a lighter one that Qt thickened.
// Everything is compared as the terminal itself draws it.
class TerminalBoldTextTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void bundledFontUsesItsBoldFace_data();
    void bundledFontUsesItsBoldFace();
    void boldLetterStaysInItsCell_data();
    void boldLetterStaysInItsCell();
    void fontWithoutBoldStillStandsOut();
    void followsAFontChange();

  private:
    QString onlyRegular_;
    QString onlyBold_;
    QString upToMedium_;
};

void TerminalBoldTextTest::initTestCase() {
    const QStringList families = registerBundledFonts();
    QVERIFY(families.contains(bundled));
    onlyRegular_ = renamedMonoFamily({QStringLiteral("Regular")}, "Solo");
    onlyBold_ = renamedMonoFamily({QStringLiteral("Bold")}, "Full");
    upToMedium_ = renamedMonoFamily({QStringLiteral("Regular"), QStringLiteral("Medium")}, "Half");
    for (const auto& [family, faces] :
         {std::pair{onlyRegular_, 1}, std::pair{onlyBold_, 1}, std::pair{upToMedium_, 2}}) {
        QVERIFY(!family.isEmpty() && !families.contains(family));
        QCOMPARE(QFontDatabase::styles(family).size(), faces);
    }
}

void TerminalBoldTextTest::bundledFontUsesItsBoldFace_data() {
    QTest::addColumn<int>("size");
    for (const int size : {11, 13, defaultSize, 18, 24}) {
        QTest::addRow("%d px", size) << size;
    }
}

void TerminalBoldTextTest::bundledFontUsesItsBoldFace() {
    QFETCH(int, size);
    Terminal terminal(bundled, size);
    // Ordinary text in a family of one face is that face, with nothing for Qt to thicken.
    Terminal bold(onlyBold_, size);
    QCOMPARE(terminal.drawn("1"), bold.drawn("0"));
    QCOMPARE(terminal.drawn("1;3"), bold.drawn("3"));
    QCOMPARE(terminal.drawn("1;4;9"), bold.drawn("4;9"));
    QVERIFY(terminal.drawn("1;3") != terminal.drawn("1"));
    QCOMPARE(terminal.drawn("0"), Terminal(onlyRegular_, size).drawn("0"));
}

void TerminalBoldTextTest::boldLetterStaysInItsCell_data() { bundledFontUsesItsBoldFace_data(); }

void TerminalBoldTextTest::boldLetterStaysInItsCell() {
    QFETCH(int, size);
    Terminal terminal(bundled, size);
    QFont boldFont = terminal.view.font();
    boldFont.setBold(true);
    QCOMPARE(QFontMetricsF(boldFont).horizontalAdvance(QLatin1Char('M')),
             QFontMetricsF(terminal.view.font()).horizontalAdvance(QLatin1Char('M')));
    for (const char letter : {'M', 'W', 'm', '@'}) {
        const QImage regular = terminal.drawn("0", letter);
        const QImage bold = terminal.drawn("1", letter);
        const int next = qRound((leftPadding + terminal.cellWidth()) * bold.devicePixelRatio());
        const QByteArray measured =
            QStringLiteral("%1: ink %2 and bold %3, past the cell %4 and bold %5")
                .arg(QLatin1Char(letter))
                .arg(ink(regular))
                .arg(ink(bold))
                .arg(ink(regular, next))
                .arg(ink(bold, next))
                .toUtf8();
        // Smoothing leaves a trace past the cell in Regular too. An emboldened M left 18%.
        QVERIFY2(ink(bold, next) <= ink(regular, next) + ink(bold) / 100, measured.constData());
        // '@' has little room to grow, the letters do.
        QVERIFY2(letter == '@' ? ink(bold) > ink(regular) : ink(bold) * 10 > ink(regular) * 12,
                 measured.constData());
    }
}

void TerminalBoldTextTest::fontWithoutBoldStillStandsOut() {
    for (const QString& family : {onlyRegular_, upToMedium_}) {
        Terminal terminal(family);
        for (const auto& [plain, bold] : {std::pair{"0", "1"}, std::pair{"3", "1;3"}}) {
#ifdef Q_OS_LINUX
            // A font with a second weight still shows bold there, in that weight.
            if (family == onlyRegular_)
                QEXPECT_FAIL("", "Qt's FreeType engine never emboldens a fixed-width face",
                             Continue);
#endif
            QVERIFY2(ink(terminal.drawn(bold)) > ink(terminal.drawn(plain)), qPrintable(family));
        }
    }
}

void TerminalBoldTextTest::followsAFontChange() {
    Terminal terminal(bundled);
    const auto looksLike = [&terminal](const QString& family, const int size) {
        Terminal fresh(family, size);
        return terminal.drawn("1") == fresh.drawn("1") &&
               terminal.drawn("1;3") == fresh.drawn("1;3");
    };
    const QImage before = terminal.drawn("1");
    for (const auto& [family, size] :
         {std::pair{onlyRegular_, defaultSize}, std::pair{upToMedium_, defaultSize},
          std::pair{bundled, 18}, std::pair{bundled, 11}, std::pair{QString(), defaultSize}}) {
        terminal.view.setTypography(size, lineHeight, family);
        QVERIFY2(looksLike(family, size), qPrintable(family));
    }
    terminal.view.setTypography(defaultSize, lineHeight, bundled);
    QCOMPARE(terminal.drawn("1"), before);
    // A style sheet of the application changes the font without setTypography.
    terminal.view.setStyleSheet(
        QStringLiteral("* { font-family: \"%1\"; font-size: %2px; }").arg(onlyRegular_).arg(18));
    QVERIFY(looksLike(onlyRegular_, 18));
}

} // namespace faifocode

QTEST_MAIN(faifocode::TerminalBoldTextTest)
#include "TerminalBoldTextTest.moc"
