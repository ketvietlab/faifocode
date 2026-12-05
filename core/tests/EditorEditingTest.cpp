#include "editor/EditorWidget.h"
#include "editor/IndentationDetection.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>
#include <ScintillaMessages.h>

namespace {

constexpr unsigned int message(const Scintilla::Message value) {
    return static_cast<unsigned int>(value);
}

void select(ketplus::EditorWidget& editor, const int anchor, const int caret) {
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
};

void EditorEditingTest::togglesBlockComments() {
    ketplus::EditorWidget editor;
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
    ketplus::EditorWidget editor;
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
    ketplus::EditorWidget editor;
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
    ketplus::EditorWidget editor;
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
    ketplus::EditorWidget editor;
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

    const auto detected = ketplus::detectIndentation(text);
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

    ketplus::EditorWidget editor;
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

QTEST_MAIN(EditorEditingTest)
#include "EditorEditingTest.moc"
