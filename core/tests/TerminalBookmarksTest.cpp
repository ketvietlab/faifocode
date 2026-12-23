#include "terminal/TerminalMarkMenus.h"
#include "terminal/TerminalMarks.h"
#include "terminal/TerminalSession.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"

#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QMenu>
#include <QRandomGenerator>
#include <QScopeGuard>
#include <QScrollBar>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

namespace faifocode {
namespace {

constexpr auto mark = TerminalMarkKind::Mark;
constexpr auto bookmark = TerminalMarkKind::Bookmark;

QString textOf(const TerminalSession& session, const qint64 line) {
    return session.lineText(session.rowOfLine(line));
}

QStringList markedTexts(TerminalSession& session) {
    QStringList texts;
    for (const TerminalMark& each : session.marks().all())
        texts.append(textOf(session, each.line));
    return texts;
}

// Prints `text` on a line of its own and marks that line.
void printMarked(TerminalSession& session, const QByteArray& text) {
    session.feedOutput(text);
    session.marks().add({session.currentLine().value(), mark, {}, {}});
    session.feedOutput("\r\n");
}

void printLines(TerminalSession& session, const int count, const QByteArray& text = "output") {
    for (int line = 0; line < count; ++line)
        session.feedOutput(text + ' ' + QByteArray::number(line) + "\r\n");
}

QAction* actionNamed(const QMenu& menu, const QString& text) {
    for (QAction* action : menu.findChildren<QAction*>())
        if (action->text() == text)
            return action;
    return nullptr;
}

#if !defined(Q_OS_WIN)
// Writes a shell for SHELL that shows `prompt` on every machine. It drops the terminal's -l and
// the environment, so neither the user's startup files nor /etc/bashrc, which puts the host name
// in the prompt on macOS, get a say.
bool writeShell(const QString& path, const QString& home, const QString& prompt) {
    QFile file(path);
    const QString script = QStringLiteral("#!/bin/sh\n"
                                          "exec /usr/bin/env -i HOME='%1' PATH=/usr/bin:/bin "
                                          "TERM=\"$TERM\" PS1='%2' /bin/sh -i\n")
                               .arg(home, prompt);
    return file.open(QIODevice::WriteOnly) && file.write(script.toUtf8()) > 0 &&
           file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
}
#endif

} // namespace

class TerminalBookmarksTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void init();
    void keepsOneMarkOfEachKindOnALine();
    void savesAndRestores();
    void followOutputIntoTheHistoryAndTrimming();
    void followMovedRows();
    void followALongerLineAcrossAResize();
    void followResizesBehindTheAlternateScreen();
    void stayWhileTheAlternateScreenShows();
    void followRandomOutputAndResizes();
    void loweringTheScrollbackLimitDropsTheMarksOfTheLines();
    void clearingRemovesTheMarksOfTheLines();
    void clearingFromAnywhereRemovesTheMarksOnTheScreen();
    void jumpsThroughTheWholeScrollback();
    void jumpsAfterAResize();
    void selectsBetweenMarks();
    void clearsToThePreviousMark();
    void actsOnTheSelectedOrJumpedLine();
    void listsBookmarksInTheMenu();
    void drawsMarksInTheGutter();
    void returnMarksThePromptLine_data();
    void returnMarksThePromptLine();
    void restartingStartsWithoutMarks();
};

void TerminalBookmarksTest::initTestCase() {
    QCoreApplication::setOrganizationName(QStringLiteral("FaifoTermMarksTest"));
    QCoreApplication::setApplicationName(QStringLiteral("TerminalBookmarksTest"));
}

void TerminalBookmarksTest::init() { QSettings().clear(); }

void TerminalBookmarksTest::keepsOneMarkOfEachKindOnALine() {
    TerminalMarks marks;
    QSignalSpy changed(&marks, &TerminalMarks::changed);
    marks.add({5, mark, TerminalMarkOrigin::Prompt, {}});
    marks.add({5, mark, TerminalMarkOrigin::Command, {}});
    marks.add({5, mark, TerminalMarkOrigin::Prompt, {}});
    marks.add({5, bookmark, {}, QStringLiteral(" Green\n run ")});
    marks.add({5, bookmark, {}, {}});
    marks.add({2, mark, {}, QStringLiteral("ignored")});
    const QList<TerminalMark> expected{
        {2, mark, {}, {}},
        {5, mark, TerminalMarkOrigin::Command, {}},
        {5, bookmark, {}, QStringLiteral("Green run")},
    };
    QCOMPARE(marks.all(), expected);
    QCOMPARE(changed.count(), 4);

    QCOMPARE(marks.previous(mark, 5), 2);
    QCOMPARE(marks.next(mark, 2), 5);
    QCOMPARE(marks.next(mark, 5), std::nullopt);
    QCOMPARE(marks.previous(bookmark, 5), std::nullopt);
    marks.remove(3, 5);
    QCOMPARE(marks.all().size(), 1);
}

void TerminalBookmarksTest::savesAndRestores() {
    TerminalMarks marks;
    marks.add({90, mark, {}, {}});
    marks.add({100, mark, TerminalMarkOrigin::Prompt, {}});
    marks.add({103, bookmark, {}, QStringLiteral("Green run")});
    marks.add({104, bookmark, {}, {}});
    QJsonArray saved = marks.toJson(100);
    QCOMPARE(saved.size(), 3);
    saved.append(QStringLiteral("damaged"));
    saved.append(QJsonObject{{QStringLiteral("row"), -1}});
    saved.append(QJsonObject{{QStringLiteral("row"), 10}});

    TerminalMarks restored;
    restored.add({1, mark, {}, {}});
    restored.restore(saved, 7, 10);
    const QList<TerminalMark> expected{
        {7, mark, TerminalMarkOrigin::Prompt, {}},
        {10, bookmark, {}, QStringLiteral("Green run")},
        {11, bookmark, {}, {}},
    };
    QCOMPARE(restored.all(), expected);
}

void TerminalBookmarksTest::followOutputIntoTheHistoryAndTrimming() {
    TerminalSession session;
    session.resizeTerminal(10, 40);
    printMarked(session, "first");
    printLines(session, 30);
    printMarked(session, "second");
    printLines(session, 100);
    QCOMPARE(markedTexts(session), QStringList({"first", "second"}));

    // The history holds 5,000 lines, so the first mark goes with its line.
    printLines(session, 4900);
    QVERIFY(session.lineAt(0) > 0);
    QCOMPARE(markedTexts(session), QStringList({"second"}));
    printLines(session, 200);
    QVERIFY(session.marks().all().isEmpty());
}

void TerminalBookmarksTest::followMovedRows() {
    TerminalSession session;
    session.resizeTerminal(10, 40);
    printMarked(session, "one");
    printMarked(session, "two");
    printMarked(session, "three");
    session.feedOutput("\x1b[2;1H\x1b[2L"); // Two lines inserted above "two".
    QCOMPARE(markedTexts(session), QStringList({"one", "two", "three"}));
    session.feedOutput("\x1b[4;1H\x1b[M"); // "two" deleted.
    QCOMPARE(markedTexts(session), QStringList({"one", "three"}));
    // A region over a status line scrolls: "one" goes to the history, "three" stays on screen.
    session.feedOutput("\x1b[10;1Hstatus");
    session.marks().add({session.currentLine().value(), mark, {}, {}});
    session.feedOutput("\x1b[1;9r\x1b[9;1H\n\n\x1b[r");
    QCOMPARE(session.historyLineCount(), 2);
    QCOMPARE(markedTexts(session), QStringList({"one", "three", "status"}));
    session.feedOutput("\x1b[1;1H\x1bM"); // Everything moves down; "status" falls off.
    QCOMPARE(markedTexts(session), QStringList({"one", "three"}));
}

void TerminalBookmarksTest::followALongerLineAcrossAResize() {
    TerminalSession session;
    session.resizeTerminal(12, 40);
    printMarked(session, "above");
    session.feedOutput(QByteArray(100, 'x') + "\r\n");
    printMarked(session, "between");
    session.feedOutput(QByteArray(70, 'y') + "\r\n");
    printMarked(session, "below");
    const QStringList texts{"above", "between", "below"};
    for (const auto& [rows, columns] : {std::pair{12, 20}, {12, 90}, {5, 30}, {20, 30}, {6, 100}}) {
        session.resizeTerminal(rows, columns);
        QCOMPARE(markedTexts(session), texts);
    }
}

void TerminalBookmarksTest::followResizesBehindTheAlternateScreen() {
    TerminalSession session;
    session.resizeTerminal(12, 40);
    session.feedOutput(QByteArray(100, 'x') + "\r\n");
    printMarked(session, "kept");
    session.feedOutput("\x1b[?1049h\x1b[2J\x1b[Hprogram");
    QCOMPARE(session.currentLine(), std::nullopt);
    session.resizeTerminal(12, 20);
    session.feedOutput("\x1b[2J");
    session.feedOutput("\x1b[?1049l");
    QCOMPARE(markedTexts(session), QStringList({"kept"}));
}

void TerminalBookmarksTest::stayWhileTheAlternateScreenShows() {
    TerminalSession session;
    TerminalView view(session);
    view.resize(500, 260);
    printMarked(session, "before");
    printLines(session, 60);
    session.feedOutput("$ editor");
    view.insertBookmark(QStringLiteral("Green run"));
    session.feedOutput("\r\n");
    const QList<TerminalMark> marks = session.marks().all();
    QCOMPARE(marks.size(), 2);

    // As an editor does: its own screen, cleared, scrolled in a region and left again.
    session.feedOutput("\x1b[?1049h\x1b[H\x1b[2J");
    printLines(session, 80, "file");
    session.feedOutput("\x1b[2;6r\x1b[6;1H\n\n\x1b[3;1H\x1b[2L\x1b[M\x1b[r");
    QCOMPARE(session.rowOfLine(marks.constFirst().line), -1);
    QCOMPARE(session.marks().all(), marks);
    // The actions leave it alone.
    view.markLine();
    view.unmarkLine();
    view.clearToPreviousMark();
    view.selectBetweenMarks();
    view.jumpToMark(mark, true);
    QCOMPARE(session.marks().all(), marks);
    QVERIFY(!view.hasSelection());
    session.feedOutput("\x1b[?1049l");
    QCOMPARE(session.marks().all(), marks);
    QCOMPARE(markedTexts(session), QStringList({"before", "$ editor"}));
    view.jumpToMark(mark, true);
    QVERIFY(view.visibleText().startsWith(QStringLiteral("before")));
}

void TerminalBookmarksTest::followRandomOutputAndResizes() {
    // Every line starts with a name that its bookmark carries, whatever happened in between.
    QRandomGenerator random(604);
    for (int round = 0; round < 40; ++round) {
        TerminalSession session;
        session.resizeTerminal(12, 40);
        int number = 0;
        for (int step = 0; step < 30; ++step) {
            for (int line = random.bounded(6); line > 0; --line) {
                const QByteArray name = 'L' + QByteArray::number(1000 + number++);
                session.feedOutput(name);
                session.marks().add(
                    {session.currentLine().value(), bookmark, {}, QString::fromLatin1(name)});
                session.feedOutput(QByteArray(random.bounded(90), '.') + "\r\n");
            }
            session.resizeTerminal(random.bounded(3, 20), random.bounded(8, 80));
            for (const TerminalMark& each : session.marks().all())
                QVERIFY2(textOf(session, each.line).startsWith(each.name),
                         qPrintable(QStringLiteral("round %1 step %2: %3 is on \"%4\"")
                                        .arg(round)
                                        .arg(step)
                                        .arg(each.name, textOf(session, each.line))));
        }
        // Whole lines stay in the history, so no bookmark is lost.
        QCOMPARE(session.marks().all().size(), number);
    }
}

void TerminalBookmarksTest::loweringTheScrollbackLimitDropsTheMarksOfTheLines() {
    TerminalSession session;
    session.resizeTerminal(10, 40);
    printMarked(session, "old");
    printLines(session, 40);
    printMarked(session, "recent");
    printLines(session, 12);
    session.setScrollbackLimit(20);
    QCOMPARE(session.historyLineCount(), 20);
    QCOMPARE(markedTexts(session), QStringList({"recent"}));
    session.setScrollbackLimit(0);
    QVERIFY(session.marks().all().isEmpty());
}

void TerminalBookmarksTest::clearingRemovesTheMarksOfTheLines() {
    TerminalSession session;
    TerminalView view(session);
    session.resizeTerminal(10, 40);
    printMarked(session, "old");
    printLines(session, 20);
    printMarked(session, "recent");
    view.clearScrollback();
    QCOMPARE(markedTexts(session), QStringList({"recent"}));

    // Reversing the colours redraws the whole screen and leaves its text.
    session.feedOutput("\x1b[?5h\x1b[?5l");
    QCOMPARE(markedTexts(session), QStringList({"recent"}));
    session.feedOutput("\x1b[H\x1b[2J"); // clear
    QVERIFY(session.marks().all().isEmpty());

    printMarked(session, "old");
    printLines(session, 20);
    printMarked(session, "recent");
    session.feedOutput("\x1b[3J");
    QCOMPARE(markedTexts(session), QStringList({"recent"}));
    session.reset();
    QVERIFY(session.marks().all().isEmpty());
}

void TerminalBookmarksTest::clearingFromAnywhereRemovesTheMarksOnTheScreen() {
    TerminalSession session;
    session.resizeTerminal(5, 40);
    printMarked(session, "in the history");
    printLines(session, 6);
    printMarked(session, "on the screen");
    QCOMPARE(markedTexts(session), (QStringList{"in the history", "on the screen"}));

    // Erasing below the cursor, as a shell does to redraw its prompt, keeps the lines above.
    session.feedOutput("\x1b[J");
    QCOMPARE(session.marks().all().size(), 2);
    // The cursor stays under the marked line, and the next text lands on that line.
    session.feedOutput("\x1b[2J");
    session.feedOutput("\x1b[Hnew\r\nnew\r\nnew\r\nnew\r\nnew");
    QCOMPARE(markedTexts(session), QStringList{"in the history"});
}

void TerminalBookmarksTest::jumpsThroughTheWholeScrollback() {
    TerminalSession session;
    TerminalView view(session);
    view.resize(500, 260);
    view.show();
    for (int prompt = 0; prompt < 20; ++prompt) {
        printMarked(session, "prompt " + QByteArray::number(prompt));
        printLines(session, 60);
    }
    const auto topText = [&] { return view.visibleText().section(QLatin1Char('\n'), 0, 0); };
    for (int prompt = 19; prompt >= 0; --prompt) {
        view.jumpToMark(mark, true);
        QCOMPARE(topText(), QStringLiteral("prompt %1").arg(prompt));
    }
    view.jumpToMark(mark, true); // Nothing before the first.
    QCOMPARE(topText(), QStringLiteral("prompt 0"));
    view.jumpToMark(mark, false);
    QCOMPARE(topText(), QStringLiteral("prompt 1"));
    // From where the user scrolled to.
    view.verticalScrollBar()->setValue(61 * 5 + 30);
    view.jumpToMark(mark, true);
    QCOMPARE(topText(), QStringLiteral("prompt 5"));
    view.verticalScrollBar()->setValue(61 * 18 + 30);
    view.jumpToMark(mark, false);
    QCOMPARE(topText(), QStringLiteral("prompt 19"));
    view.jumpToMark(mark, false); // After the last: back to the prompt.
    QCOMPARE(view.verticalScrollBar()->value(), view.verticalScrollBar()->maximum());
}

void TerminalBookmarksTest::jumpsAfterAResize() {
    TerminalSession session;
    TerminalView view(session);
    view.resize(700, 300);
    view.show();
    for (int prompt = 0; prompt < 6; ++prompt) {
        printMarked(session, "prompt " + QByteArray::number(prompt));
        printLines(session, 20, QByteArray(70, 'x'));
    }
    view.resize(320, 420);
    QTRY_VERIFY(session.columns() < 50);
    view.jumpToMark(mark, true);
    for (int prompt = 4; prompt >= 0; --prompt) {
        view.jumpToMark(mark, true);
        QCOMPARE(view.visibleText().section(QLatin1Char('\n'), 0, 0),
                 QStringLiteral("prompt %1").arg(prompt));
    }
}

void TerminalBookmarksTest::selectsBetweenMarks() {
    TerminalSession session;
    TerminalView view(session);
    view.resize(500, 260);
    printMarked(session, "$ one");
    printLines(session, 30, "first");
    printMarked(session, "$ two");
    printLines(session, 2, "second");
    session.feedOutput("$ ");
    view.selectBetweenMarks(); // At the prompt: the last command's output.
    QCOMPARE(view.selectedText(), QStringLiteral("second 0\nsecond 1"));
    view.clearSelection();
    view.jumpToMark(mark, true);
    view.jumpToMark(mark, true);
    view.selectBetweenMarks();
    QCOMPARE(view.selectedText().section(QLatin1Char('\n'), 0, 0), QStringLiteral("first 0"));
    QCOMPARE(view.selectedText().section(QLatin1Char('\n'), -1), QStringLiteral("first 29"));
}

void TerminalBookmarksTest::clearsToThePreviousMark() {
    TerminalSession session;
    TerminalView view(session);
    session.resizeTerminal(10, 40);
    printMarked(session, "$ one");
    printLines(session, 30, "first");
    printMarked(session, "$ two");
    printLines(session, 2, "second");
    session.feedOutput("$ typed");

    view.clearToPreviousMark(); // On the screen.
    int row = session.contentLineCount() - 1;
    while (row > 0 && session.lineText(row).isEmpty())
        --row;
    QCOMPARE(session.lineText(row), QStringLiteral("$ typed"));
    QCOMPARE(session.lineText(row - 1), QStringLiteral("first 29"));
    QCOMPARE(session.cursorPosition().col, 7);
    QCOMPARE(markedTexts(session), QStringList({"$ one"}));

    view.clearToPreviousMark(); // From the history.
    QCOMPARE(session.historyLineCount(), 0);
    QCOMPARE(session.lineText(0), QStringLiteral("$ typed"));
    QCOMPARE(session.cursorPosition().row, 0);
    QVERIFY(session.marks().all().isEmpty());
    session.feedOutput(" more");
    QCOMPARE(session.lineText(0), QStringLiteral("$ typed more"));
    view.clearToPreviousMark(); // Nothing to clear to.
    QCOMPARE(session.lineText(0), QStringLiteral("$ typed more"));
}

void TerminalBookmarksTest::actsOnTheSelectedOrJumpedLine() {
    TerminalSession session;
    TerminalView view(session);
    view.resize(500, 260);
    printMarked(session, "one");
    printLines(session, 40);
    session.feedOutput("prompt");
    view.markLine();
    QCOMPARE(markedTexts(session), QStringList({"one", "prompt"}));
    view.jumpToMark(mark, true);
    view.unmarkLine();
    QCOMPARE(markedTexts(session), QStringList({"prompt"}));
    view.selectAll();
    view.unmarkLine();
    QVERIFY(session.marks().all().isEmpty());
    view.insertBookmark();
    QCOMPARE(markedTexts(session), QStringList({"one"}));
    view.clearSelection();
    session.feedOutput("\x1b[?1049h");
    view.markLine();
    view.insertBookmark();
    QCOMPARE(session.marks().all().size(), 1);
}

void TerminalBookmarksTest::listsBookmarksInTheMenu() {
    TerminalSession session;
    TerminalView view(session);
    view.resize(500, 260);
    QMenu menu;
    addTerminalMarkMenus(&menu, [&view] { return &view; }, true);
    auto* list = menu.findChild<QMenu*>(QStringLiteral("terminalBookmarksMenu"));
    QVERIFY(list != nullptr);
    emit list->aboutToShow();
    QCOMPARE(list->actions().constLast()->text(), QStringLiteral("No Bookmarks"));
    QVERIFY(!list->actions().constLast()->isEnabled());

    session.feedOutput("make && make test");
    view.insertBookmark();
    session.feedOutput("\r\n");
    printLines(session, 40);
    session.feedOutput("later");
    view.insertBookmark(QStringLiteral("Green run"));
    session.feedOutput("\r\n");
    printLines(session, 40);
    emit list->aboutToShow();
    const QList<QAction*> actions = list->actions();
    // The line's own ampersands are not shortcuts.
    QCOMPARE(actions.at(actions.size() - 2)->text(), QStringLiteral("make &&&& make test"));
    QCOMPARE(actions.constLast()->text(), QStringLiteral("Green run"));
    actions.at(actions.size() - 2)->trigger();
    QVERIFY(view.visibleText().startsWith(QStringLiteral("make && make test")));
    actionNamed(menu, QStringLiteral("Jump to Next Bookmark"))->trigger();
    QVERIFY(view.visibleText().startsWith(QStringLiteral("later")));

    QAction* automatic = actionNamed(menu, QStringLiteral("Automatically Mark Prompt Lines"));
    QVERIFY(automatic->isChecked());
    automatic->trigger();
    QVERIFY(!TerminalView::automaticallyMarksPromptLines());
}

void TerminalBookmarksTest::drawsMarksInTheGutter() {
    TerminalSession session;
    TerminalView view(session);
    view.resize(500, 260);
    session.feedOutput("\x1b[?25lprompt");
    const QRect gutter(0, 0, 9, 40);
    const QRect end(350, 0, 140, 40);
    const QImage plain = view.viewport()->grab().toImage();
    view.markLine();
    const QImage marked = view.viewport()->grab().toImage();
    QVERIFY(marked.copy(gutter) != plain.copy(gutter));
    QCOMPARE(marked.copy(end), plain.copy(end));
    view.insertBookmark(QStringLiteral("Green run"));
    const QImage named = view.viewport()->grab().toImage();
    QVERIFY(named.copy(gutter) != marked.copy(gutter));
    QVERIFY(named.copy(end) != plain.copy(end));
    // A line that fills the row keeps its text clear of the name.
    session.feedOutput("\r" + QByteArray(session.columns(), 'x'));
    const QImage full = view.viewport()->grab().toImage();
    view.unmarkLine();
    QCOMPARE(full.copy(end), view.viewport()->grab().toImage().copy(end));
    view.unmarkLine();
    session.feedOutput("\r\x1b[Kprompt");
    QCOMPARE(view.viewport()->grab().toImage(), plain);
}

void TerminalBookmarksTest::returnMarksThePromptLine_data() {
    QTest::addColumn<bool>("wraps");
    QTest::newRow("one row") << false;
    QTest::newRow("prompt longer than a row") << true;
}

void TerminalBookmarksTest::returnMarksThePromptLine() {
#if defined(Q_OS_WIN)
    QSKIP("The prompt of this test is a POSIX shell's.");
#else
    QFETCH(bool, wraps);
    const QTemporaryDir home;
    QVERIFY(home.isValid());
    TerminalTab tab(home.path());
    tab.resize(500, 260);
    tab.show();
    TerminalView* view = tab.view();
    auto* session = tab.findChild<TerminalSession*>();
    QVERIFY(session != nullptr);
    const auto screen = [view] { return view->visibleText(); };
    const int columns = session->columns();
    const QString prompt =
        (wraps ? QString(columns + 10, QLatin1Char('p')) : QStringLiteral("ready")) +
        QStringLiteral("> ");
    const QString shell = home.filePath(QStringLiteral("sh"));
    QVERIFY(writeShell(shell, home.path(), prompt));
    // The tab reads SHELL when the event loop runs, after start() has returned.
    const QByteArray oldShell = qgetenv("SHELL");
    const auto restoreShell = qScopeGuard([&oldShell] {
        if (oldShell.isNull())
            qunsetenv("SHELL");
        else
            qputenv("SHELL", oldShell);
    });
    qputenv("SHELL", QFile::encodeName(shell));
    tab.start();
    QTRY_VERIFY_WITH_TIMEOUT(session->isRunning(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(screen().contains(QLatin1Char('>')), 5000);
    const QString command = QStringLiteral("echo a$((1+1))b");
    QTest::keyClicks(view, command);
    QTRY_VERIFY(screen().contains(QStringLiteral("1+1))b")));
    QTest::keyClick(view, Qt::Key_Return);
    QTRY_VERIFY(screen().contains(QStringLiteral("a2b")));
    QCOMPARE(session->marks().all().size(), 1);
    QCOMPARE(session->marks().all().constFirst().origin, TerminalMarkOrigin::Prompt);
    // The mark is on the first row of the line, also when the cursor was on a later one.
    const QString typed = prompt + command;
    QCOMPARE(markedTexts(*session), QStringList({typed.left(columns)}));
    if (wraps) {
        const int row = session->rowOfLine(session->marks().all().constFirst().line);
        QCOMPARE(session->lineText(row + 1), typed.mid(columns));
    }

    TerminalView::setAutomaticallyMarksPromptLines(false);
    QTest::keyClicks(view, QStringLiteral("echo c$((1+2))d"));
    QTest::keyClick(view, Qt::Key_Return);
    QTRY_VERIFY(screen().contains(QStringLiteral("c3d")));
    QCOMPARE(session->marks().all().size(), 1);
#if defined(Q_OS_MACOS)
    // Command+Up jumps instead of reaching the shell.
    const QString before = screen();
    QTest::keyClick(view, Qt::Key_Up, Qt::ControlModifier | Qt::KeypadModifier);
    view->unmarkLine();
    QVERIFY(session->marks().all().isEmpty());
    QCOMPARE(screen(), before);
#endif
    tab.stop();
#endif
}

void TerminalBookmarksTest::restartingStartsWithoutMarks() {
#if defined(Q_OS_WIN)
    QSKIP("The prompt of this test is a POSIX shell's.");
#else
    const QByteArray oldShell = qgetenv("SHELL");
    qputenv("SHELL", "/bin/sh");
    TerminalSession session;
    TerminalView view(session);
    view.resize(500, 260);
    QVERIFY(session.start(QDir::tempPath()));
    printMarked(session, "old");
    printLines(session, 40);
    view.insertBookmark(QStringLiteral("Green run"));
    view.jumpToMark(mark, true);
    const qint64 oldLine = session.marks().all().constFirst().line;

    QVERIFY(session.restart());
    qputenv("SHELL", oldShell);
    QVERIFY(session.marks().all().isEmpty());
    QVERIFY(view.bookmarks().isEmpty());
    QCOMPARE(session.rowOfLine(oldLine), -1);
    // A new mark goes to the new session's line, not the one jumped to before.
    QTRY_VERIFY_WITH_TIMEOUT(session.isRunning(), 5000);
    session.feedOutput("\r\nnew");
    view.markLine();
    QCOMPARE(markedTexts(session), QStringList({"new"}));
    session.stop();
#endif
}

} // namespace faifocode

QTEST_MAIN(faifocode::TerminalBookmarksTest)
#include "TerminalBookmarksTest.moc"
