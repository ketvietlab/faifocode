// Text in a scheme's own colors is readable on what it is painted on. The tests read the colors
// from the painted view, never from the code that picks them.
#include "terminal/TerminalSession.h"
#include "terminal/TerminalView.h"
#include "ui/theme/ColorScheme.h"
#include "ui/theme/ColorSchemeCatalog.h"

#include <QApplication>
#include <QFontMetrics>
#include <QImage>
#include <QInputMethodEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace faifocode {
namespace {

constexpr int leftPadding = 10;
constexpr int topPadding = 8;
// Large enough for a stem of the letter M to cover whole pixels, which then have the exact color.
constexpr int fontSize = 40;
constexpr int lineHeight = 56;

double contrast(const QColor& first, const QColor& second) {
    const auto luminance = [](const QColor& color) {
        const auto linear = [](const double channel) {
            return channel <= 0.04045 ? channel / 12.92 : std::pow((channel + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF()) +
               0.0722 * linear(color.blueF());
    };
    const double a = luminance(first);
    const double b = luminance(second);
    return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
}

int distance(const QColor& first, const QColor& second) {
    return std::abs(first.red() - second.red()) + std::abs(first.green() - second.green()) +
           std::abs(first.blue() - second.blue());
}

QByteArray sgr(const int slot) {
    if (slot < 0)
        return "\x1b[39m";
    return "\x1b[" + QByteArray::number(slot < 8 ? 30 + slot : 82 + slot) + 'm';
}

struct Painted final {
    QColor text;
    QColor fill;
};

struct Terminal final {
    explicit Terminal(const ColorScheme& scheme) : view(session) {
        view.resize(1000, 640);
        view.setTypography(fontSize, lineHeight);
        view.applyColorScheme(scheme);
        view.show();
    }

    [[nodiscard]] QRect cell(const int row, const int column) const {
        const QFontMetrics metrics(view.font());
        const int width = std::max(1, metrics.horizontalAdvance(QLatin1Char('M')));
        const int height = std::max(metrics.height(), lineHeight);
        return {leftPadding + column * width, topPadding + row * height, width, height};
    }

    [[nodiscard]] QImage image() {
        return view.viewport()->grab().toImage().convertToFormat(QImage::Format_RGB32);
    }

    // The fill is in the corner of an area, and the text's own color is the one furthest from it:
    // the smoothed edges of a letter lie between the two.
    [[nodiscard]] static Painted colorsIn(const QImage& image, const QRect& area) {
        Painted colors;
        colors.fill = image.pixelColor(area.topLeft() + QPoint(1, 1));
        colors.text = colors.fill;
        for (int y = area.top(); y <= area.bottom(); ++y)
            for (int x = area.left(); x <= area.right(); ++x)
                if (const QColor pixel = image.pixelColor(x, y);
                    distance(pixel, colors.fill) > distance(colors.text, colors.fill))
                    colors.text = pixel;
        return colors;
    }

    [[nodiscard]] Painted colorsAt(const int row, const int column) {
        return colorsIn(image(), cell(row, column));
    }

    // A color as the scheme has it: -1 is the default text, others are the 16 ANSI colors.
    [[nodiscard]] QColor schemeColor(const int slot) const {
        VTermColor color;
        if (slot < 0)
            color = session.cellAt(session.rows() - 1, 0).fg;
        else
            vterm_color_indexed(&color, static_cast<uint8_t>(slot));
        session.convertColorToRgb(color);
        return {color.rgb.red, color.rgb.green, color.rgb.blue};
    }

    TerminalSession session;
    TerminalView view;
};

// The default text and the 16 ANSI colors, clear of the search bar.
constexpr int firstRow = 3;
constexpr int perRow = 6;

QByteArray everyColor() {
    QByteArray output;
    for (int slot = -1; slot < 16; ++slot) {
        const int index = slot + 1;
        output += "\x1b[" + QByteArray::number(firstRow + index / perRow + 1) + ';' +
                  QByteArray::number(2 * (index % perRow) + 1) + 'H' + sgr(slot) + 'M';
    }
    return output + "\x1b[0m";
}

QString described(const QString& where, const Painted& painted, const QColor& original) {
    return QStringLiteral("%1: %2 on %3 is %4:1, the scheme's color is %5")
        .arg(where, painted.text.name(), painted.fill.name())
        .arg(contrast(painted.text, painted.fill), 0, 'f', 2)
        .arg(original.name());
}

// Each translucent layer is rounded to whole color steps when it is painted, by the painter's own
// rule. Two layers move the contrast by up to 3 percent, so a color at a limit may go either way.
constexpr double layerRounding = 0.03;

// Every color keeps its exact value where it can be read, and is moved where it cannot.
void compareEveryColor(Terminal& terminal, int* moved = nullptr, const double rounding = 0) {
    const QImage image = terminal.image();
    for (int slot = -1; slot < 16; ++slot) {
        const int index = slot + 1;
        const Painted painted = Terminal::colorsIn(
            image, terminal.cell(firstRow + index / perRow, 2 * (index % perRow)));
        const QColor original = terminal.schemeColor(slot);
        const QString text = described(QStringLiteral("color %1").arg(slot), painted, original);
        const double before = contrast(original, painted.fill);
        if (before >= 3 * (1 + rounding) ||
            (before >= 3 * (1 - rounding) && painted.text == original)) {
            QVERIFY2(painted.text == original, qPrintable(text));
            continue;
        }
        QVERIFY2(contrast(painted.text, painted.fill) >= 4.5 * (1 - rounding), qPrintable(text));
        if (moved != nullptr)
            ++*moved;
    }
}

ColorScheme light() { return builtinColorScheme(SchemeKind::Light); }
ColorScheme dark() { return builtinColorScheme(SchemeKind::Dark); }
QColor pageOf(const ColorScheme& scheme) { return scheme.terminal.value(QStringLiteral("bg")); }

const QColor white(Qt::white);

} // namespace

class TerminalTextColorsTest final : public QObject {
    Q_OBJECT

  private slots:
    void whiteIsReadableOnTheLightScheme();
    void everyBuiltinScheme_data();
    void everyBuiltinScheme();
    void keepsTheHue();
    void whiteStaysWhiteOnADarkFill();
    void reversedText();
    void hiddenTextStaysHidden();
    void faintTextIsOrdinaryText();
    void chosenColoursStay();
    void joiningCharactersKeepTheirColour_data();
    void joiningCharactersKeepTheirColour();
    void selectedAndFoundText_data();
    void selectedAndFoundText();
    void translucentColours();
    void decorationsAreReadable();
    void followsASchemeChange();
};

void TerminalTextColorsTest::whiteIsReadableOnTheLightScheme() {
    Terminal terminal(light());
    terminal.session.feedOutput("\x1b[97mM");
    // The premise: the scheme's white is lost on its background.
    QCOMPARE(terminal.schemeColor(15), white);
    const Painted painted = terminal.colorsAt(0, 0);
    QCOMPARE(painted.fill, pageOf(light()));
    QVERIFY(contrast(white, painted.fill) < 1.2);
    QVERIFY2(contrast(painted.text, painted.fill) >= 4.5,
             qPrintable(described(QStringLiteral("white"), painted, white)));
}

void TerminalTextColorsTest::everyBuiltinScheme_data() {
    QTest::addColumn<ColorScheme>("scheme");
    QTemporaryDir directory;
    const auto schemes = ColorSchemeCatalog(directory.path()).list();
    QVERIFY(schemes.size() >= 10);
    for (const ColorScheme& scheme : schemes)
        QTest::newRow(qPrintable(scheme.id)) << scheme;
}

void TerminalTextColorsTest::everyBuiltinScheme() {
    QFETCH(ColorScheme, scheme);
    Terminal terminal(scheme);
    terminal.session.feedOutput(everyColor());
    compareEveryColor(terminal);
}

void TerminalTextColorsTest::keepsTheHue() {
    ColorScheme scheme = dark();
    scheme.terminal[QStringLiteral("bg")] = QColor(0x10, 0x10, 0x10);
    scheme.terminal[QStringLiteral("ansi4")] = QColor(0x00, 0x00, 0x60);
    scheme.terminal[QStringLiteral("ansi1")] = QColor(0x40, 0x00, 0x00);
    Terminal terminal(scheme);
    terminal.session.feedOutput("\x1b[34mM \x1b[31mM");
    const Painted blue = terminal.colorsAt(0, 0);
    const Painted red = terminal.colorsAt(0, 2);
    QVERIFY(contrast(blue.text, blue.fill) >= 4.5);
    QVERIFY(contrast(red.text, red.fill) >= 4.5);
    QVERIFY2(std::abs(blue.text.hslHue() - 240) <= 2, qPrintable(blue.text.name()));
    QVERIFY2(red.text.hslHue() <= 2 || red.text.hslHue() >= 358, qPrintable(red.text.name()));
}

void TerminalTextColorsTest::whiteStaysWhiteOnADarkFill() {
    Terminal terminal(light());
    terminal.session.feedOutput("\x1b[97;44mM\x1b[0m \x1b[97;41mM\x1b[0m \x1b[97;48;2;0;0;90mM");
    for (const int column : {0, 2, 4}) {
        const Painted painted = terminal.colorsAt(0, column);
        QVERIFY(contrast(white, painted.fill) >= 3);
        QCOMPARE(painted.text, white);
    }
    QCOMPARE(terminal.colorsAt(0, 0).fill, terminal.schemeColor(4));
}

void TerminalTextColorsTest::reversedText() {
    Terminal terminal(light());
    const QColor page = pageOf(light());
    terminal.session.feedOutput("\x1b[7mM\x1b[0m \x1b[7;97mM\x1b[0m \x1b[7;34mM");
    const Painted ordinary = terminal.colorsAt(0, 0);
    QCOMPARE(ordinary.fill, terminal.schemeColor(-1));
    QCOMPARE(ordinary.text, page);
    // The white is the fill now and stays; the text in the page's color is what moves.
    const Painted onWhite = terminal.colorsAt(0, 2);
    QCOMPARE(onWhite.fill, white);
    QVERIFY(contrast(onWhite.text, white) >= 4.5);
    const Painted onBlue = terminal.colorsAt(0, 4);
    QCOMPARE(onBlue.fill, terminal.schemeColor(4));
    QCOMPARE(onBlue.text, page);
}

void TerminalTextColorsTest::hiddenTextStaysHidden() {
    ColorScheme scheme = dark();
    // An ANSI color that equals the page is a scheme's accident; the same color twice is not.
    scheme.terminal[QStringLiteral("ansi8")] = pageOf(scheme);
    Terminal terminal(scheme);
    terminal.session.feedOutput("\x1b[8mM\x1b[0m \x1b[8;90mM\x1b[0m \x1b[8;7mM\x1b[0m "
                                "\x1b[30;40mM\x1b[0m \x1b[7;97;107mM\x1b[0m \x1b[90mM");
    for (const int column : {0, 2, 4, 6, 8}) {
        const Painted painted = terminal.colorsAt(0, column);
        // Smoothing the edges of a letter may round its own color by one step.
        QVERIFY2(distance(painted.text, painted.fill) <= 3,
                 qPrintable(described(QStringLiteral("column %1").arg(column), painted, white)));
    }
    const Painted accident = terminal.colorsAt(0, 10);
    QVERIFY(contrast(accident.text, accident.fill) >= 4.5);
}

void TerminalTextColorsTest::faintTextIsOrdinaryText() {
    // libvterm drops SGR 2. This fails once it does not, and faint text then needs a rule.
    Terminal terminal(light());
    terminal.session.feedOutput("\x1b[2;97mM\x1b[0m \x1b[97mM\x1b[0m \x1b[2mM");
    QCOMPARE(terminal.colorsAt(0, 0).text, terminal.colorsAt(0, 2).text);
    QCOMPARE(terminal.colorsAt(0, 4).text, terminal.schemeColor(-1));
}

void TerminalTextColorsTest::chosenColoursStay() {
    Terminal terminal(light());
    // 231 is the white of the 256 colors.
    terminal.session.feedOutput("\x1b[38;5;231mM \x1b[38;2;250;250;250mM \x1b[38;5;15mM");
    QCOMPARE(terminal.colorsAt(0, 0).text, white);
    QCOMPARE(terminal.colorsAt(0, 2).text, QColor(250, 250, 250));
    // The first 16 of the 256 are the scheme's own.
    const Painted ansi = terminal.colorsAt(0, 4);
    QVERIFY(contrast(ansi.text, ansi.fill) >= 4.5);
}

void TerminalTextColorsTest::joiningCharactersKeepTheirColour_data() {
    QTest::addColumn<char32_t>("character");
    QTest::addColumn<bool>("joins");
    QTest::newRow("horizontal line") << char32_t{0x2501} << true;
    QTest::newRow("corner") << char32_t{0x250F} << true;
    QTest::newRow("full block") << char32_t{0x2588} << true;
    QTest::newRow("last block element") << char32_t{0x259F} << true;
    QTest::newRow("powerline separator") << char32_t{0xE0B0} << true;
    QTest::newRow("powerline separator, left") << char32_t{0xE0B2} << true;
    QTest::newRow("powerline extra separator") << char32_t{0xE0D4} << true;
    QTest::newRow("sextant") << char32_t{0x1FB00} << true;
    QTest::newRow("octant") << char32_t{0x1CD00} << true;
    QTest::newRow("powerline branch, a sign beside text") << char32_t{0xE0A0} << false;
    QTest::newRow("letter") << char32_t{'M'} << false;
}

void TerminalTextColorsTest::joiningCharactersKeepTheirColour() {
    QFETCH(char32_t, character);
    QFETCH(bool, joins);
    Terminal terminal(light());
    const QByteArray text = QString::fromUcs4(&character, 1).toUtf8();
    terminal.session.feedOutput("\x1b[?25l\x1b[3;9H\x1b[97m" + text);
    // A full block leaves no corner of its cell, so the page's color comes from elsewhere.
    const QColor page = pageOf(light());
    const QImage image = terminal.image();
    bool kept = false;
    bool moved = false;
    // Without a Powerline font the system may use another font's character for the same code, drawn
    // beside the cell.
    const QRect cell = terminal.cell(2, 8);
    const QRect area =
        cell.adjusted(-2 * cell.width(), -cell.height() / 2, 2 * cell.width(), cell.height() / 2);
    for (int y = area.top(); y <= area.bottom(); ++y)
        for (int x = area.left(); x <= area.right(); ++x) {
            kept = kept || image.pixelColor(x, y) == white;
            moved = moved || contrast(image.pixelColor(x, y), page) > 1.5;
        }
    // A font without the character draws a box in the same color.
    QCOMPARE(kept, joins);
    QCOMPARE(moved, !joins);
}

void TerminalTextColorsTest::selectedAndFoundText_data() { everyBuiltinScheme_data(); }

void TerminalTextColorsTest::selectedAndFoundText() {
    QFETCH(ColorScheme, scheme);
    Terminal terminal(scheme);
    terminal.session.feedOutput(everyColor());
    const QColor page = terminal.colorsAt(firstRow, 0).fill;

    terminal.view.openSearch();
    terminal.view.findChild<QLineEdit*>(QStringLiteral("terminalSearchEdit"))
        ->setText(QStringLiteral("M"));
    auto* status = terminal.view.findChild<QLabel*>(QStringLiteral("terminalSearchStatus"));
    QTRY_VERIFY(status->text().endsWith(QStringLiteral("/ 17")));
    QVERIFY(terminal.colorsAt(firstRow, 0).fill != page);
    compareEveryColor(terminal, nullptr, layerRounding);

    // Both at once: the selection is painted over the matches.
    const QColor found = terminal.colorsAt(firstRow, 2).fill;
    terminal.view.selectAll();
    QVERIFY(terminal.colorsAt(firstRow, 2).fill != found);
    compareEveryColor(terminal, nullptr, layerRounding);
}

void TerminalTextColorsTest::translucentColours() {
    ColorScheme scheme = light();
    scheme.terminal[QStringLiteral("bg")] = QColor(20, 20, 20, 30);
    scheme.terminal[QStringLiteral("fg")] = QColor(0, 0, 0, 40);
    scheme.terminal[QStringLiteral("ansi1")] = QColor(255, 0, 0, 50);
    Terminal terminal(scheme);
    terminal.session.feedOutput(everyColor());
    int moved = 0;
    compareEveryColor(terminal, &moved);
    QVERIFY(moved >= 3);
}

void TerminalTextColorsTest::decorationsAreReadable() {
    ColorScheme scheme = light();
    const QColor page = pageOf(scheme);
    scheme.terminal[QStringLiteral("fg")] = page;
    scheme.terminal[QStringLiteral("ansi1")] = page;
    Terminal terminal(scheme);

    // The sign of a failed command, in the margin beside its prompt.
    terminal.session.feedOutput("\x1b]133;A\x07$ \x1b]133;B\x07make\r\n\x1b]133;C\x07one\r\n"
                                "\x1b]133;D;2\x07");
    const QRect margin(0, topPadding, leftPadding - 1, lineHeight);
    const Painted sign = Terminal::colorsIn(terminal.image(), margin);
    QCOMPARE(sign.fill, page);
    QVERIFY2(contrast(sign.text, page) >= 3, qPrintable(sign.text.name()));

    // Text an input method composes.
    terminal.session.feedOutput("\x1b[6;1H");
    QInputMethodEvent composing(QStringLiteral("M"), {});
    QApplication::sendEvent(&terminal.view, &composing);
    QVERIFY(contrast(terminal.colorsAt(5, 0).text, page) >= 4.5);

    // The line under a link that Cmd or Ctrl and the pointer point at, below its blank middle.
    terminal.session.feedOutput("\x1b[8;1H\x1b]8;;https://example.com\x07M   M\x1b]8;;\x07");
    const QPoint at = terminal.cell(7, 2).center();
    QVERIFY(terminal.colorsAt(7, 2).text == page);
    QMouseEvent move(QEvent::MouseMove, at, terminal.view.viewport()->mapToGlobal(at), Qt::NoButton,
                     Qt::NoButton, Qt::ControlModifier);
    QApplication::sendEvent(terminal.view.viewport(), &move);
    QTRY_VERIFY(contrast(terminal.colorsAt(7, 2).text, page) >= 4.5);
}

void TerminalTextColorsTest::followsASchemeChange() {
    QTemporaryDir directory;
    const ColorSchemeCatalog catalog(directory.path());
    Terminal terminal(light());
    QSignalSpy started(&terminal.session, &TerminalSession::started);
    terminal.session.feedOutput(everyColor());
    compareEveryColor(terminal);
    const QString text = terminal.view.visibleText();
    const QColor onLight = terminal.colorsAt(firstRow + 2, 8).text; // ansi15
    QVERIFY(onLight != white);

    // From here on nothing is printed: only the colors change.
    for (const char* id : {"builtin-dark", "builtin.nord", "builtin.solarized-dark",
                           "builtin.dracula", "builtin-light"}) {
        const auto loaded = catalog.load(QString::fromLatin1(id));
        QVERIFY(loaded.success);
        terminal.view.applyColorScheme(loaded.scheme);
        compareEveryColor(terminal);
        if (QTest::currentTestFailed())
            QFAIL(id);
    }
    QCOMPARE(terminal.colorsAt(firstRow + 2, 8).text, onLight);

    // A color of the profile's own over the same scheme, there and back.
    ColorScheme edited = light();
    edited.terminal[QStringLiteral("bg")] = QColor(0x10, 0x40, 0x10);
    terminal.view.applyColorScheme(edited);
    compareEveryColor(terminal);
    QCOMPARE(terminal.colorsAt(firstRow + 2, 8).text, white);
    terminal.view.applyColorScheme(light());
    QCOMPARE(terminal.colorsAt(firstRow + 2, 8).text, onLight);

    for (const SchemeKind kind : {SchemeKind::Dark, SchemeKind::Light}) {
        terminal.view.applyTheme(colorSchemePalette(resolveColorScheme(builtinColorScheme(kind))));
        compareEveryColor(terminal);
    }
    QCOMPARE(started.count(), 0);
    QCOMPARE(terminal.view.visibleText(), text);
}

} // namespace faifocode

QTEST_MAIN(faifocode::TerminalTextColorsTest)
#include "TerminalTextColorsTest.moc"
