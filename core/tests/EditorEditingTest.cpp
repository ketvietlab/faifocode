#include "editor/EditorWidget.h"
#include "editor/IndentationDetection.h"
#include "editor/LineChanges.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>
#include <ScintillaMessages.h>

namespace {

constexpr unsigned int message(const Scintilla::Message value) {
    return static_cast<unsigned int>(value);
}

void select(faifocode::EditorWidget& editor, const int anchor, const int caret) {
    editor.send(message(Scintilla::Message::SetSel), static_cast<uptr_t>(anchor), caret);
}

} // namespace

// The editing commands of EditorWidgetEditing.cpp and how a file's indentation is read.
class EditorEditingTest final : public QObject {
    Q_OBJECT

  private slots:
    void togglesBlockComments();
    void indentsAndOutdentsLines();
    void copiesLinesUpAndDown();
    void insertsLinesAtTheCaretIndentation();
    void preparesTextForSave();
    void detectsIndentation_data();
    void detectsIndentation();
    void appliesDetectedIndentationUntilChosen();
    void comparesLines_data();
    void comparesLines();
    void marksChangedLinesInTheGutter();
};

void EditorEditingTest::togglesBlockComments() {
    faifocode::EditorWidget editor;
    editor.setText("int a = f(x);\n");
    editor.configureLexerForPath(QStringLiteral("sample.cpp"));
    select(editor, 8, 12);
    QVERIFY(editor.toggleBlockComment());
    QCOMPARE(editor.text(), QByteArray("int a = /* f(x) */;\n"));
    QVERIFY(editor.toggleBlockComment());
    QCOMPARE(editor.text(), QByteArray("int a = f(x);\n"));

    // No selection: the caret's line without its indentation.
    editor.setText("  <p>\n");
    editor.configureLexerForPath(QStringLiteral("page.html"));
    select(editor, 3, 3);
    QVERIFY(editor.toggleBlockComment());
    QCOMPARE(editor.text(), QByteArray("  <!-- <p> -->\n"));
    select(editor, 3, 3);
    QVERIFY(editor.toggleBlockComment());
    QCOMPARE(editor.text(), QByteArray("  <p>\n"));

    // Python has no block comment, so its line comment toggles.
    editor.setText("x = 1");
    editor.configureLexerForPath(QStringLiteral("script.py"));
    QVERIFY(editor.toggleBlockComment());
    QCOMPARE(editor.text(), QByteArray("# x = 1"));

    editor.setText("{}");
    editor.configureLexerForPath(QStringLiteral("data.json"));
    QVERIFY(!editor.toggleBlockComment());
}

void EditorEditingTest::indentsAndOutdentsLines() {
    faifocode::EditorWidget editor;
    auto options = editor.viewOptions();
    options.useTabs = false;
    options.tabWidth = 4;
    editor.setViewOptions(options);
    editor.setText("a\n\n   b\nc");
    select(editor, 0, 7);
    editor.indentLines(false);
    // The empty line stays empty; an odd indentation snaps to the next level.
    QCOMPARE(editor.text(), QByteArray("    a\n\n    b\nc"));
    editor.send(message(Scintilla::Message::SelectAll));
    editor.indentLines(true);
    QCOMPARE(editor.text(), QByteArray("a\n\nb\nc"));
    editor.indentLines(true);
    QCOMPARE(editor.text(), QByteArray("a\n\nb\nc"));

    // One undo step brings every line back.
    editor.send(message(Scintilla::Message::SelectAll));
    editor.indentLines(false);
    editor.undoEdit();
    QCOMPARE(editor.text(), QByteArray("a\n\nb\nc"));

    options.useTabs = true;
    editor.setViewOptions(options);
    select(editor, 0, 0);
    editor.indentLines(false);
    QCOMPARE(editor.text(), QByteArray("\ta\n\nb\nc"));
}

void EditorEditingTest::copiesLinesUpAndDown() {
    faifocode::EditorWidget editor;
    editor.setText("one\ntwo\nthree");
    select(editor, 5, 5); // in "two"
    editor.copyLines(true);
    QCOMPARE(editor.text(), QByteArray("one\ntwo\ntwo\nthree"));
    QCOMPARE(editor.caretPosition(), sptr_t(9)); // the same column of the copy below
    editor.copyLines(false);
    QCOMPARE(editor.text(), QByteArray("one\ntwo\ntwo\ntwo\nthree"));
    QCOMPARE(editor.caretPosition(), sptr_t(9)); // stays on the upper of the two

    editor.setText("a\nb\nc");
    select(editor, 0, 3); // "a" and "b"
    editor.copyLines(true);
    QCOMPARE(editor.text(), QByteArray("a\nb\na\nb\nc"));
    QCOMPARE(editor.selectedText(), QStringLiteral("a\nb"));
    QCOMPARE(editor.caretPosition(), sptr_t(7));
}

void EditorEditingTest::insertsLinesAtTheCaretIndentation() {
    faifocode::EditorWidget editor;
    editor.setText("if (x) {\n    call();\n}");
    select(editor, 14, 14); // inside "call"
    editor.insertLine(false);
    QCOMPARE(editor.text(), QByteArray("if (x) {\n    call();\n    \n}"));
    QCOMPARE(editor.caretPosition(), sptr_t(25));
    select(editor, 14, 14);
    editor.insertLine(true);
    QCOMPARE(editor.text(), QByteArray("if (x) {\n    \n    call();\n    \n}"));
    QCOMPARE(editor.caretPosition(), sptr_t(13));
    editor.undoEdit();
    QCOMPARE(editor.text(), QByteArray("if (x) {\n    call();\n    \n}"));
}

void EditorEditingTest::preparesTextForSave() {
    faifocode::EditorWidget editor;
    editor.setText("a  \n\tb\t\nc");
    editor.configureLexerForPath(QStringLiteral("notes.txt"));
    editor.prepareForSave(false, false);
    QCOMPARE(editor.text(), QByteArray("a  \n\tb\t\nc"));
    editor.prepareForSave(true, true);
    QCOMPARE(editor.text(), QByteArray("a\n\tb\nc\n"));
    // Already ends with a line break: nothing is added.
    editor.prepareForSave(true, true);
    QCOMPARE(editor.text(), QByteArray("a\n\tb\nc\n"));

    // Two trailing spaces are a line break in Markdown.
    editor.setText("line  \nnext");
    editor.configureLexerForPath(QStringLiteral("README.md"));
    editor.prepareForSave(true, true);
    QCOMPARE(editor.text(), QByteArray("line  \nnext\n"));

    // A CRLF file keeps its line breaks.
    editor.setText("x\r\ny");
    editor.prepareForSave(false, true);
    QCOMPARE(editor.text(), QByteArray("x\r\ny\r\n"));

    // An empty file stays empty.
    editor.setText({});
    editor.prepareForSave(true, true);
    QCOMPARE(editor.text(), QByteArray());
}

void EditorEditingTest::detectsIndentation_data() {
    QTest::addColumn<QByteArray>("text");
    QTest::addColumn<bool>("found");
    QTest::addColumn<bool>("useTabs");
    QTest::addColumn<int>("width");

    QTest::newRow("two spaces") << QByteArray("a:\n  b:\n    c\n  d\ne\n") << true << false << 2;
    QTest::newRow("four spaces") << QByteArray("def f():\n    if x:\n        y()\n    return 1\n")
                                 << true << false << 4;
    QTest::newRow("tabs") << QByteArray("int f() {\n\treturn 1;\n\t}\n\tx\n") << true << true << 0;
    QTest::newRow("no indentation") << QByteArray("a\nb\n\nc\n") << false << false << 0;
    // A block comment's ` *` lines and one-space alignment do not decide the width.
    QTest::newRow("comment stars")
        << QByteArray("/**\n * doc\n */\nvoid f() {\n    g();\n    h();\n}\n") << true << false
        << 4;
}

void EditorEditingTest::detectsIndentation() {
    QFETCH(QByteArray, text);
    QFETCH(bool, found);
    QFETCH(bool, useTabs);
    QFETCH(int, width);

    const auto detected = faifocode::detectIndentation(text);
    QCOMPARE(detected.has_value(), found);
    if (detected) {
        QCOMPARE(detected->useTabs, useTabs);
        QCOMPARE(detected->width, width);
    }
}

void EditorEditingTest::appliesDetectedIndentationUntilChosen() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("config.yaml"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("a:\n  b:\n    c: 1\n  d: 2\n");
    file.close();

    faifocode::EditorWidget editor;
    auto options = editor.viewOptions();
    options.useTabs = true;
    options.tabWidth = 8;
    editor.setViewOptions(options);
    QVERIFY(editor.loadFile(path).ok);
    QVERIFY(editor.detectedIndentation().has_value());
    QCOMPARE(editor.send(message(Scintilla::Message::GetUseTabs)), sptr_t(0));
    QCOMPARE(editor.send(message(Scintilla::Message::GetTabWidth)), sptr_t(2));

    // Another view option keeps what the file showed.
    options.wordWrap = !options.wordWrap;
    editor.setViewOptions(options);
    QCOMPARE(editor.send(message(Scintilla::Message::GetTabWidth)), sptr_t(2));

    // Choosing a width is explicit and wins.
    options.tabWidth = 4;
    editor.setViewOptions(options);
    QVERIFY(!editor.detectedIndentation().has_value());
    QCOMPARE(editor.send(message(Scintilla::Message::GetUseTabs)), sptr_t(1));
    QCOMPARE(editor.send(message(Scintilla::Message::GetTabWidth)), sptr_t(4));

    QVERIFY(editor.loadFile(path).ok);
    QCOMPARE(editor.send(message(Scintilla::Message::GetTabWidth)), sptr_t(2));
    editor.useConfiguredIndentation();
    QCOMPARE(editor.send(message(Scintilla::Message::GetTabWidth)), sptr_t(4));
}

using Kind = faifocode::LineChange::Kind;
using Changes = std::vector<faifocode::LineChange>;
Q_DECLARE_METATYPE(Changes)

void EditorEditingTest::comparesLines_data() {
    QTest::addColumn<QByteArray>("base");
    QTest::addColumn<QByteArray>("current");
    QTest::addColumn<Changes>("expected");

    QTest::newRow("same") << QByteArray("a\nb\n") << QByteArray("a\nb\n") << Changes{};
    QTest::newRow("line endings") << QByteArray("a\r\nb\r\n") << QByteArray("a\nb\n") << Changes{};
    QTest::newRow("added") << QByteArray("a\nd\n") << QByteArray("a\nb\nc\nd\n")
                           << Changes{{Kind::Added, 1, 2}};
    QTest::newRow("modified") << QByteArray("a\nb\nc\n") << QByteArray("a\nB\nc\n")
                              << Changes{{Kind::Modified, 1, 1}};
    // The line that now follows the removed ones carries the mark.
    QTest::newRow("deleted") << QByteArray("a\nb\nc\nd") << QByteArray("a\nd")
                             << Changes{{Kind::Deleted, 1, 0}};
    QTest::newRow("deleted at end")
        << QByteArray("a\nb\nc") << QByteArray("a") << Changes{{Kind::Deleted, 0, 0}};
    QTest::newRow("new file") << QByteArray() << QByteArray("x\ny\n")
                              << Changes{{Kind::Added, 0, 2}};
    QTest::newRow("several") << QByteArray("1\n2\n3\n4\n5\n6\n") << QByteArray("0\n1\n2\nX\n4\n6\n")
                             << Changes{{Kind::Added, 0, 1},
                                        {Kind::Modified, 3, 1},
                                        {Kind::Deleted, 5, 0}};
}

void EditorEditingTest::comparesLines() {
    QFETCH(QByteArray, base);
    QFETCH(QByteArray, current);
    QFETCH(Changes, expected);
    QCOMPARE(faifocode::compareLines(base, current), expected);
}

void EditorEditingTest::marksChangedLinesInTheGutter() {
    // More edits than the comparison follows: the differing middle is one modified run.
    QByteArray base;
    QByteArray current;
    for (int line = 0; line < 2000; ++line) {
        base += QByteArray::number(line) + '\n';
        current += (line % 2 == 0 ? QByteArray("changed ") : QByteArray()) +
                   QByteArray::number(line) + '\n';
    }
    const auto large = faifocode::compareLines(base, current);
    QCOMPARE(large.size(), std::size_t(1));
    QCOMPARE(large.front(), (faifocode::LineChange{Kind::Modified, 0, 1999}));

    faifocode::EditorWidget editor;
    editor.setText("a\nb\nc\n");
    editor.setChangeBase(QByteArray("a\nb\nc\n"));
    QVERIFY(editor.lineChanges().empty());
    const auto markers = [&editor](const int line) {
        return editor.send(message(Scintilla::Message::MarkerGet), static_cast<uptr_t>(line));
    };
    QCOMPARE(markers(1), sptr_t(0));

    // Typing compares again once it pauses.
    editor.send(message(Scintilla::Message::InsertText), 2, reinterpret_cast<sptr_t>("B"));
    QTRY_COMPARE(editor.lineChanges(), (Changes{{Kind::Modified, 1, 1}}));
    QVERIFY(markers(1) != 0);
    QCOMPARE(markers(0), sptr_t(0));

    editor.setChangeBase(std::nullopt);
    QVERIFY(editor.lineChanges().empty());
    QCOMPARE(markers(1), sptr_t(0));
}

QTEST_MAIN(EditorEditingTest)
#include "EditorEditingTest.moc"
