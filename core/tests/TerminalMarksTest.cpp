#include "terminal/TerminalSession.h"

#include <QSignalSpy>
#include <QSysInfo>
#include <QTest>

using namespace faifocode;

namespace {

QByteArray osc(const QByteArray& text) { return "\x1b]" + text + "\x07"; }

// What a marked shell prints for a prompt, a command and its output.
QByteArray prompt() { return osc("133;A") + "$ " + osc("133;B"); }
QByteArray run(const QByteArray& typed, const QByteArray& output,
               const QByteArray& exitCode = "0") {
    return prompt() + typed + "\r\n" + osc("133;C;cmdline_url=" + typed.toPercentEncoding()) +
           output + osc("133;D;" + exitCode);
}

QByteArray lines(const int count, const QByteArray& text = "line") {
    QByteArray output;
    for (int index = 0; index < count; ++index)
        output += text + ' ' + QByteArray::number(index) + "\r\n";
    return output;
}

// Each command sits where its records say: the prompt row shows the command, and the rows of
// output start and end with the right text.
void verifyRows(const TerminalSession& session, const TerminalCommand& command,
                const QString& first, const QString& last) {
    QVERIFY(command.promptRow >= 0);
    QVERIFY2(session.lineText(command.promptRow).startsWith(QStringLiteral("$ ")),
             qPrintable(session.lineText(command.promptRow)));
    QVERIFY(command.outputRow > command.promptRow);
    QVERIFY(command.outputEndRow > command.outputRow);
    QVERIFY2(session.lineText(command.outputRow).startsWith(first),
             qPrintable(session.lineText(command.outputRow)));
    QCOMPARE(session.lineText(command.outputEndRow - 1), last);
}

} // namespace

class TerminalMarksTest final : public QObject {
    Q_OBJECT

  private slots:
    void recordsCommands();
    void readsTheCommandFromTheScreen();
    void countsRepeatedMarksOnce();
    void toleratesMissingMarks();
    void followsTrimmedScrollback();
    void followsALowerScrollbackLimit();
    void followsClearedScrollback();
    void followsClearedScreen();
    void followsResize_data();
    void followsResize();
    void growsOverNarrowScrollback();
    void resizesUnderAWrappedTopRow();
    void keepsTheCursorUnderAFullLine_data();
    void keepsTheCursorUnderAFullLine();
    void keepsLinesFromTheScrollbackApart();
    void ignoresTheAlternateScreen();
    void followsResizeBehindTheAlternateScreen();
    void keepsAnchorsOfOthers();
    void readsTheDirectory_data();
    void readsTheDirectory();
    void onlyAnnotates_data();
    void onlyAnnotates();
    void boundsMemory();
    void forgetsOnReset();
    void leavesUnmarkedOutputAlone();
    void joinsCharactersCutByARead();
};

void TerminalMarksTest::recordsCommands() {
    TerminalSession session;
    QSignalSpy changed(&session, &TerminalSession::commandsChanged);
    QSignalSpy finished(&session, &TerminalSession::commandFinished);

    session.feedOutput(prompt() + "make all\r\n" + osc("133;C;cmdline_url=make%20all") + "one\r\n");
    QCOMPARE(changed.size(), 1);
    QCOMPARE(finished.size(), 0);
    QCOMPARE(session.commands().size(), 1);
    TerminalCommand command = session.commands().constFirst();
    QVERIFY(command.isRunning());
    QCOMPARE(command.promptRow, 0);
    QCOMPARE(command.outputRow, 1);
    QCOMPARE(command.outputEndRow, 2);
    QVERIFY(command.startedAt.isValid());

    session.feedOutput("two\r\n" + osc("133;D;2"));
    QCOMPARE(finished.size(), 1);
    command = finished.constFirst().constFirst().value<TerminalCommand>();
    QCOMPARE(command.command, QStringLiteral("make all"));
    QVERIFY(command.commandIsExact);
    QVERIFY(!command.isRunning());
    QCOMPARE(command.exitCode, std::optional(2));
    QVERIFY(command.finishedAt >= command.startedAt);
    QCOMPARE(command.outputRow, 1);
    QCOMPARE(command.outputEndRow, 3);

    // The last line of output without a line break counts, and a command may print nothing.
    session.feedOutput(run("printf x", "x") + "\r\n" + run("true", ""));
    QCOMPARE(session.commands().size(), 3);
    QCOMPARE(session.commands().at(1).outputEndRow - session.commands().at(1).outputRow, 1);
    QCOMPARE(session.commands().at(2).outputEndRow, session.commands().at(2).outputRow);
    QVERIFY(session.commands().at(1).id < session.commands().at(2).id);

    // A prompt right after such a line shares its row.
    session.feedOutput(run("printf y", "y") + run("ls", "file\r\n"));
    const TerminalCommand shared = session.commands().at(3);
    QCOMPARE(session.lineText(shared.outputEndRow - 1), QStringLiteral("y$ ls"));
    QCOMPARE(session.commands().at(4).promptRow, shared.outputRow);
}

void TerminalMarksTest::readsTheCommandFromTheScreen() {
    TerminalSession session;
    session.resizeTerminal(10, 20);
    session.feedOutput(prompt() + "echo a long command that wraps\r\n" + osc("133;C") +
                       osc("133;D;0") + prompt() + "echo 'one\r\ntwo'\r\n" + osc("133;C") +
                       osc("133;D;0"));
    QCOMPARE(session.commands().at(0).command, QStringLiteral("echo a long command that wraps"));
    QVERIFY(!session.commands().at(0).commandIsExact);
    QCOMPARE(session.commands().at(1).command, QStringLiteral("echo 'one\ntwo'"));

    // A double-width character takes two cells and is read once; nothing typed stays empty.
    session.feedOutput(prompt() + "echo \xe6\xbc\xa2\xe5\xad\x97 ok\r\n" + osc("133;C") +
                       osc("133;D;0") + prompt() + "\r\n" + osc("133;C") + osc("133;D;0"));
    QCOMPARE(session.commands().at(2).command, QStringLiteral("echo \u6f22\u5b57 ok"));
    QCOMPARE(session.commands().at(3).command, QString());
}

void TerminalMarksTest::countsRepeatedMarksOnce() {
    // The user's own integration and ours in one shell: every mark twice.
    TerminalSession session;
    for (int index = 0; index < 3; ++index)
        session.feedOutput(osc("133;D;1") + osc("133;A") + osc("133;D;0") + osc("133;A") + "$ " +
                           osc("133;B") + osc("133;B") + "ls\r\n" + osc("133;C") +
                           osc("133;C;cmdline_url=ls") + "file\r\n");
    session.feedOutput(osc("133;D;1") + osc("133;D;0"));
    QCOMPARE(session.commands().size(), 3);
    for (const TerminalCommand& command : session.commands()) {
        QCOMPARE(command.command, QStringLiteral("ls"));
        QVERIFY(command.commandIsExact);
        QCOMPARE(command.exitCode, std::optional(1));
        verifyRows(session, command, QStringLiteral("file"), QStringLiteral("file"));
    }
}

void TerminalMarksTest::toleratesMissingMarks() {
    TerminalSession session;
    // Return at an empty prompt, and Ctrl+C at one, record nothing.
    session.feedOutput(prompt() + "\r\n" + osc("133;D;0") + prompt() + "^C\r\n" + osc("133;D;130"));
    QCOMPARE(session.commands().size(), 0);
    // A command whose end was not marked ends at the next prompt.
    session.feedOutput(prompt() + "ssh host\r\n" + osc("133;C") + "hello\r\n" + prompt());
    QCOMPARE(session.commands().size(), 1);
    QVERIFY(!session.commands().constFirst().isRunning());
    QVERIFY(!session.commands().constFirst().exitCode);
    // Marks of output alone.
    session.feedOutput(osc("133;D;0") + osc("133;C") + "x\r\n" + osc("133;D"));
    QCOMPARE(session.commands().size(), 2);
    QVERIFY(!session.commands().constLast().exitCode);
}

void TerminalMarksTest::followsTrimmedScrollback() {
    TerminalSession session;
    session.feedOutput(run("first", lines(3000, "first")));
    session.feedOutput(run("second", lines(3000, "second")));
    session.feedOutput(run("third", lines(10, "third")));
    const QVector<TerminalCommand> commands = session.commands();
    QCOMPARE(commands.size(), 3);
    // The start of the first one is gone.
    QCOMPARE(commands.at(0).promptRow, -1);
    QCOMPARE(commands.at(0).outputRow, 0);
    QCOMPARE(session.lineText(commands.at(0).outputEndRow - 1), QStringLiteral("first 2999"));
    verifyRows(session, commands.at(1), QStringLiteral("second 0"), QStringLiteral("second 2999"));
    verifyRows(session, commands.at(2), QStringLiteral("third 0"), QStringLiteral("third 9"));

    QSignalSpy changed(&session, &TerminalSession::commandsChanged);
    session.feedOutput(prompt() + lines(6000));
    QCOMPARE(session.commands().size(), 0);
    QVERIFY(!changed.isEmpty());
}

void TerminalMarksTest::followsALowerScrollbackLimit() {
    TerminalSession session;
    session.feedOutput(run("first", lines(100, "first")));
    session.feedOutput(run("second", lines(100, "second")));
    session.feedOutput(prompt());
    const int row = session.commands().at(1).outputEndRow - 1;
    const qint64 line = session.lineAt(row);
    const qint64 oldest = session.lineAt(0);
    QSignalSpy changed(&session, &TerminalSession::commandsChanged);
    QSignalSpy moved(&session, &TerminalSession::linesMoved);

    // A profile with less scrollback, applied while the terminal runs.
    // The end of the first command's output is still there, so its record stays.
    session.setScrollbackLimit(90);
    QCOMPARE(session.historyLineCount(), 90);
    QCOMPARE(session.rowOfLine(oldest), -1);
    QCOMPARE(changed.size(), 0);
    QCOMPARE(session.commands().size(), 2);
    QCOMPARE(session.commands().constFirst().promptRow, -1);

    session.setScrollbackLimit(60);
    QCOMPARE(session.historyLineCount(), 60);
    QCOMPARE(session.lineText(session.rowOfLine(line)), QStringLiteral("second 99"));
    QCOMPARE(moved.size(), 0); // Ids stay, as when output trims.
    QCOMPARE(changed.size(), 1);
    QCOMPARE(session.commands().size(), 1);
    const TerminalCommand second = session.commands().constFirst();
    QCOMPARE(second.command, QStringLiteral("second"));
    QCOMPARE(session.lineText(second.outputEndRow - 1), QStringLiteral("second 99"));

    // No scrollback at all: only the screen is left, and new output keeps the count.
    session.setScrollbackLimit(0);
    session.feedOutput("\r\n" + run("third", lines(5, "third")));
    QCOMPARE(session.historyLineCount(), 0);
    QCOMPARE(session.lineText(session.rowOfLine(line)), QStringLiteral("second 99"));
    verifyRows(session, session.commands().constLast(), QStringLiteral("third 0"),
               QStringLiteral("third 4"));
}

void TerminalMarksTest::followsClearedScrollback() {
    TerminalSession session;
    session.feedOutput(run("first", lines(40, "first")) + run("second", lines(5, "second")));
    session.clearScrollback();
    QCOMPARE(session.historyLineCount(), 0);
    QVector<TerminalCommand> commands = session.commands();
    QCOMPARE(commands.size(), 2);
    QCOMPARE(commands.at(0).promptRow, -1);
    QCOMPARE(commands.at(0).outputRow, 0);
    QCOMPARE(session.lineText(commands.at(0).outputEndRow - 1), QStringLiteral("first 39"));
    verifyRows(session, commands.at(1), QStringLiteral("second 0"), QStringLiteral("second 4"));

    // A program clears it with ED 3.
    session.feedOutput(run("third", lines(40, "third")) + "\x1b[3J");
    commands = session.commands();
    QCOMPARE(commands.size(), 1);
    QCOMPARE(commands.constFirst().outputRow, 0);
    QCOMPARE(session.lineText(commands.constFirst().outputEndRow - 1), QStringLiteral("third 39"));
}

void TerminalMarksTest::followsClearedScreen() {
    for (const QByteArray& clear : {QByteArray("\x1b[H\x1b[2J"), QByteArray("\x1b[H\x1b[J"),
                                    QByteArray("\x1b[H\x1b[2J\x1b[3J")}) {
        TerminalSession session;
        session.feedOutput(run("old", lines(3, "old")));
        // clear && make: the old command is gone while the new one still runs.
        session.feedOutput(prompt() + "clear; make\r\n" + osc("133;C") + clear + lines(2, "new"));
        QCOMPARE(session.commands().size(), 1);
        TerminalCommand command = session.commands().constFirst();
        QVERIFY(command.isRunning());
        QCOMPARE(command.promptRow, -1);
        QCOMPARE(session.lineText(command.outputRow), QStringLiteral("new 0"));
        session.feedOutput(osc("133;D;0") + run("next", lines(2, "next")));
        QCOMPARE(session.commands().size(), 2);
        command = session.commands().constFirst();
        QCOMPARE(session.lineText(command.outputEndRow - 1), QStringLiteral("new 1"));
        verifyRows(session, session.commands().constLast(), QStringLiteral("next 0"),
                   QStringLiteral("next 1"));
        // Ctrl+L at the prompt.
        session.feedOutput(prompt() + clear + prompt());
        QCOMPARE(session.commands().size(), 0);
        session.feedOutput("ls\r\n" + osc("133;C") + "file\r\n" + osc("133;D;0"));
        verifyRows(session, session.commands().constFirst(), QStringLiteral("file"),
                   QStringLiteral("file"));
    }
}

void TerminalMarksTest::followsResize_data() {
    QTest::addColumn<int>("commands");
    QTest::newRow("few lines") << 2;
    QTest::newRow("a full screen") << 5;
    QTest::newRow("with scrollback") << 30;
}

void TerminalMarksTest::followsResize() {
    QFETCH(int, commands);
    TerminalSession session;
    const QByteArray wide = QByteArray(100, 'w') + " end";
    for (int index = 0; index < commands; ++index) {
        const QByteArray number = QByteArray::number(index);
        session.feedOutput(run("run " + number,
                               "start " + number + "\r\n" + wide + "\r\nstop " + number + "\r\n"));
    }
    session.feedOutput(prompt());
    for (const QSize size : {QSize(40, 24), QSize(30, 10), QSize(120, 10), QSize(120, 50),
                             QSize(17, 6), QSize(80, 24), QSize(200, 60), QSize(80, 24)}) {
        session.resizeTerminal(size.height(), size.width());
        const QVector<TerminalCommand> records = session.commands();
        QCOMPARE(records.size(), commands);
        for (int index = 0; index < commands; ++index) {
            const TerminalCommand& command = records.at(index);
            QCOMPARE(session.lineText(command.promptRow), QStringLiteral("$ run %1").arg(index));
            verifyRows(session, command, QStringLiteral("start %1").arg(index),
                       QStringLiteral("stop %1").arg(index));
        }
    }
    session.feedOutput("last\r\n" + osc("133;C") + "out\r\n" + osc("133;D;0"));
    verifyRows(session, session.commands().constLast(), QStringLiteral("out"),
               QStringLiteral("out"));
}

// Taking narrow lines back from the scrollback into a wider screen used to loop forever.
void TerminalMarksTest::growsOverNarrowScrollback() {
    TerminalSession session;
    session.resizeTerminal(10, 20);
    session.feedOutput(lines(6000) + "end");
    QCOMPARE(session.historyLineCount(), 5000);
    const auto verifyLines = [&session] {
        const int last = session.historyLineCount() + session.cursorPosition().row;
        QCOMPARE(session.lineText(last), QStringLiteral("end"));
        for (int row = 0; row < last; ++row)
            QCOMPARE(session.lineText(row), QStringLiteral("line %1").arg(6000 - last + row));
    };
    verifyLines();
    session.resizeTerminal(10, 100);
    verifyLines();
    session.resizeTerminal(60, 100);
    QVERIFY(session.historyLineCount() < 5000); // Lines did come back.
    verifyLines();
    session.resizeTerminal(80, 200); // Both at once
    verifyLines();
}

void TerminalMarksTest::resizesUnderAWrappedTopRow() {
    // The top row continues a line whose start scrolled away; libvterm read above its buffer.
    TerminalSession session;
    session.resizeTerminal(6, 10);
    session.feedOutput(QByteArray(45, 'x') + "\r\n" + run("a", "one\r\n"));
    session.feedOutput(prompt());
    QCOMPARE(session.lineText(session.historyLineCount()), QStringLiteral("xxxxxxxxxx"));
    for (const int columns : {7, 25, 10}) {
        session.resizeTerminal(6, columns);
        verifyRows(session, session.commands().constFirst(), QStringLiteral("one"),
                   QStringLiteral("one"));
    }
}

void TerminalMarksTest::keepsTheCursorUnderAFullLine_data() {
    QTest::addColumn<int>("length");
    QTest::addColumn<int>("rows");
    QTest::addColumn<int>("columns");
    for (const int length : {10, 20}) {
        QTest::addRow("%d taller", length) << length << 7 << 10;
        QTest::addRow("%d wider", length) << length << 6 << 25;
        QTest::addRow("%d narrower", length) << length << 6 << 7;
        QTest::addRow("%d half as wide", length) << length << 6 << 5;
    }
}

// A line that ends in the last column used to take the cursor from the row below it on a resize,
// and what was printed next continued that line.
void TerminalMarksTest::keepsTheCursorUnderAFullLine() {
    QFETCH(int, length);
    QFETCH(int, rows);
    QFETCH(int, columns);
    TerminalSession session;
    session.resizeTerminal(6, 10);
    session.feedOutput(QByteArray(length, 'x') + "\r\n$ ");
    session.resizeTerminal(rows, columns);
    QCOMPARE(session.cursorPosition().col, 2);
    session.feedOutput("ok");
    const int row = session.historyLineCount() + session.cursorPosition().row;
    QCOMPARE(session.lineText(row), QStringLiteral("$ ok"));
    QString above;
    for (int each = 0; each < row; ++each)
        above += session.lineText(each);
    QCOMPARE(above, QString(length, QLatin1Char('x')));
}

// A resize that cannot fit the line under the cursor fills the top from the scrollback. A line it
// took back used to be flagged as the rest of the one above, and widening then joined the two.
void TerminalMarksTest::keepsLinesFromTheScrollbackApart() {
    TerminalSession session;
    session.resizeTerminal(6, 40);
    session.feedOutput("first\r\nsecond\r\n" + lines(5) + "\x1b[H\x1b[J");
    QCOMPARE(session.historyLineCount(), 2);
    session.feedOutput(QByteArray(78, 'a') + "\r\n" + QByteArray(15, 'b') + "\x1b[H");
    session.resizeTerminal(5, 10);
    session.resizeTerminal(5, 40);
    QCOMPARE(session.lineText(0), QStringLiteral("first"));
    QCOMPARE(session.lineText(1), QStringLiteral("second"));
}

void TerminalMarksTest::ignoresTheAlternateScreen() {
    TerminalSession session;
    session.feedOutput(prompt() + "vim\r\n" + osc("133;C;cmdline_url=vim") + "\x1b[?1049h");
    session.feedOutput(run("inner", lines(50)) + osc("7;file:///inner") + "\x1b[H\x1b[2J");
    QCOMPARE(session.commands().size(), 1);
    QVERIFY(session.commands().constFirst().isRunning());
    QCOMPARE(session.commands().constFirst().promptRow, -1);
    QCOMPARE(session.lineAt(0), -1);
    session.feedOutput("\x1b[?1049l" + osc("133;D;0"));
    QCOMPARE(session.commands().size(), 1);
    QCOMPARE(session.commands().constFirst().command, QStringLiteral("vim"));
    QCOMPARE(session.commands().constFirst().promptRow, 0);
    QVERIFY(session.currentDirectory() != QStringLiteral("/inner"));
}

void TerminalMarksTest::followsResizeBehindTheAlternateScreen() {
    TerminalSession session;
    const QByteArray wide(100, 'w');
    for (int index = 0; index < 12; ++index)
        session.feedOutput(run("run", "start\r\n" + wide + "\r\nstop\r\n"));
    session.feedOutput(prompt() + "vim\r\n" + osc("133;C") + "\x1b[?1049h");
    session.resizeTerminal(12, 40);
    session.resizeTerminal(40, 130);
    session.feedOutput("\x1b[?1049l");
    const QVector<TerminalCommand> commands = session.commands();
    QCOMPARE(commands.size(), 13);
    for (int index = 0; index < 12; ++index)
        verifyRows(session, commands.at(index), QStringLiteral("start"), QStringLiteral("stop"));
    QCOMPARE(session.lineText(commands.constLast().promptRow), QStringLiteral("$ vim"));
}

void TerminalMarksTest::keepsAnchorsOfOthers() {
    TerminalSession session;
    session.feedOutput(lines(30) + "here\r\n" + lines(5));
    qint64 line = -1;
    for (int row = 0; row < session.contentLineCount(); ++row)
        if (session.lineText(row) == QStringLiteral("here"))
            line = session.lineAt(row);
    QVERIFY(line >= 0);
    connect(&session, &TerminalSession::linesMoved, &session,
            [&line](const TerminalLineMap& map) { line = map.map(line); });
    session.feedOutput(lines(100));
    QCOMPARE(session.lineText(session.rowOfLine(line)), QStringLiteral("here"));
    session.resizeTerminal(200, 30);
    session.resizeTerminal(10, 3);
    session.resizeTerminal(24, 80);
    QCOMPARE(session.lineText(session.rowOfLine(line)), QStringLiteral("here"));
    session.feedOutput(lines(6000));
    QCOMPARE(session.rowOfLine(line), -1);
}

void TerminalMarksTest::readsTheDirectory_data() {
    QTest::addColumn<QByteArray>("url");
    QTest::addColumn<QString>("directory");
    const QString before = QStringLiteral("/before");
    const QByteArray host = QSysInfo::machineHostName().toUtf8();
    QTest::newRow("no host") << QByteArray("file:///tmp/a") << QStringLiteral("/tmp/a");
    QTest::newRow("localhost") << QByteArray("file://localhost/tmp/a") << QStringLiteral("/tmp/a");
    QTest::newRow("this host") << "file://" + host + "/tmp/a" << QStringLiteral("/tmp/a");
    QTest::newRow("encoded") << QByteArray("file:///d%E1%BB%B1%20%C3%A1n%3B%25")
                             << QStringLiteral("/dự án;%");
    QTest::newRow("not encoded") << QByteArray("file:///dự án?#") << QStringLiteral("/dự án?#");
    QTest::newRow("another host") << QByteArray("file://elsewhere.example/tmp/a") << QString();
    QTest::newRow("no path") << QByteArray("file://") << before;
    QTest::newRow("another scheme") << QByteArray("https://localhost/a") << before;
    QTest::newRow("relative") << QByteArray("a/b") << before;
    QTest::newRow("control characters") << QByteArray("file:///a%0Ab") << before;
    QTest::newRow("NUL") << QByteArray("file:///a%00b") << before;
    QTest::newRow("not UTF-8") << QByteArray("file:///a%FF") << before;
    QTest::newRow("too long") << "file:///" + QByteArray(100000, 'a') << before;
}

void TerminalMarksTest::readsTheDirectory() {
    QFETCH(QByteArray, url);
    QFETCH(QString, directory);
    TerminalSession session;
    session.feedOutput(osc("7;file:///before"));
    QCOMPARE(session.currentDirectory(), QStringLiteral("/before"));
    QSignalSpy changed(&session, &TerminalSession::currentDirectoryChanged);
    session.feedOutput(osc("7;" + url));
    QCOMPARE(session.currentDirectory(), directory);
    QCOMPARE(changed.size(), directory == QStringLiteral("/before") ? 0 : 1);
    session.feedOutput(osc("7;" + url));
    QVERIFY(changed.size() <= 1);
}

void TerminalMarksTest::onlyAnnotates_data() {
    QTest::addColumn<QByteArray>("output");
    QTest::newRow("forged command")
        << prompt() + osc("133;C;cmdline_url=rm%20-rf%20~") + osc("133;D;0");
    QTest::newRow("control characters")
        << prompt() + osc("133;C;cmdline_url=ls%0D%1B%5B201~%00") + osc("133;D;0");
    QTest::newRow("not UTF-8") << prompt() + osc("133;C;cmdline_url=%FF%FE") + osc("133;D;0");
    QTest::newRow("bad exit code") << prompt() + osc("133;C") + osc("133;D;99999999999999999999");
    QTest::newRow("empty") << osc("133") + osc("133;") + osc("7") + osc("7;") + osc("133;;;;");
    QTest::newRow("unknown") << osc("133;Z") + osc("133;AB") + osc("133;A;k=s") + osc("133;L");
    QTest::newRow("too long") << prompt() + osc("133;C;cmdline_url=" + QByteArray(1000000, 'a')) +
                                     osc("133;D;0");
    QTest::newRow("never ends") << "\x1b]133;C;cmdline_url=" + QByteArray(1000000, 'a');
    QTest::newRow("cancelled") << QByteArray("\x1b]133;C;cmdline_url=a\x18") + osc("133;D;0");
    QTest::newRow("forged folder") << osc("7;file:///tmp/%24(reboot)");
}

void TerminalMarksTest::onlyAnnotates() {
    QFETCH(QByteArray, output);
    TerminalSession session;
    session.feedOutput("before\r\n");
    QSignalSpy input(&session, &TerminalSession::inputGenerated);
    // In one piece and byte by byte.
    session.feedOutput(output);
    if (output.size() < 1000)
        for (const char byte : output)
            session.feedOutput(QByteArray(1, byte));
    session.feedOutput("\x1b\\");
    QCOMPARE(input.size(), 0);
    QVERIFY(!session.isRunning());
    QCOMPARE(session.lineText(0), QStringLiteral("before"));
    for (const TerminalCommand& command : session.commands()) {
        QVERIFY(command.command.size() <= maximumTerminalCommandLength);
        for (const QChar character : command.command)
            QVERIFY(character.category() != QChar::Other_Control);
        if (command.command != QStringLiteral("rm -rf ~"))
            QVERIFY(!command.commandIsExact);
        QVERIFY(!command.exitCode || *command.exitCode == 0);
    }
}

void TerminalMarksTest::boundsMemory() {
    TerminalSession session;
    QSignalSpy finished(&session, &TerminalSession::commandFinished);
    // All on one line, so nothing scrolls away.
    QByteArray output;
    for (int index = 0; index < 5000; ++index)
        output += osc("133;C;cmdline_url=x") + osc("133;D;0");
    session.feedOutput(output);
    QCOMPARE(session.commands().size(), static_cast<int>(TerminalCommandLog::maximumRecords));
    QVERIFY(finished.size() <= static_cast<int>(TerminalCommandLog::maximumRecords));
}

void TerminalMarksTest::forgetsOnReset() {
    TerminalSession session;
    session.feedOutput(run("a", "one\r\n") + osc("7;file:///tmp") + prompt());
    const qint64 line = session.lineAt(0);
    session.reset();
    QCOMPARE(session.commands().size(), 0);
    QCOMPARE(session.rowOfLine(line), -1);
    QVERIFY(session.currentDirectory() != QStringLiteral("/tmp"));
    session.feedOutput(run("b", "two\r\n"));
    verifyRows(session, session.commands().constFirst(), QStringLiteral("two"),
               QStringLiteral("two"));
}

void TerminalMarksTest::leavesUnmarkedOutputAlone() {
    TerminalSession session;
    QSignalSpy changed(&session, &TerminalSession::commandsChanged);
    QSignalSpy directory(&session, &TerminalSession::currentDirectoryChanged);
    session.feedOutput(lines(6000) + "\x1b[H\x1b[2J" + lines(100) + osc("0;title") + osc("8;;x"));
    session.resizeTerminal(10, 40);
    QCOMPARE(session.commands().size(), 0);
    QCOMPARE(changed.size(), 0);
    QCOMPARE(directory.size(), 0);
}

// Reads end anywhere, also inside a character.
void TerminalMarksTest::joinsCharactersCutByARead() {
    const QByteArray text = "ch\xc3\xa0o Vi\xe1\xbb\x87t \xf0\x9f\x8c\xb1 100%";
    for (qsizetype cut = 1; cut < text.size(); ++cut) {
        TerminalSession session;
        session.feedOutput(text.first(cut));
        session.feedOutput(text.sliced(cut));
        QCOMPARE(session.lineText(0).left(9), QStringLiteral("chào Việt"));
        QVERIFY(session.lineText(0).endsWith(QStringLiteral(" 100%")));
    }
}

QTEST_GUILESS_MAIN(TerminalMarksTest)
#include "TerminalMarksTest.moc"
