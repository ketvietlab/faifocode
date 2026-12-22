#include "terminal/TerminalHistory.h"

#include <QRandomGenerator>
#include <QSet>
#include <QtTest>

using namespace faifocode::daemon::terminal;

namespace {

QByteArray prologueAfter(const QByteArray& output) {
    StreamState state;
    for (const char byte : output)
        state.consume(byte);
    return state.prologue();
}

} // namespace

// The daemon's copy of a terminal's newest output: offsets, where it may be cut, and the modes
// a client that starts at the cut has to know.
class TerminalHistoryTest final : public QObject {
    Q_OBJECT

  private slots:
    void keepsTheNewestBytesUnderTheirOffsets() {
        TerminalHistory history(1'000, {24, 80});
        QByteArray all;
        QRandomGenerator random(7);
        for (int round = 0; round < 400; ++round) {
            const QByteArray piece(random.bounded(1, 300), static_cast<char>('a' + round % 26));
            all += piece;
            history.append(piece);
            QCOMPARE(history.end(), qint64(all.size()));
            QCOMPARE(history.end() - history.start(), qint64(qMin(all.size(), 1'000)));
            QCOMPARE(history.read(history.start(), 5'000, nullptr), all.right(1'000));
        }
        QVERIFY(history.read(history.start() - 1, 10, nullptr).isEmpty());
        QVERIFY(history.read(history.end(), 10, nullptr).isEmpty());
        // One piece larger than the whole history.
        history.append(QByteArray(5'000, 'z'));
        QCOMPARE(history.end(), qint64(all.size() + 5'000));
        QCOMPARE(history.read(history.start(), 5'000, nullptr), QByteArray(1'000, 'z'));
    }

    void cutsOnlyBetweenCharactersAndSequences() {
        const QList<QByteArray> tokens{"a",
                                       "\xc3\xa9",
                                       "\xe1\xba\xbf",
                                       "\xf0\x9f\x98\x80",
                                       "\x1b[1;38;2;10;20;30m",
                                       "\x1b[?25l",
                                       "\x1b(B",
                                       "\x1b]0;a title\x07",
                                       "\x1b]8;;https://example.invalid/\x1b\\",
                                       "\x1bP$q\"p\x1b\\",
                                       "\n",
                                       "\x1bM"};
        QRandomGenerator random(11);
        TerminalHistory history(200, {24, 80});
        QSet<qint64> boundaries{0};
        QByteArray all;
        QByteArray waiting;
        for (int round = 0; round < 5'000; ++round) {
            const QByteArray& token = tokens.at(random.bounded(tokens.size()));
            all += token;
            waiting += token;
            boundaries.insert(all.size());
            // Written in pieces that ignore the boundaries, as a program's writes do.
            const qsizetype size = random.bounded(1, 40);
            if (waiting.size() < size)
                continue;
            history.append(waiting.first(size));
            waiting.remove(0, size);
            QVERIFY(history.end() - history.start() <= 200);
            QCOMPARE(history.end() - history.start(), qMin<qint64>(history.end(), 200));
            QVERIFY(history.replayStart() >= history.start());
            QVERIFY2(history.canReplay() ? boundaries.contains(history.replayStart())
                                         : history.replayStart() == history.end(),
                     qPrintable(QString::number(history.replayStart())));
            QCOMPARE(history.read(history.start(), 200, nullptr),
                     all.mid(history.start(), history.end() - history.start()));
        }
    }

    void keepsASequenceLongerThanItselfButReplaysNoneOfIt() {
        TerminalHistory history(100, {24, 80});
        history.append("\x1b]52;c;" + QByteArray(500, 'A'));
        // A client that follows the output can still read on.
        QCOMPARE(history.start(), history.end() - 100);
        QCOMPARE(history.read(history.start(), 100, nullptr), QByteArray(100, 'A'));
        QVERIFY(!history.canReplay());
        QCOMPARE(history.replayStart(), history.end());
        history.append(QByteArray(50, 'A') + "\x07prompt$ ");
        QCOMPARE(history.start(), history.end() - 100);
        QVERIFY(history.canReplay());
        QCOMPARE(history.read(history.replayStart(), 100, nullptr), QByteArray("prompt$ "));
    }

    void restoresTheModesInForce_data() {
        QTest::addColumn<QByteArray>("output");
        QTest::addColumn<QByteArray>("prologue");
        QTest::newRow("defaults") << QByteArray("plain \x1b[31mred\x1b[?25l\x1b[?25h")
                                  << QByteArray();
        QTest::newRow("full screen program")
            << QByteArray("\x1b[?1049h\x1b[?1h\x1b=\x1b[?25l\x1b[?1002;1006h\x1b[?2004h")
            << QByteArray("\x1b[?1049h\x1b[?1h\x1b[?25l\x1b[?1006h\x1b[?2004h\x1b[?1002h\x1b=");
        QTest::newRow("it left again")
            << QByteArray("\x1b[?1049h\x1b[?1h\x1b=\x1b[?1000h\x1b[?1000l\x1b>\x1b[?1l\x1b[?1049l")
            << QByteArray();
        QTest::newRow("last mouse mode")
            << QByteArray("\x1b[?1000h\x1b[?1003h") << QByteArray("\x1b[?1003h");
        QTest::newRow("full reset") << QByteArray("\x1b[?1049h\x1b[?7l\x1b[?1004h\x1b"
                                                  "c")
                                    << QByteArray();
        QTest::newRow("soft reset")
            << QByteArray("\x1b[?1049h\x1b[?1h\x1b[?2004h\x1b[?1000h\x1b[5 q\x1b[!p")
            << QByteArray("\x1b[?1049h");
        QTest::newRow("control inside") << QByteArray("\x1b[?20\r04h") << QByteArray("\x1b[?2004h");
        QTest::newRow("cancelled") << QByteArray("\x1b[?2004\x18h") << QByteArray();
        QTest::newRow("text in a title")
            << QByteArray("\x1b]0;[?2004h\x07") << QByteArray("\x1b]2;[?2004h\x1b\\");
        QTest::newRow("last title and directory")
            << QByteArray("\x1b]7;file://host/a\x07\x1b]0;one\x07\x1b]2;two; \xc3\xa9\x1b\\"
                          "\x1b]7;file://host/b%20c\x1b\\\x1b]1;icon\x07\x1b"
                          "c")
            << QByteArray("\x1b]2;two; \xc3\xa9\x1b\\\x1b]7;file://host/b%20c\x1b\\");
        QTest::newRow("title cleared") << QByteArray("\x1b]2;one\x07\x1b]2;\x07") << QByteArray();
        QTest::newRow("title too long")
            << QByteArray("\x1b]2;" + QByteArray(5'000, 'a') + "\x07") << QByteArray();
        QTest::newRow("title cut short")
            << QByteArray("\x1b]2;one\x07\x1b]2;two\x18\x1b]2;three\x1b[m")
            << QByteArray("\x1b]2;one\x1b\\");
        QTest::newRow("cursor style")
            << QByteArray("\x1b[2 q\x1b[5 q\x1b[9 q") << QByteArray("\x1b[5 q");
        QTest::newRow("the terminal's own cursor") << QByteArray("\x1b[5 q\x1b[ q") << QByteArray();
        QTest::newRow("not private") << QByteArray("\x1b[4h\x1b[>1h") << QByteArray();
    }
    void restoresTheModesInForce() {
        QFETCH(QByteArray, output);
        QFETCH(QByteArray, prologue);
        QCOMPARE(prologueAfter(output), prologue);
        // What the prologue sets is what is in force.
        QCOMPARE(prologueAfter(prologue), prologue);
    }

    void prologueIsThatOfTheCutNotOfTheEnd() {
        TerminalHistory history(100, {24, 80});
        history.append("\x1b[?1049h" + QByteArray(100, 'x') + "\x1b[?1049l");
        QCOMPARE(history.prologue(), QByteArray("\x1b[?1049h"));
        QVERIFY(!history.alternateScreen());
    }

    void readsOneGridAtATime() {
        TerminalHistory history(100, {24, 80});
        history.append("first");
        history.setGrid({30, 90});
        history.setGrid({40, 100}); // Nothing was written for 30 x 90.
        history.append("second");
        Grid grid;
        QCOMPARE(history.read(0, 100, &grid), QByteArray("first"));
        QCOMPARE(grid, (Grid{24, 80}));
        QCOMPARE(history.read(5, 100, &grid), QByteArray("second"));
        QCOMPARE(grid, (Grid{40, 100}));
        history.append(QByteArray(100, 'x'));
        QCOMPARE(history.read(history.start(), 100, &grid).size(), 100);
        QCOMPARE(grid, (Grid{40, 100}));
    }

    void keepsALimitedNumberOfGrids() {
        TerminalHistory history(64 * 1024, {24, 80});
        QByteArray all(1'000, 'a');
        history.append(all);
        for (int round = 0; round < 20'000; ++round) {
            history.setGrid({30 + round % 2, 100});
            const QByteArray byte(1, static_cast<char>('b' + round % 20));
            history.append(byte);
            all += byte;
        }
        history.setGrid({50, 120});
        history.append("now");
        all += "now";
        // Every byte is still there, in few pieces.
        QByteArray read;
        QList<Grid> grids;
        while (read.size() < all.size()) {
            Grid grid;
            const QByteArray piece = history.read(read.size(), all.size(), &grid);
            QVERIFY(!piece.isEmpty());
            read += piece;
            grids.append(grid);
        }
        QCOMPARE(read, all);
        QVERIFY2(grids.size() <= 256, qPrintable(QString::number(grids.size())));
        // The long output before the changes and the newest output keep the size they had.
        Grid grid;
        QCOMPARE(history.read(0, 1'000, &grid).size(), 1'000);
        QCOMPARE(grid, (Grid{24, 80}));
        QCOMPARE(history.read(all.size() - 3, 100, &grid), QByteArray("now"));
        QCOMPARE(grid, (Grid{50, 120}));
    }
};

QTEST_GUILESS_MAIN(TerminalHistoryTest)
#include "TerminalHistoryTest.moc"
