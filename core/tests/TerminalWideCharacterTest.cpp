#include "terminal/TerminalSession.h"
#include "terminal/TerminalView.h"

#include <QApplication>
#include <QClipboard>
#include <QFontMetrics>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QTest>

namespace faifocode {
namespace {

constexpr int leftPadding = 10;
constexpr int topPadding = 8;

int cellWidth(const TerminalView& terminal) {
    return qMax(1, QFontMetrics(terminal.font()).horizontalAdvance(QLatin1Char('M')));
}

int cellHeight(const TerminalView& terminal) {
    return qMax(QFontMetrics(terminal.font()).height(), 20);
}

QRect cellRect(const TerminalView& terminal, const int row, const int column) {
    const int width = cellWidth(terminal);
    const int height = cellHeight(terminal);
    return {leftPadding + column * width, topPadding + row * height, width, height};
}

void drag(TerminalView& terminal, const int row, const int from, const int to) {
    const QPoint first = cellRect(terminal, row, from).center();
    const QPoint last = cellRect(terminal, row, to).center();
    QTest::mousePress(terminal.viewport(), Qt::LeftButton, Qt::NoModifier, first);
    QTest::mouseMove(terminal.viewport(), last);
    QTest::mouseRelease(terminal.viewport(), Qt::LeftButton, Qt::NoModifier, last);
}

QImage drawn(TerminalView& terminal) {
    return terminal.viewport()->grab().toImage().convertToFormat(QImage::Format_RGB32);
}

QImage drawnCell(const TerminalView& terminal, const QImage& image, const int row, const int column,
                 const int span = 1) {
    const qreal ratio = image.devicePixelRatio();
    const QRect rect = cellRect(terminal, row, column);
    return image.copy(qRound(rect.x() * ratio), qRound(rect.y() * ratio),
                      qRound(span * rect.width() * ratio), qRound(rect.height() * ratio));
}

bool isOneColour(const QImage& image) {
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (image.pixel(x, y) != image.pixel(0, 0)) {
                return false;
            }
        }
    }
    return true;
}

} // namespace

// Double-width characters: libvterm keeps one in its left cell and marks the right cell, which
// has no text of its own.
class TerminalWideCharacterTest final : public QObject {
    Q_OBJECT

  private slots:
    void lineKeepsItsText_data();
    void lineKeepsItsText();
    void scrollbackKeepsItsText();
    void textKnowsItsColumns();
    void halfOverwrittenCharacterLeavesABlank_data();
    void halfOverwrittenCharacterLeavesABlank();
    void copiesTheTextUnderTheSelection_data();
    void copiesTheTextUnderTheSelection();
    void doubleClickSelectsTheWordUnderThePointer_data();
    void doubleClickSelectsTheWordUnderThePointer();
    void findMarksTheColumnsOfTheMatch();
    void drawsNothingOverTheRightHalf();
    void fillsBothCellsBehindTheCharacter();
};

void TerminalWideCharacterTest::lineKeepsItsText_data() {
    QTest::addColumn<QString>("text");
    QTest::addColumn<int>("cells");
    QTest::newRow("chinese") << QStringLiteral("你好") << 4;
    QTest::newRow("japanese and ascii") << QStringLiteral("a日本語 ok") << 10;
    QTest::newRow("korean") << QStringLiteral("한글") << 4;
    QTest::newRow("emoji") << QStringLiteral("x😀🚀y") << 6;
    QTest::newRow("ascii") << QStringLiteral("plain text") << 10;
    QTest::newRow("vietnamese") << QStringLiteral("tiếng Việt") << 10;
    QTest::newRow("vietnamese, combining marks")
        << QStringLiteral("tiếng Việt").normalized(QString::NormalizationForm_D) << 10;
}

void TerminalWideCharacterTest::lineKeepsItsText() {
    QFETCH(QString, text);
    QFETCH(int, cells);
    TerminalSession session;
    session.feedOutput(text.toUtf8());
    // The premise: the parser gave the text this many columns.
    QCOMPARE(session.cursorPosition().col, cells);
    QCOMPARE(session.lineText(0), text);
}

void TerminalWideCharacterTest::scrollbackKeepsItsText() {
    TerminalSession session;
    session.resizeTerminal(2, 20);
    session.feedOutput(QStringLiteral("你好 😀!\r\n\r\n\r\n").toUtf8());
    QVERIFY(session.historyLineCount() > 0);
    QCOMPARE(session.lineText(0), QStringLiteral("你好 😀!"));
}

void TerminalWideCharacterTest::textKnowsItsColumns() {
    TerminalSession session;
    session.feedOutput(QStringLiteral("a你😀e\u0301b").toUtf8());
    QVector<int> columns;
    QCOMPARE(session.textInColumns(0, 0, 6, &columns), QStringLiteral("a你😀e\u0301b"));
    // An emoji is two UTF-16 units and é here is two characters, each in the columns of one cell.
    QCOMPARE(columns, QVector<int>({0, 1, 3, 3, 5, 5, 6}));
    QCOMPARE(session.textInColumns(0, 4, 5, &columns), QStringLiteral("😀e\u0301"));
    QCOMPARE(columns, QVector<int>({3, 3, 5, 5}));
}

void TerminalWideCharacterTest::halfOverwrittenCharacterLeavesABlank_data() {
    QTest::addColumn<QByteArray>("change");
    QTest::addColumn<QString>("line");
    // libvterm keeps the right half marked when only the left one changes.
    QTest::newRow("printed over the left half") << QByteArray("\ra") << QStringLiteral("a 好");
    QTest::newRow("printed over the right half") << QByteArray("\x1b[1;2Hb") << QString();
    QTest::newRow("left half erased") << QByteArray("\x1b[1;1H\x1b[1K") << QStringLiteral("  好");
}

void TerminalWideCharacterTest::halfOverwrittenCharacterLeavesABlank() {
    QFETCH(QByteArray, change);
    QFETCH(QString, line);
    TerminalSession session;
    session.feedOutput(QStringLiteral("你好").toUtf8());
    session.feedOutput(change);
    // Printing over the right half leaves the left cell's character in place.
    QCOMPARE(session.lineText(0), line.isEmpty() ? QStringLiteral("你b好") : line);
}

void TerminalWideCharacterTest::copiesTheTextUnderTheSelection_data() {
    QTest::addColumn<int>("from");
    QTest::addColumn<int>("to");
    QTest::addColumn<QString>("copied");
    // a你好 😀z takes columns a0 你1-2 好3-4 space5 😀6-7 z8.
    QTest::newRow("whole line") << 0 << 8 << QStringLiteral("a你好 😀z");
    QTest::newRow("wide characters") << 1 << 4 << QStringLiteral("你好");
    QTest::newRow("ends on a left half") << 1 << 3 << QStringLiteral("你好");
    QTest::newRow("starts on a right half") << 2 << 4 << QStringLiteral("你好");
    QTest::newRow("dragged backwards") << 4 << 1 << QStringLiteral("你好");
    QTest::newRow("one right half") << 7 << 7 << QStringLiteral("😀");
    QTest::newRow("after wide characters") << 8 << 8 << QStringLiteral("z");
}

void TerminalWideCharacterTest::copiesTheTextUnderTheSelection() {
    QFETCH(int, from);
    QFETCH(int, to);
    QFETCH(QString, copied);
    TerminalSession session;
    TerminalView terminal(session);
    terminal.resize(640, 240);
    terminal.show();
    session.feedOutput(QStringLiteral("a你好 😀z").toUtf8());

    drag(terminal, 0, from, to);
    QCOMPARE(terminal.selectedText(), copied);
    terminal.copySelection();
    QCOMPARE(QApplication::clipboard()->text(), copied);
}

void TerminalWideCharacterTest::doubleClickSelectsTheWordUnderThePointer_data() {
    QTest::addColumn<QString>("text");
    QTest::addColumn<int>("column");
    QTest::addColumn<QString>("word");
    QTest::newRow("after wide characters")
        << QStringLiteral("你好 world end") << 6 << QStringLiteral("world");
    QTest::newRow("after emoji") << QStringLiteral("😀 world end") << 4 << QStringLiteral("world");
    QTest::newRow("on a right half") << QStringLiteral("a 你好 end") << 3 << QStringLiteral("你好");
    QTest::newRow("spelled with combining marks")
        << QStringLiteral("a tiếng end").normalized(QString::NormalizationForm_D) << 4
        << QStringLiteral("tiếng").normalized(QString::NormalizationForm_D);
    QTest::newRow("after combining marks")
        << QStringLiteral("tiếng Việt end").normalized(QString::NormalizationForm_D) << 12
        << QStringLiteral("end");
}

void TerminalWideCharacterTest::doubleClickSelectsTheWordUnderThePointer() {
    QFETCH(QString, text);
    QFETCH(int, column);
    QFETCH(QString, word);
    TerminalSession session;
    TerminalView terminal(session);
    terminal.resize(640, 240);
    terminal.show();
    session.feedOutput(text.toUtf8());

    QTest::mouseDClick(terminal.viewport(), Qt::LeftButton, Qt::NoModifier,
                       cellRect(terminal, 0, column).center());
    QCOMPARE(terminal.selectedText(), word);
}

void TerminalWideCharacterTest::findMarksTheColumnsOfTheMatch() {
    TerminalSession session;
    TerminalView terminal(session);
    terminal.resize(640, 240);
    terminal.show();
    // Below the search bar. x你好y takes columns x0 你1-2 好3-4 y5; the second 你 好 has a space.
    constexpr int row = 5;
    session.feedOutput(QStringLiteral("\x1b[6;1Hx你好y 你 好").toUtf8());

    terminal.openSearch();
    auto* searchEdit = terminal.findChild<QLineEdit*>(QStringLiteral("terminalSearchEdit"));
    auto* status = terminal.findChild<QLabel*>(QStringLiteral("terminalSearchStatus"));
    QVERIFY(searchEdit != nullptr);
    QVERIFY(status != nullptr);
    const QImage before = drawn(terminal);
    searchEdit->setText(QStringLiteral("你好"));
    QTRY_COMPARE_WITH_TIMEOUT(status->text(), QStringLiteral("1 / 1"), 500);

    const QImage after = drawn(terminal);
    for (int column = 0; column < 12; ++column) {
        const bool marked =
            drawnCell(terminal, before, row, column) != drawnCell(terminal, after, row, column);
        QVERIFY2(marked == (column >= 1 && column <= 4),
                 qPrintable(QStringLiteral("column %1").arg(column)));
    }
}

void TerminalWideCharacterTest::drawsNothingOverTheRightHalf() {
    // A space printed over the right cell leaves the character itself alone in the left one, so
    // that drawing is what the whole character has to look like.
    const auto draw = [](const char* rest) {
        TerminalSession session;
        TerminalView terminal(session);
        terminal.resize(640, 240);
        terminal.show();
        session.feedOutput(QByteArray("\x1b[?25l") + QStringLiteral("国").toUtf8() + rest);
        return drawnCell(terminal, drawn(terminal), 0, 0, 2);
    };
    const QImage whole = draw("");
    QVERIFY(!isOneColour(whole));
    QCOMPARE(whole, draw("\x1b[1;2H "));
}

void TerminalWideCharacterTest::fillsBothCellsBehindTheCharacter() {
    TerminalSession session;
    TerminalView terminal(session);
    terminal.resize(640, 240);
    terminal.show();
    session.feedOutput(QStringLiteral("\x1b[?25l\x1b[41m国\x1b[0m z").toUtf8());

    const QImage image = drawn(terminal);
    const QRgb left = drawnCell(terminal, image, 0, 0).pixel(0, 0);
    const QImage right = drawnCell(terminal, image, 0, 1);
    const QImage clear = drawnCell(terminal, image, 0, 2);
    QVERIFY(isOneColour(clear));
    QVERIFY(left != clear.pixel(0, 0));
    QCOMPARE(right.pixel(right.width() - 1, 0), left);
    if (QFontMetrics(terminal.font()).horizontalAdvance(QStringLiteral("国")) >=
        cellWidth(terminal) * 3 / 2) {
        // The fill must not cover the half of the character drawn there.
        QVERIFY(!isOneColour(right));
    }
}

} // namespace faifocode

QTEST_MAIN(faifocode::TerminalWideCharacterTest)

#include "TerminalWideCharacterTest.moc"
