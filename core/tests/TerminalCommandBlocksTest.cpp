#include "terminal/PasteGuard.h"
#include "terminal/TerminalCommandMenu.h"
#include "terminal/TerminalPanel.h"
#include "terminal/TerminalSession.h"
#include "terminal/TerminalView.h"

#include <QAbstractButton>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDir>
#include <QHelpEvent>
#include <QLabel>
#include <QMenu>
#include <QScrollBar>
#include <QSettings>
#include <QSignalSpy>
#include <QTimer>
#include <QToolTip>
#include <QUrl>
#include <QtTest>

#include <utility>

namespace faifocode {
namespace {

// What a shell with integration prints for a command, up to its output. An empty `command` is a
// shell that does not name it.
QByteArray started(const QByteArray& typed, const QByteArray& command) {
    return "\x1b]133;A\x07$ \x1b]133;B\x07" + typed + "\r\n\x1b]133;C" +
           (command.isEmpty() ? QByteArray() : ";cmdline_url=" + command.toPercentEncoding()) +
           '\x07';
}

QByteArray ended(const int exitCode) {
    return "\x1b]133;D;" + QByteArray::number(exitCode) + '\x07';
}

QByteArray block(const QByteArray& command, const QByteArray& output, const int exitCode = 0) {
    return started(command, command) + output + ended(exitCode);
}

const QByteArray prompt = "\x1b]133;A\x07$ \x1b]133;B\x07";

QByteArray numberedLines(const int count) {
    QByteArray lines;
    for (int line = 1; line <= count; ++line)
        lines += "line " + QByteArray::number(line) + "\r\n";
    return lines;
}

// The same as copied text.
QString copied(QByteArray output) {
    output.replace("\r\n", "\n");
    if (output.endsWith('\n'))
        output.chop(1);
    return QString::fromUtf8(output);
}

QString outputOf(const TerminalSession& session, const int index) {
    const std::optional<TerminalCommandBlock> found =
        session.commandBlock(session.commands().at(index).id);
    return found ? found->output : QStringLiteral("(no block)");
}

// A program that is running and only repeats its input, in a view inside a window.
struct RunningPrompt final {
    QWidget window;
    TerminalSession session;
    TerminalView* view{new TerminalView(session, &window)};
    QByteArray sent;

    // `restored` is what Resume prints before the program starts.
    explicit RunningPrompt(const TerminalText& restored = {}) {
        QObject::connect(&session, &TerminalSession::inputGenerated, &window,
                         [this](const QByteArray& bytes) { sent += bytes; });
        window.resize(700, 420);
        view->resize(700, 420);
        window.show();
        const QByteArray shell = qgetenv("SHELL");
        qputenv("SHELL", "/bin/cat");
        session.restoreText(restored, QStringLiteral("---- Session restored ----"));
        session.start(QDir::tempPath());
        qputenv("SHELL", shell);
    }
    ~RunningPrompt() {
        session.stop();
        delete std::exchange(view, nullptr);
    }

    [[nodiscard]] QWidget* question() const {
        // One that was answered stays, hidden, until the event loop deletes it.
        for (QWidget* found : window.findChildren<QWidget*>(QStringLiteral("pasteQuestion")))
            if (found->isVisible())
                return found;
        return nullptr;
    }
    [[nodiscard]] QAbstractButton* button(const char* name) const {
        return question()->findChild<QAbstractButton*>(QString::fromLatin1(name));
    }
    // Runs `command` as a block and then places it again.
    void rerun(const QByteArray& command) {
        session.feedOutput(block(command, "done\r\n") + prompt);
        view->rerunCommand(session.commands().constLast().id);
    }
    QByteArray takeSent() { return std::exchange(sent, {}); }
};

QStringList texts(const QMenu& menu) {
    QStringList found;
    for (const QAction* action : menu.actions())
        if (!action->isSeparator())
            found.append(action->text() + (action->isEnabled() ? QString() : QStringLiteral(" -")));
    return found;
}

QImage picture(TerminalView& view) { return view.viewport()->grab().toImage(); }

} // namespace

class TerminalCommandBlocksTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void init();
    void readsTheWholeOutput();
    void readsOutputThatScrolledAway();
    void readsWrappedLinesAsPrinted();
    void readsRowsThatScrollTogether_data();
    void readsRowsThatScrollTogether();
    void readsOutputAfterResizes_data();
    void readsOutputAfterResizes();
    void readsOutputWithoutAFinalLineBreak();
    void saysWhenTheStartIsGone();
    void findsTheCommandOfALine();
    void hidesBehindTheAlternateScreen();
    void selectionEqualsTheCopy();
    void marksEachCommandOnce();
    void jumpsBetweenCommands();
    void drawsNothingWithoutCommands();
    void drawsEachStateDifferently();
    void drawsTheRailOfALongBlock();
    void repaintsOnlyForOutput();
    void explainsABlockInTheToolTip();
    void showsProgramTextAsPlainText();
    void formatsDurations();
    void offersWhatACommandAllows();
    void fillsTheSubmenuWhenItOpens();
    void contextMenuActsOnItsRow();
    void passesTheBlockToTheHost();
    void namesTheDirectoryTheShellReported();
    void selectionKnowsItsCommand();
    void passesTheSelectionToTheHost();
    void placesTheCommandWithoutReturn();
    void placesLinesAsOnePaste();
    void neverRunsTheLinesOfACommand();
    void refusesControlCharacters();
    void doesNotTrustAPasteModeAProgramLeftOn();
    void doesNotPlaceWhileACommandRuns();
    void doesNotPlaceAnInexactCommand();
    void restoredTextIsNotABlock();
    void restoredTextRunsNothing();
};

void TerminalCommandBlocksTest::initTestCase() {
    QCoreApplication::setOrganizationName(QStringLiteral("FaifoTermCommandsTest"));
    QCoreApplication::setApplicationName(QStringLiteral("TerminalCommandBlocksTest"));
}

void TerminalCommandBlocksTest::init() {
    QSettings().clear();
    QApplication::clipboard()->clear();
}

void TerminalCommandBlocksTest::readsTheWholeOutput() {
    TerminalSession session;
    session.resizeTerminal(20, 40);
    session.feedOutput(block("ls", "  a  \r\n\r\nb\tc\r\n") + block("true", {}) +
                       block("echo", "\r\n") + block("wide", "\xE6\xBC\xA2\xE5\xAD\x97 x\r\n") +
                       prompt);
    // Leading spaces and empty lines stay; the terminal does not keep spaces at the end of a line.
    QCOMPARE(outputOf(session, 0), QStringLiteral("  a\n\nb       c"));
    QCOMPARE(outputOf(session, 1), QString());
    QCOMPARE(outputOf(session, 2), QString());
    QCOMPARE(outputOf(session, 3), QStringLiteral("漢字 x"));
    QVERIFY(session.commands().constFirst().outputIsComplete);
    QVERIFY(!session.commandBlock(999));
}

void TerminalCommandBlocksTest::readsOutputThatScrolledAway() {
    TerminalSession session;
    session.resizeTerminal(6, 40);
    const QByteArray lines = numberedLines(300);
    session.feedOutput(block("seq", lines) + block("other", numberedLines(50)) + prompt);
    QCOMPARE(outputOf(session, 0), copied(lines));
    QCOMPARE(outputOf(session, 1), copied(numberedLines(50)));

    // While it still runs, up to where it is.
    session.feedOutput("\r\x1b[K" + started("more", "more") + "one\r\ntwo");
    QVERIFY(session.commandIsRunning());
    QCOMPARE(outputOf(session, 2), QStringLiteral("one\ntwo"));
}

void TerminalCommandBlocksTest::readsWrappedLinesAsPrinted() {
    TerminalSession session;
    session.resizeTerminal(5, 10);
    // Longer than the window, exactly as wide, and with a double-width character that does not fit
    // in the last column.
    const QByteArray lines = QByteArray("abcdefghij").repeated(7) + "end\r\n" + "0123456789\r\n" +
                             "123456789\xE6\xBC\xA2z\r\nlast\r\n";
    for (const qsizetype size : {lines.size(), qsizetype(1)}) {
        session.feedOutput(started("wrap", "wrap"));
        for (qsizetype at = 0; at < lines.size(); at += size)
            session.feedOutput(lines.mid(at, size));
        session.feedOutput(ended(0) + prompt + "\r\n");
        QCOMPARE(outputOf(session, static_cast<int>(session.commands().size()) - 1), copied(lines));
    }
}

void TerminalCommandBlocksTest::readsRowsThatScrollTogether_data() {
    QTest::addColumn<QByteArray>("output");
    QTest::addColumn<QByteArray>("scroll");
    const QByteArray fullRows = "0123456789\r\nabcdefghij\r\nKLMNOPQRST\r\nend\r\n";
    const QByteArray wrapped = "0123456789abcdefghijKLM\r\nend\r\n";
    // The first wide character does not fit in the last column, which stays blank.
    const QByteArray wide =
        QByteArray("abcdefghi\xE6\xBC\xA2\xE5\xAD\x97") + "xy\r\n0123456789\r\nend\r\n";
    const QByteArray lines = "\x1b[4S";
    const QByteArray region = "\x1b[1;5r\x1b[3S\x1b[r";
    const QByteArray deleted = "\x1b[H\x1b[3M";
    QTest::newRow("full rows") << fullRows << lines;
    QTest::newRow("full rows, one by one") << fullRows << QByteArray("\x1b[S\x1b[S\x1b[S\x1b[S");
    QTest::newRow("full rows, region") << fullRows << region;
    QTest::newRow("full rows, deleted lines") << fullRows << deleted;
    QTest::newRow("wrapped line") << wrapped << lines;
    QTest::newRow("wrapped line cut by the scroll") << wrapped << QByteArray("\x1b[2S");
    QTest::newRow("wide characters") << wide << lines;
    QTest::newRow("wide characters, region") << wide << region;
}

void TerminalCommandBlocksTest::readsRowsThatScrollTogether() {
    QFETCH(QByteArray, output);
    QFETCH(QByteArray, scroll);
    TerminalSession session;
    session.resizeTerminal(6, 10);
    session.feedOutput(block("show", output));
    QCOMPARE(outputOf(session, 0), copied(output));
    session.feedOutput(scroll);
    // A region leaves blank rows between its text and the end of the output.
    QString scrolled = outputOf(session, 0);
    while (scrolled.endsWith(QLatin1Char('\n')))
        scrolled.chop(1);
    QCOMPARE(scrolled, copied(output));
}

void TerminalCommandBlocksTest::readsOutputAfterResizes_data() {
    QTest::addColumn<QList<QSize>>("sizes"); // columns by rows
    QTest::newRow("narrower") << QList<QSize>{{13, 8}};
    QTest::newRow("wider") << QList<QSize>{{90, 8}};
    QTest::newRow("lower") << QList<QSize>{{30, 3}};
    QTest::newRow("higher") << QList<QSize>{{30, 40}};
    QTest::newRow("there and back") << QList<QSize>{{11, 8}, {30, 8}};
    QTest::newRow("many") << QList<QSize>{{17, 5}, {60, 30}, {9, 12}, {41, 4}, {30, 60}, {30, 8}};
}

void TerminalCommandBlocksTest::readsOutputAfterResizes() {
    QFETCH(QList<QSize>, sizes);
    TerminalSession session;
    session.resizeTerminal(8, 30);
    const QByteArray lines = numberedLines(20) + QByteArray("0123456789").repeated(8) + "\r\n" +
                             "short\r\n" + QByteArray("abcdefghi ").repeated(5) + "x\r\n";
    session.feedOutput(block("before", "x\r\n") + block("lines", lines) + prompt);
    for (const QSize& size : std::as_const(sizes)) {
        session.resizeTerminal(size.height(), size.width());
        QCOMPARE(session.commands().size(), 2);
        QCOMPARE(outputOf(session, 1), copied(lines));
        QVERIFY(session.commands().at(1).outputIsComplete);
    }
    QCOMPARE(outputOf(session, 0), QStringLiteral("x"));
}

void TerminalCommandBlocksTest::readsOutputWithoutAFinalLineBreak() {
    TerminalSession session;
    session.resizeTerminal(10, 20);
    // The next prompt follows on the same row, as in bash.
    session.feedOutput(block("printf", "one\r\ntwo") + prompt + "typed");
    QCOMPARE(outputOf(session, 0), QStringLiteral("one\ntwo"));
    // zsh marks the missing line break and moves on before it says that the command ended.
    session.feedOutput("\r\n" + started("printf", "printf") + "one\r\ntwo%" + QByteArray(19, ' ') +
                       "\r \r" + ended(0) + prompt);
    QCOMPARE(outputOf(session, 1), QStringLiteral("one\ntwo"));
    // Up to the last column, where the cursor waits for one more character.
    session.feedOutput("\r\n" + block("full", QByteArray(20, 'x')) + prompt);
    QCOMPARE(outputOf(session, 2), QString(20, QLatin1Char('x')));
    // A percent sign of the program's own stays.
    session.feedOutput("\r\n" + block("percent", "100%\r\n") + prompt);
    QCOMPARE(outputOf(session, 3), QStringLiteral("100%"));
}

void TerminalCommandBlocksTest::saysWhenTheStartIsGone() {
    TerminalSession session;
    TerminalView view(session);
    QSignalSpy messages(&view, &TerminalView::statusMessageRequested);
    session.setScrollbackLimit(50);
    session.feedOutput(block("seq", numberedLines(300)) + prompt);
    const TerminalCommand command = session.commands().constFirst();
    QVERIFY(!command.outputIsComplete);
    QCOMPARE(command.promptRow, -1);
    view.copyCommandOutput(command.id);
    const QString text = QApplication::clipboard()->text();
    QVERIFY(text.endsWith(QStringLiteral("line 299\nline 300")));
    QVERIFY(!text.contains(QStringLiteral("line 1\n")));
    QCOMPARE(messages.count(), 1);
    QVERIFY(messages.constFirst().constFirst().toString().contains(QStringLiteral("start")));

    QMenu menu;
    addTerminalCommandActions(&menu, view, command);
    QVERIFY(texts(menu).contains(QStringLiteral("Copy Output (Start Missing)")));

    session.clearScrollback();
    session.feedOutput(numberedLines(200));
    QVERIFY(!session.command(command.id));
    view.copyCommandOutput(command.id);
    QCOMPARE(QApplication::clipboard()->text(), text); // Nothing new, and it says why.
    QCOMPARE(messages.count(), 2);
}

void TerminalCommandBlocksTest::findsTheCommandOfALine() {
    TerminalSession session;
    session.resizeTerminal(20, 40);
    session.feedOutput("before\r\n" + block("first", "1\r\n") + block("second", "2") + prompt);
    const quint64 first = session.commands().at(0).id;
    const quint64 second = session.commands().at(1).id;
    const auto at = [&session](const int row) {
        const std::optional<TerminalCommand> found = session.commandAtLine(session.lineAt(row));
        return found ? found->id : 0;
    };
    QCOMPARE(at(0), 0);
    QCOMPARE(at(1), first);
    QCOMPARE(at(2), first);
    QCOMPARE(at(3), second);
    QCOMPARE(at(4), second);
    QCOMPARE(at(5), 0);
    QCOMPARE(session.commandBefore(session.lineAt(9))->id, second);
    QCOMPARE(session.commandsInRows(0, 0).size(), 0);
    QCOMPARE(session.commandsInRows(2, 3).size(), 2);
    QCOMPARE(session.commandsInRows(5, 19).size(), 0);
}

void TerminalCommandBlocksTest::hidesBehindTheAlternateScreen() {
    TerminalSession session;
    TerminalView view(session);
    session.feedOutput(block("ls", "a\r\n") + started("vim", "vim") + "\x1b[?1049h");
    QVERIFY(session.commandsInRows(0, 20).isEmpty());
    QVERIFY(!view.currentCommand());
    session.feedOutput("\x1b[?1049l" + ended(0) + prompt);
    QCOMPARE(session.commandsInRows(0, 20).size(), 2);
    QCOMPARE(outputOf(session, 0), QStringLiteral("a"));
}

void TerminalCommandBlocksTest::selectionEqualsTheCopy() {
    TerminalSession session;
    TerminalView view(session);
    view.resize(300, 200);
    const QByteArray lines =
        numberedLines(60) + QByteArray("0123456789").repeated(20) + "\r\nno line break";
    session.feedOutput(block("lines", lines) + prompt + "typed");
    const quint64 id = session.commands().constFirst().id;
    view.copyCommandOutput(id);
    QCOMPARE(QApplication::clipboard()->text(), copied(lines));
    view.selectCommandOutput(id);
    QCOMPARE(view.selectedText(), copied(lines));
    QVERIFY(view.visibleText().startsWith(QStringLiteral("line 1\n")));
    view.copyCommand(id);
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("lines"));

    QSignalSpy messages(&view, &TerminalView::statusMessageRequested);
    session.feedOutput("\r\n" + block("true", {}) + prompt);
    view.selectCommandOutput(session.commands().constLast().id);
    QCOMPARE(messages.count(), 1);
}

void TerminalCommandBlocksTest::marksEachCommandOnce() {
    TerminalSession session;
    session.resizeTerminal(20, 40);
    session.feedOutput("a line\r\n\x1b]133;A\x07"
                       "folder\r\n$ \x1b]133;B\x07"
                       "ls");
    // Return marked the second row of the prompt.
    session.marks().add(
        {session.currentLine().value(), TerminalMarkKind::Mark, TerminalMarkOrigin::Prompt, {}});
    session.feedOutput("\r\n\x1b]133;C;cmdline_url=ls\x07out\r\n" + ended(0));
    session.feedOutput(block("pwd", "x\r\n") + prompt);
    const QList<TerminalMark>& marks = session.marks().all();
    QCOMPARE(marks.size(), 2);
    for (int index = 0; index < 2; ++index) {
        QCOMPARE(marks.at(index).origin, TerminalMarkOrigin::Command);
        QCOMPARE(session.rowOfLine(marks.at(index).line), session.commands().at(index).promptRow);
    }
    // A mark the user removed stays removed.
    session.marks().remove(marks.constFirst().line, marks.constFirst().line);
    session.feedOutput("\r\x1b[K" + block("again", {}) + prompt);
    QCOMPARE(session.marks().all().size(), 2);
}

void TerminalCommandBlocksTest::jumpsBetweenCommands() {
    TerminalSession session;
    TerminalView view(session);
    view.resize(400, 200);
    session.feedOutput(block("first", numberedLines(40)) + block("second", numberedLines(40)) +
                       prompt);
    view.jumpToMark(TerminalMarkKind::Mark, true);
    QVERIFY(view.visibleText().startsWith(QStringLiteral("$ second")));
    QCOMPARE(view.currentCommand()->command, QStringLiteral("second"));
    view.jumpToMark(TerminalMarkKind::Mark, true);
    QVERIFY(view.visibleText().startsWith(QStringLiteral("$ first")));
    QCOMPARE(view.currentCommand()->command, QStringLiteral("first"));
    view.verticalScrollBar()->setValue(session.commands().at(1).promptRow + 5);
    QCOMPARE(view.currentCommand()->command, QStringLiteral("second"));
}

void TerminalCommandBlocksTest::drawsNothingWithoutCommands() {
    TerminalSession plain;
    TerminalView view(plain);
    view.resize(500, 260);
    plain.feedOutput("\x1b[?25l$ ls\r\nout\r\n$ ");
    TerminalSession marked;
    TerminalView other(marked);
    other.resize(500, 260);
    // Prompt marks alone are not commands.
    marked.feedOutput("\x1b[?25l" + prompt + "ls\r\nout\r\n" + prompt);
    QCOMPARE(picture(other), picture(view));
    QVERIFY(plain.marks().all().isEmpty());
}

void TerminalCommandBlocksTest::drawsEachStateDifferently() {
    QList<QImage> gutters;
    QList<QImage> ends;
    for (const QByteArray& end : {QByteArray(), ended(0), ended(7), QByteArray("\x1b]133;D\x07")}) {
        TerminalSession session;
        TerminalView view(session);
        view.resize(500, 260);
        session.feedOutput("\x1b[?25l" + started("ls", "ls") + "out\r\n" + end);
        const QImage image = picture(view);
        const qreal scale = image.devicePixelRatio();
        const auto part = [&image, scale](const int x, const int width) {
            // Without colour: the shapes alone tell the states apart.
            return image
                .copy(QRect(qRound(x * scale), qRound(8 * scale), qRound(width * scale),
                            qRound(20 * scale)))
                .convertToFormat(QImage::Format_Grayscale8);
        };
        gutters.append(part(0, 10));
        ends.append(part(400, 90));
    }
    for (qsizetype first = 0; first < gutters.size(); ++first)
        for (qsizetype second = first + 1; second < gutters.size(); ++second)
            QVERIFY2(gutters.at(first) != gutters.at(second),
                     qPrintable(QStringLiteral("%1 and %2").arg(first).arg(second)));
    QVERIFY(ends.at(0) != ends.at(1)); // "Running" instead of a duration

    // A row that is full keeps its text clear of the duration.
    TerminalSession session;
    TerminalView view(session);
    view.resize(500, 260);
    const QByteArray typed(session.columns() - 2, 'x');
    session.feedOutput("\x1b[?25l$ " + typed);
    const QImage plain = picture(view);
    session.feedOutput("\r" + block(typed, {}));
    const QRect text(20 * qRound(plain.devicePixelRatio()), 0, plain.width(),
                     28 * qRound(plain.devicePixelRatio()));
    QCOMPARE(picture(view).copy(text), plain.copy(text));
}

void TerminalCommandBlocksTest::drawsTheRailOfALongBlock() {
    TerminalSession session;
    TerminalView view(session);
    view.resize(500, 260);
    session.feedOutput("\x1b[?25l" + numberedLines(60));
    view.verticalScrollBar()->setValue(20);
    const QImage plain = picture(view);
    session.feedOutput(block("seq", numberedLines(200)));
    // Neither end of the block is in the window.
    view.verticalScrollBar()->setValue(session.commands().constFirst().promptRow + 80);
    const QImage inside = picture(view);
    const qreal scale = inside.devicePixelRatio();
    const QPoint middle(qRound(5 * scale), inside.height() / 2);
    QVERIFY(inside.pixelColor(middle) != plain.pixelColor(middle));
}

void TerminalCommandBlocksTest::repaintsOnlyForOutput() {
    TerminalSession session;
    TerminalView view(session);
    session.feedOutput(started("sleep", "sleep"));
    // No timer counts a running command: its label has no time in it.
    QCOMPARE(session.commands().constFirst().milliseconds(), 0);
    for (const QTimer* timer : view.findChildren<QTimer*>())
        QTRY_VERIFY(!timer->isActive());
}

void TerminalCommandBlocksTest::explainsABlockInTheToolTip() {
    TerminalSession session;
    TerminalView view(session);
    view.resize(500, 260);
    view.show();
    session.feedOutput(block("make <all> & \"co\"", "a\r\nb\r\n", 2) + prompt);
    const auto toolTip = [&view](const QPoint& at) {
        // Qt hides a tool tip a moment later.
        QToolTip::hideText();
        if (!QTest::qWaitFor([] { return QToolTip::text().isEmpty(); }))
            return QStringLiteral("(still shown)");
        QHelpEvent help(QEvent::ToolTip, at, view.viewport()->mapToGlobal(at));
        QApplication::sendEvent(view.viewport(), &help);
        return QToolTip::text();
    };
    const int rowHeight = (view.viewport()->height() - 16) / session.rows();
    const QString text = toolTip({4, 12});
    QVERIFY2(text.contains(QStringLiteral("make &lt;all&gt; &amp; &quot;co&quot;")),
             qPrintable(text));
    QVERIFY(text.contains(QStringLiteral("Failed with exit code 2")));
    QVERIFY(text.contains(QStringLiteral(" ms")) || text.contains(QStringLiteral(" s")));
    QCOMPARE(toolTip({4, 8 + rowHeight * 2 + 4}), text); // Any row of the block
    QCOMPARE(toolTip({60, 12}), QString());              // Not over the text
    QCOMPARE(toolTip({4, 8 + rowHeight * 4 + 4}), QString());
}

void TerminalCommandBlocksTest::showsProgramTextAsPlainText() {
    using terminal_command::displayText;
    QCOMPARE(displayText(QStringLiteral("a\x1b[31mb\nc\td\u202e\u200be\u0085"), 100),
             QStringLiteral("a[31mb c de"));
    QCOMPARE(displayText(QString(300, QLatin1Char('x')), 200),
             QString(200, QLatin1Char('x')) + QChar(0x2026));
    // Never half of a character.
    QCOMPARE(displayText(QStringLiteral("ab\U0001F600"), 3), QStringLiteral("ab") + QChar(0x2026));

    TerminalSession session;
    TerminalView view(session);
    session.feedOutput(block("a\x1b[201~\nb", {}) + prompt);
    view.copyCommand(session.commands().constFirst().id);
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("a[201~\nb"));
}

void TerminalCommandBlocksTest::formatsDurations() {
    using terminal_command::duration;
    QCOMPARE(duration(0), QStringLiteral("0 ms"));
    QCOMPARE(duration(999), QStringLiteral("999 ms"));
    QCOMPARE(duration(1250), QStringLiteral("1.2 s"));
    QCOMPARE(duration(59999), QStringLiteral("59.9 s"));
    QCOMPARE(duration(61000), QStringLiteral("1 min 1 s"));
    QCOMPARE(duration(3 * 3600 * 1000 + 5 * 60 * 1000), QStringLiteral("3 h 5 min"));
}

void TerminalCommandBlocksTest::offersWhatACommandAllows() {
    TerminalSession session; // No program: nothing can be placed.
    TerminalView view(session);
    const auto offered = [&](const int index) {
        QMenu menu;
        addTerminalCommandActions(&menu, view, session.commands().at(index));
        return texts(menu);
    };
    session.feedOutput(block("ls", "a\r\n") + block("true", {}) + started("shown", {}) + "b\r\n" +
                       ended(0) + prompt);
    QCOMPARE(offered(0),
             (QStringList{QStringLiteral("Copy Command"), QStringLiteral("Copy Output"),
                          QStringLiteral("Select Output"), QStringLiteral("Re-run Command -")}));
    QCOMPARE(offered(1),
             (QStringList{QStringLiteral("Copy Command"), QStringLiteral("Copy Output -"),
                          QStringLiteral("Select Output -"), QStringLiteral("Re-run Command -")}));
    QCOMPARE(offered(2),
             (QStringList{QStringLiteral("Copy Command as Shown"), QStringLiteral("Copy Output"),
                          QStringLiteral("Select Output"),
                          QStringLiteral("Re-run Command (Text Not Exact) -")}));
}

void TerminalCommandBlocksTest::fillsTheSubmenuWhenItOpens() {
    TerminalSession session;
    TerminalView view(session);
    TerminalView* current = nullptr;
    QMenu menu;
    addTerminalCommandMenu(&menu, [&current] { return current; });
    auto* commands = menu.findChild<QMenu*>(QStringLiteral("terminalCommandMenu"));
    QVERIFY(commands != nullptr);
    const QStringList none{QStringLiteral("No Command -")};
    QCOMPARE(texts(*commands), none);
    emit commands->aboutToShow();
    QCOMPARE(texts(*commands), none);
    current = &view;
    emit commands->aboutToShow();
    QCOMPARE(texts(*commands), none);
    session.feedOutput(block("ls", "a\r\n") + prompt);
    emit commands->aboutToShow();
    QCOMPARE(texts(*commands).size(), 4);
    commands->actions().at(1)->trigger();
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("a"));
}

void TerminalCommandBlocksTest::contextMenuActsOnItsRow() {
    TerminalSession session;
    TerminalView view(session);
    view.resize(500, 260);
    view.show();
    session.feedOutput(block("first", "1\r\n") + block("second", "2\r\n") + prompt);
    const int rowHeight = (view.viewport()->height() - 16) / session.rows();
    const auto copyOutputAt = [&](const int row) {
        bool found = false;
        QTimer::singleShot(0, &view, [&found] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (menu == nullptr)
                return;
            if (auto* item = menu->findChild<QAction*>(QStringLiteral("terminalCopyOutput"))) {
                found = true;
                item->trigger();
            }
            menu->close();
        });
        const QPoint at(40, 8 + rowHeight * row + 4);
        QContextMenuEvent press(QContextMenuEvent::Mouse, at, view.viewport()->mapToGlobal(at));
        QApplication::sendEvent(view.viewport(), &press);
        return found;
    };
    QVERIFY(copyOutputAt(1));
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("1"));
    QVERIFY(copyOutputAt(2));
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("2"));
    QVERIFY(!copyOutputAt(4)); // The prompt after them is not a command yet.
}

void TerminalCommandBlocksTest::passesTheBlockToTheHost() {
    TerminalPanel panel;
    QList<TerminalCommandBlock> received;
    panel.setCommandActions(
        {{QStringLiteral("Explain"), [&received](const auto& each) { received.append(each); }}});
    auto* view = panel.findChild<TerminalView*>();
    auto* session = panel.findChild<TerminalSession*>();
    QVERIFY(view != nullptr && session != nullptr);
    session->feedOutput(block("make", "error\r\n", 2) + prompt);
    QMenu menu;
    addTerminalCommandActions(&menu, *view, session->commands().constFirst());
    QCOMPARE(menu.actions().constLast()->text(), QStringLiteral("Explain"));
    QVERIFY(received.isEmpty()); // Only once the user chooses it
    menu.actions().constLast()->trigger();
    QCOMPARE(received.size(), 1);
    QCOMPARE(received.constFirst().command.command, QStringLiteral("make"));
    QCOMPARE(received.constFirst().command.exitCode, std::optional(2));
    QCOMPARE(received.constFirst().output, QStringLiteral("error"));

    // Tabs opened later have it too.
    panel.findChild<QAbstractButton*>(QStringLiteral("newTerminalTab"))->click();
    const auto views = panel.findChildren<TerminalView*>();
    QCOMPARE(views.size(), 2);
    for (const TerminalView* each : views)
        QCOMPARE(each->commandActions().size(), 1);
    for (TerminalSession* each : panel.findChildren<TerminalSession*>())
        each->stop();
}

void TerminalCommandBlocksTest::namesTheDirectoryTheShellReported() {
    TerminalSession session;
    session.start(QDir::tempPath());
    session.stop();
    const auto reported = [](const QString& path) {
        return "\x1b]7;" + QUrl::fromLocalFile(path).toEncoded() + '\x07';
    };
    const QString first = QDir::tempPath();
    const QString second = QDir::homePath();
    // Nothing reported: never a guess from where the shell started.
    session.feedOutput(block("one", "1\r\n"));
    QCOMPARE(session.commands().constLast().directory, QString());
    session.feedOutput(reported(first) + block("two", "2\r\n"));
    const QString two = session.commands().constLast().directory;
    QCOMPARE(QDir::cleanPath(two), QDir::cleanPath(first));
    // `cd` changes where the next command starts, not where this one did.
    session.feedOutput(started("cd", "cd") + reported(second) + ended(0));
    QCOMPARE(session.commands().constLast().directory, two);
    session.feedOutput(block("three", "3\r\n"));
    QCOMPARE(QDir::cleanPath(session.commands().constLast().directory), QDir::cleanPath(second));
    // The block carries it too.
    const auto found = session.commandBlock(session.commands().constLast().id);
    QVERIFY(found);
    QCOMPARE(found->command.directory, session.commands().constLast().directory);
}

void TerminalCommandBlocksTest::selectionKnowsItsCommand() {
    TerminalSession session;
    TerminalView view(session);
    view.resize(500, 260);
    view.show();
    QVERIFY(!view.selection());
    // Rows: 0 "$ make", 1 "one", 2 "two", 3 "$ ls", 4 "three", 5 the prompt.
    session.feedOutput(block("make", "one\r\ntwo\r\n", 2) + block("ls", "three\r\n") + prompt);
    const int rowHeight = (view.viewport()->height() - 16) / session.rows();
    const auto drag = [&](const int from, const int to) {
        const QPoint start(9, 8 + rowHeight * from + rowHeight / 2);
        const QPoint end(200, 8 + rowHeight * to + rowHeight / 2);
        QTest::mousePress(view.viewport(), Qt::LeftButton, {}, start);
        QTest::mouseMove(view.viewport(), end);
        QTest::mouseRelease(view.viewport(), Qt::LeftButton, {}, end);
        return view.selection();
    };
    const auto inside = drag(1, 1);
    QVERIFY(inside);
    QCOMPARE(inside->text.trimmed(), QStringLiteral("one"));
    QVERIFY(inside->command);
    QCOMPARE(inside->command->command, QStringLiteral("make"));
    const auto whole = drag(1, 2);
    QVERIFY(whole && whole->command);
    // With the line of the command, or into the next one, it is only text.
    const auto withCommand = drag(0, 1);
    QVERIFY(withCommand);
    QVERIFY(!withCommand->command);
    const auto across = drag(2, 4);
    QVERIFY(across);
    QVERIFY(!across->command);
    // Blank text is nothing to send.
    QVERIFY(!drag(7, 8));
}

void TerminalCommandBlocksTest::passesTheSelectionToTheHost() {
    TerminalPanel panel;
    QList<TerminalSelection> received;
    auto* view = panel.findChild<TerminalView*>();
    auto* session = panel.findChild<TerminalSession*>();
    QVERIFY(view != nullptr && session != nullptr);
    QMenu plain;
    addTerminalSelectionActions(&plain, *view);
    QVERIFY(plain.isEmpty()); // A host that offers nothing shows nothing.
    panel.setSelectionActions(
        {{QStringLiteral("Explain"), [&received](const auto& each) { received.append(each); }}});
    QMenu none;
    addTerminalSelectionActions(&none, *view);
    QCOMPARE(texts(none), QStringList{QStringLiteral("Explain -")});
    session->feedOutput(block("make", "error\r\n", 2) + prompt);
    view->selectCommandOutput(session->commands().constFirst().id);
    QMenu menu;
    addTerminalSelectionActions(&menu, *view);
    QCOMPARE(texts(menu), QStringList{QStringLiteral("Explain")});
    QVERIFY(received.isEmpty());
    menu.actions().constFirst()->trigger();
    QCOMPARE(received.size(), 1);
    QCOMPARE(received.constFirst().text, QStringLiteral("error"));
    QVERIFY(received.constFirst().command);
    panel.findChild<QAbstractButton*>(QStringLiteral("newTerminalTab"))->click();
    const auto views = panel.findChildren<TerminalView*>();
    QCOMPARE(views.size(), 2);
    for (const TerminalView* each : views)
        QCOMPARE(each->selectionActions().size(), 1);
    for (TerminalSession* each : panel.findChildren<TerminalSession*>())
        each->stop();
}

#if defined(Q_OS_WIN)
#define NEEDS_CAT() QSKIP("The program of this test is cat.")
#else
#define NEEDS_CAT()                                                                                \
    do {                                                                                           \
    } while (false)
#endif

void TerminalCommandBlocksTest::placesTheCommandWithoutReturn() {
    NEEDS_CAT();
    RunningPrompt terminal;
    QVERIFY(terminal.session.isRunning());
    terminal.rerun("ls -la");
    QCOMPARE(terminal.takeSent(), QByteArray("ls -la"));
    // Line breaks at the end are Return as well.
    terminal.rerun("make test\n\n");
    QVERIFY(terminal.question() == nullptr);
    QCOMPARE(terminal.takeSent(), QByteArray("make test"));
    // Tab would ask the shell to complete a name.
    terminal.rerun("a\tb");
    QCOMPARE(terminal.takeSent(), QByteArray("a b"));
    terminal.session.feedOutput("\x1b[?2004h");
    terminal.view->rerunCommand(terminal.session.commands().constFirst().id);
    QCOMPARE(terminal.takeSent(), QByteArray("\x1b[200~ls -la\x1b[201~"));
    terminal.view->rerunCommand(999);
    QCOMPARE(terminal.takeSent(), QByteArray());
}

void TerminalCommandBlocksTest::placesLinesAsOnePaste() {
    NEEDS_CAT();
    RunningPrompt terminal;
    // As a shell does it: on at the prompt, off before a command runs.
    terminal.session.feedOutput(block("for x in 1\ndo\ndone", {}) + "\x1b[?2004h" + prompt);
    terminal.view->rerunCommand(terminal.session.commands().constFirst().id);
    QVERIFY(terminal.question() == nullptr);
    QCOMPARE(terminal.takeSent(), QByteArray("\x1b[200~for x in 1\ndo\ndone\x1b[201~"));
}

void TerminalCommandBlocksTest::neverRunsTheLinesOfACommand() {
    NEEDS_CAT();
    RunningPrompt terminal;
    PasteGuardSettings{.ask = false}.save(); // That choice is about pasting.
    terminal.rerun("first \\\n  second\nthird\n");
    QCOMPARE(terminal.takeSent(), QByteArray());
    QVERIFY(terminal.question() != nullptr);
    QVERIFY(!terminal.button("pasteAccept")->isEnabled());
    QCOMPARE(terminal.button("pasteAsOneLine")->text(), QStringLiteral("Place as One Line"));
    terminal.button("pasteAsOneLine")->click();
    QCOMPARE(terminal.takeSent(), QByteArray("first second third"));

    // The shell took lines as text when the question opened, and no longer does.
    PasteGuardSettings{.lineLimit = 1}.save();
    terminal.session.feedOutput("\r\n" + block("a\nb", {}) + "\x1b[?2004h" + prompt);
    terminal.view->rerunCommand(terminal.session.commands().constLast().id);
    QVERIFY(terminal.question() != nullptr);
    QVERIFY(terminal.button("pasteAccept")->isEnabled());
    terminal.session.feedOutput("\x1b[?2004l");
    terminal.button("pasteAccept")->click();
    QCOMPARE(terminal.takeSent(), QByteArray());
    QVERIFY(terminal.question() != nullptr);
    QVERIFY(!terminal.button("pasteAccept")->isEnabled());
    terminal.button("pasteCancel")->click();
    QCOMPARE(terminal.takeSent(), QByteArray());
}

void TerminalCommandBlocksTest::refusesControlCharacters() {
    NEEDS_CAT();
    RunningPrompt terminal;
    // What is left without them is another command, so it is only there to copy.
    for (const QByteArray& command :
         {QByteArray("a\x1b[201~\nrm b"), QByteArray("a\x03"), QByteArray("a\rrm b")}) {
        terminal.session.feedOutput("\r\n" + block(command, {}) + "\x1b[?2004h" + prompt);
        const TerminalCommand last = terminal.session.commands().constLast();
        QVERIFY(!last.commandIsExact);
        QVERIFY(!terminal.view->canRerunCommand(last));
        terminal.view->rerunCommand(last.id);
        QVERIFY(terminal.question() == nullptr);
        QCOMPARE(terminal.takeSent(), QByteArray());
        terminal.view->copyCommand(last.id);
        const QString text = QApplication::clipboard()->text();
        QVERIFY(!text.isEmpty());
        QCOMPARE(text, paste_guard::withoutControlCharacters(text));
    }
}

void TerminalCommandBlocksTest::doesNotTrustAPasteModeAProgramLeftOn() {
    NEEDS_CAT();
    RunningPrompt terminal;
    // A program turned it on and ended. The shell knows nothing of it and would run each line.
    terminal.rerun("true");
    terminal.takeSent();
    terminal.session.feedOutput("\r\n" + block("a\nb", "\x1b[?2004h") + prompt);
    QVERIFY(terminal.session.bracketedPasteEnabled());
    terminal.view->rerunCommand(terminal.session.commands().constLast().id);
    QCOMPARE(terminal.takeSent(), QByteArray());
    QVERIFY(terminal.question() != nullptr);
    QVERIFY(!terminal.button("pasteAccept")->isEnabled());
    terminal.button("pasteCancel")->click();
}

void TerminalCommandBlocksTest::doesNotPlaceWhileACommandRuns() {
    NEEDS_CAT();
    RunningPrompt terminal;
    terminal.session.feedOutput(block("a\nb", {}) + prompt);
    const TerminalCommand command = terminal.session.commands().constFirst();
    QVERIFY(terminal.view->canRerunCommand(command));
    terminal.view->rerunCommand(command.id);
    QVERIFY(terminal.question() != nullptr);
    terminal.session.feedOutput("\r\n" + started("sleep", "sleep"));
    terminal.button("pasteAsOneLine")->click(); // It started while the question was open.
    QVERIFY(!terminal.view->canRerunCommand(command));
    terminal.view->rerunCommand(command.id);
    QVERIFY(terminal.question() == nullptr);
    QCOMPARE(terminal.takeSent(), QByteArray());

    QMenu menu;
    addTerminalCommandActions(&menu, *terminal.view, terminal.session.commands().constLast());
    QCOMPARE(texts(menu).constLast(), QStringLiteral("Re-run Command (Still Running) -"));
    menu.clear();
    addTerminalCommandActions(&menu, *terminal.view, command);
    QCOMPARE(texts(menu).constLast(), QStringLiteral("Re-run Command (Pane Is Busy) -"));
}

void TerminalCommandBlocksTest::doesNotPlaceAnInexactCommand() {
    NEEDS_CAT();
    RunningPrompt terminal;
    terminal.session.feedOutput(started("ls | suggestion", {}) + ended(0) + prompt);
    const TerminalCommand command = terminal.session.commands().constFirst();
    QCOMPARE(command.command, QStringLiteral("ls | suggestion"));
    QVERIFY(!terminal.view->canRerunCommand(command));
    terminal.view->rerunCommand(command.id);
    QCOMPARE(terminal.takeSent(), QByteArray());
    terminal.view->copyCommand(command.id);
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("ls | suggestion"));
}

// Resume (#613) saves text and marks, but not the records of commands.
void TerminalCommandBlocksTest::restoredTextIsNotABlock() {
    TerminalSession old;
    old.feedOutput(block("make old", "built\r\n") + block("false", {}, 1) + prompt);
    QCOMPARE(old.commands().size(), 2);
    const TerminalText saved = old.savedText(1024 * 1024);
    QCOMPARE(saved.lines.constFirst(), QStringLiteral("$ make old"));

    TerminalSession session;
    TerminalView view(session);
    view.resize(700, 420);
    const QSignalSpy changed(&session, &TerminalSession::commandsChanged);
    const QSignalSpy finished(&session, &TerminalSession::commandFinished);
    session.restoreText(saved, QStringLiteral("---- Session restored ----"));
    QCOMPARE(session.lineText(0), QStringLiteral("$ make old"));
    QCOMPARE(changed.size() + finished.size(), 0);
    QVERIFY(session.commands().isEmpty());
    QVERIFY(session.commandsInRows(0, session.contentLineCount()).isEmpty());
    QVERIFY(!session.commandAtLine(session.lineAt(0)));
    QVERIFY(!view.currentCommand());
    // The jumps still stop at the old commands.
    QCOMPARE(session.marks().all().size(), 2);

    // The new shell's first command is a block of its own, below the old text.
    const int below = session.rowOfLine(session.currentLine().value());
    session.feedOutput(block("make new", "built again\r\n") + prompt);
    QCOMPARE(finished.size(), 1);
    QCOMPARE(session.commands().size(), 1);
    QCOMPARE(session.commands().constFirst().command, QStringLiteral("make new"));
    QCOMPARE(session.commands().constFirst().promptRow, below);
    QCOMPARE(outputOf(session, 0), QStringLiteral("built again"));
    QCOMPARE(session.marks().all().size(), 3);
    for (int row = 0; row < below; ++row)
        QVERIFY(!session.commandAtLine(session.lineAt(row)));
}

void TerminalCommandBlocksTest::restoredTextRunsNothing() {
    NEEDS_CAT();
    TerminalSession old;
    old.feedOutput(block("make old", "built\r\n") + prompt);
    const quint64 oldId = old.commands().constFirst().id;

    RunningPrompt terminal(old.savedText(1024 * 1024));
    QVERIFY(terminal.session.isRunning());
    QCOMPARE(terminal.session.lineText(0), QStringLiteral("$ make old"));
    terminal.view->rerunCommand(oldId);
    terminal.session.feedOutput(prompt);
    terminal.view->rerunCommand(oldId);
    QTest::qWait(100);
    QCOMPARE(terminal.takeSent(), QByteArray());
    QVERIFY(terminal.question() == nullptr);

    // Re-run places the new shell's commands only, still without Return.
    terminal.rerun("make new");
    QCOMPARE(terminal.takeSent(), QByteArray("make new"));
}

} // namespace faifocode

QTEST_MAIN(faifocode::TerminalCommandBlocksTest)
#include "TerminalCommandBlocksTest.moc"
