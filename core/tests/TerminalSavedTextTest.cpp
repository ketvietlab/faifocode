// What Resume (#613) saves of a terminal, and how it prints it again: text only.
#include "terminal/TerminalSession.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTest>

using namespace faifocode;

namespace {

constexpr qsizetype plenty = 1024 * 1024;

const QString divider = QStringLiteral("---- Session restored ----");

QByteArray numbered(const int count) {
    QByteArray output;
    for (int index = 0; index < count; ++index)
        output += "line " + QByteArray::number(index) + "\r\n";
    return output;
}

QStringList allLines(const TerminalSession& session) {
    QStringList lines;
    for (int row = 0; row < session.contentLineCount(); ++row)
        lines.append(session.lineText(row));
    while (!lines.isEmpty() && lines.constLast().isEmpty())
        lines.removeLast();
    return lines;
}

} // namespace

class TerminalSavedTextTest final : public QObject {
    Q_OBJECT

  private slots:
    void savesPlainText() {
        TerminalSession session;
        session.resizeTerminal(4, 40);
        session.feedOutput("\x1b[1;31mred\x1b[0m  \x07\r\n\xe4\xbd\xa0\xe5\xa5\xbd e\xcc\x81\r\n");
        session.feedOutput(numbered(6));
        const TerminalText saved = session.savedText(plenty);
        QCOMPARE(saved.lines.size(), 8);
        QCOMPARE(saved.lines.at(0), QStringLiteral("red"));
        QCOMPARE(saved.lines.at(1), QString::fromUtf8("\xe4\xbd\xa0\xe5\xa5\xbd e\xcc\x81"));
        QCOMPARE(saved.lines.at(7), QStringLiteral("line 5"));
        QVERIFY(TerminalSession().savedText(plenty).lines.isEmpty());
    }

    void savesTheShellBehindAFullScreenProgram() {
        TerminalSession session;
        session.resizeTerminal(5, 40);
        session.feedOutput(numbered(7));
        const QStringList before = session.savedText(plenty).lines;
        session.feedOutput("\x1b[?1049h\x1b[2J\x1b[Hthe editor");
        QVERIFY(session.alternateScreen());
        QCOMPARE(session.savedText(plenty).lines, before);
        QCOMPARE(session.lineText(0), QStringLiteral("the editor"));
    }

    void leavesHiddenTextOut() {
        TerminalSession session;
        session.feedOutput("code: \x1b[8msecret\x1b[28m done\r\n");
        QCOMPARE(session.savedText(plenty).lines.constFirst(), QStringLiteral("code:        done"));
    }

    void keepsTheNewestLinesWithinTheLimit() {
        TerminalSession session;
        session.resizeTerminal(10, 40);
        for (int index = 0; index < 3000; ++index) {
            session.marks().add({session.currentLine().value(), TerminalMarkKind::Bookmark,
                                 TerminalMarkOrigin::User, QStringLiteral("\"%1\"").arg(index)});
            session.feedOutput("\"\\ " + QByteArray::number(index) + "\r\n");
        }
        constexpr qsizetype limit = 20'000;
        const TerminalText saved = session.savedText(limit);
        QVERIFY(saved.lines.size() > 500 && saved.lines.size() < 3000);
        QCOMPARE(saved.lines.constLast(), QStringLiteral("\"\\ 2999"));
        const auto size = [](const QJsonArray& array) {
            return QJsonDocument(array).toJson(QJsonDocument::Compact).size();
        };
        QVERIFY(size(QJsonArray::fromStringList(saved.lines)) + size(saved.marks) <= limit + 4);
        QVERIFY(!saved.marks.isEmpty());
        // The marks that are left still name their own lines.
        const QJsonObject mark = saved.marks.last().toObject();
        QCOMPARE(saved.lines.at(mark.value(QStringLiteral("row")).toInt()),
                 QStringLiteral("\"\\ 2999"));
    }

    void printsOnlyText() {
        TerminalSession session;
        const QSignalSpy titles(&session, &TerminalSession::titleChanged);
        const QSignalSpy finished(&session, &TerminalSession::commandFinished);
        const QSignalSpy sent(&session, &TerminalSession::inputGenerated);
        const QSignalSpy bells(&session, &TerminalSession::bellRequested);
        const TerminalText edited{
            {QStringLiteral("\x1b]0;title\x07\x1b[31mred\x1b[c\x1b[6n"),
             QStringLiteral("\x1b]133;C\x07"
                            "a\nb\x7f"),
             QStringLiteral("\x1b]133;D;0\x07") + QChar(0x9b) + QStringLiteral("2J")},
            {}};
        session.restoreText(edited, divider);
        QCOMPARE(allLines(session),
                 (QStringList{QStringLiteral("]0;title[31mred[c[6n"), QStringLiteral("]133;Cab"),
                              QStringLiteral("]133;D;02J"), divider}));
        QCOMPARE(titles.size() + finished.size() + sent.size() + bells.size(), 0);
        QVERIFY(session.commands().isEmpty());
        // The shell's own marks count from below the divider.
        session.feedOutput("\x1b]133;A\x07$ \x1b]133;B\x07ls\r\n\x1b]133;C\x07x\r\n"
                           "\x1b]133;D;0\x07");
        QCOMPARE(finished.size(), 1);
        QCOMPARE(session.commands().size(), 1);
        QCOMPARE(session.commands().constFirst().promptRow, 4);
    }

    void movesMarksWithLinesThatWrap() {
        TerminalSession wide;
        wide.resizeTerminal(6, 90);
        for (const char letter : {'a', 'b', 'c'}) {
            if (letter == 'c')
                wide.marks().add({wide.currentLine().value(), TerminalMarkKind::Bookmark,
                                  TerminalMarkOrigin::User, QStringLiteral("here")});
            wide.feedOutput(QByteArray(70, letter) + "\r\n");
        }
        wide.feedOutput(numbered(20));
        const TerminalText saved = wide.savedText(plenty);

        TerminalSession narrow;
        narrow.resizeTerminal(6, 30);
        narrow.restoreText(saved, divider);
        const QList<TerminalMark>& marks = narrow.marks().all();
        QCOMPARE(marks.size(), 1);
        QCOMPARE(marks.constFirst().name, QStringLiteral("here"));
        const int row = narrow.rowOfLine(marks.constFirst().line);
        QCOMPARE(row, 6);
        QCOMPARE(narrow.lineText(row), QString(30, QLatin1Char('c')));
        QCOMPARE(narrow.lineText(row - 1), QString(10, QLatin1Char('b')));

        // Only as many lines as the profile keeps.
        TerminalSession little;
        little.resizeTerminal(6, 90);
        little.setScrollbackLimit(5);
        little.restoreText(saved, divider);
        QCOMPARE(little.historyLineCount(), 5);
        QVERIFY(little.marks().all().isEmpty());
        QVERIFY(allLines(little).contains(divider));
    }

    void savesAgainWhatItPrinted() {
        TerminalSession session;
        session.feedOutput(numbered(60));
        const TerminalText saved = session.savedText(plenty);
        TerminalSession next;
        next.restoreText(saved, divider);
        QCOMPARE(next.savedText(plenty).lines, saved.lines + QStringList{divider});
        // Nothing saved prints nothing, also no divider.
        TerminalSession empty;
        empty.restoreText({}, divider);
        QVERIFY(allLines(empty).isEmpty());
    }

    void saysWhenLinesAreDeleted() {
        TerminalSession session;
        session.resizeTerminal(4, 40);
        const QSignalSpy cleared(&session, &TerminalSession::scrollbackCleared);
        session.feedOutput(numbered(20));
        QCOMPARE(cleared.size(), 0);
        session.feedOutput("\x1b[H\x1b[2J\x1b[3"); // As clear(1), cut by the end of a read.
        QCOMPARE(cleared.size(), 0);
        session.feedOutput("J");
        QCOMPARE(cleared.size(), 1);
        QCOMPARE(session.historyLineCount(), 0);
        session.clearScrollback(); // There is none, but a saved copy may have some.
        QCOMPARE(cleared.size(), 2);
        session.feedOutput(numbered(2));
        session.marks().add({.line = session.lineAt(0), .name = {}});
        QVERIFY(session.removeLinesBeforeCursor(session.lineAt(0)));
        QCOMPARE(cleared.size(), 3);
        session.reset();
        QCOMPARE(cleared.size(), 4);
    }

    void countsChanges() {
        TerminalSession session;
        quint64 last = session.textRevision();
        const auto changed = [&] { return std::exchange(last, session.textRevision()) != last; };
        QVERIFY(!changed());
        session.feedOutput("text\r\n");
        QVERIFY(changed());
        session.marks().add({.line = session.lineAt(0), .name = {}});
        QVERIFY(changed());
        session.clearScrollback();
        QVERIFY(changed());
        QVERIFY(!changed());
    }
};

QTEST_GUILESS_MAIN(TerminalSavedTextTest)
#include "TerminalSavedTextTest.moc"
