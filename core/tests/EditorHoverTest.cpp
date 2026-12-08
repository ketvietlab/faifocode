#include "editor/EditorHover.h"
#include "editor/EditorWidget.h"

#include "FaifoHoverCard.h"

#include <ScintillaMessages.h>
#include <faifocode/syntax/Lexers.h>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using namespace faifocode;

namespace {

const QByteArray source = "/**\n"
                          " * Greets someone.\n"
                          " * @param name who to greet\n"
                          " */\n"
                          "function greet(name: string, times = 1): string {\n"
                          "    return name.repeat(times);\n"
                          "}\n"
                          "const total: number = 3;\n"
                          "console.log(greet(\"x\", total));\n";

qint64 offsetOf(const QByteArray& text, const char* needle, int from = 0) {
    const qint64 index = text.indexOf(needle, from);
    return index < 0 ? -1 : index + 1; // inside the name, not at its start
}

unsigned int message(Scintilla::Message value) { return static_cast<unsigned int>(value); }

} // namespace

class EditorHoverTest final : public QObject {
    Q_OBJECT

  private:
    QTemporaryDir directory_;

    QString writeSource(const QString& name, const QByteArray& text) {
        const QString path = QDir(directory_.path()).filePath(name);
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(text) != text.size())
            return {};
        return path;
    }

  private slots:
    void initTestCase() {
        // Declarations of other files go to a store of this test, not the user's.
        qputenv("FAIFOCODE_DECLARATION_STORE",
                QDir(directory_.path()).filePath(QStringLiteral("declarations.sqlite")).toUtf8());
    }

    void importsShowWhatTheOtherFileDeclares() {
        QDir(directory_.path()).mkpath(QStringLiteral("lib"));
        QVERIFY(!writeSource(QStringLiteral("lib/math.ts"),
                             "/** Doubles a number. */\n"
                             "export function twice(value: number): number {\n"
                             "    return value * 2;\n}\n")
                     .isEmpty());
        const QByteArray text = "import { twice } from './lib/math.js';\n"
                                "import * as math from './lib/math';\n"
                                "twice(math.twice(1));\n";
        EditorWidget editor;
        QVERIFY(editor.loadFile(writeSource(QStringLiteral("uses.ts"), text)).ok);
        auto* hover = editor.findChild<EditorHover*>();
        auto content = hover->contentAt(offsetOf(text, "twice(math"));
        QVERIFY(content);
        QCOMPARE(content->code, QStringLiteral("function twice(value: number): number"));
        QCOMPARE(content->markdown, QStringLiteral("Doubles a number."));
        QCOMPARE(content->footer, QStringLiteral("lib/math.ts"));
        content = hover->contentAt(offsetOf(text, "twice(1"));
        QVERIFY(content);
        QCOMPARE(content->code, QStringLiteral("function twice(value: number): number"));
        content = hover->contentAt(offsetOf(text, "math.twice"));
        QVERIFY(content);
        QCOMPARE(content->code, QStringLiteral("module \"./lib/math\""));
    }

    void parametersAndDeclarationsReadFromTheBuffer() {
        EditorWidget editor;
        QVERIFY(editor.loadFile(writeSource(QStringLiteral("greet.ts"), source)).ok);
        auto* hover = editor.findChild<EditorHover*>();
        QVERIFY(hover);

        auto content = hover->contentAt(offsetOf(source, "name.repeat"));
        QVERIFY(content);
        QCOMPARE(content->code, QStringLiteral("(parameter) name: string"));
        QCOMPARE(content->markdown, QStringLiteral("who to greet"));
        QCOMPARE(content->language, QStringLiteral("typescript"));

        content = hover->contentAt(offsetOf(source, "greet(\"x\""));
        QVERIFY(content);
        QCOMPARE(content->code, QStringLiteral("function greet(name: string, times = 1): string"));
        QVERIFY(content->markdown.startsWith(QStringLiteral("Greets someone.")));

        content = hover->contentAt(offsetOf(source, "total))"));
        QVERIFY(content);
        QCOMPARE(content->code, QStringLiteral("const total: number = 3"));

        // `console` is not defined in the file; `repeat` is a property.
        QVERIFY(!hover->contentAt(offsetOf(source, "console")));
        QVERIFY(!hover->contentAt(offsetOf(source, "repeat")));
    }

    void importsThatCannotBeFollowedHaveNoCard() {
        const QByteArray text = "import { readFile } from \"node:fs\";\n"
                                "readFile(\"a\");\n";
        EditorWidget editor;
        QVERIFY(editor.loadFile(writeSource(QStringLiteral("imports.ts"), text)).ok);
        auto* hover = editor.findChild<EditorHover*>();
        // Not the import statement again: it is on screen already.
        QVERIFY(!hover->contentAt(offsetOf(text, "readFile(\"a")));
        QVERIFY(!hover->contentAt(offsetOf(text, "readFile }")));
    }

    void hoverFollowsUnsavedEdits() {
        EditorWidget editor;
        QVERIFY(editor.loadFile(writeSource(QStringLiteral("edit.ts"), source)).ok);
        auto* hover = editor.findChild<EditorHover*>();
        QByteArray edited = source;
        edited.replace("name: string", "name: number");
        editor.replaceAllText(edited);
        const auto content = hover->contentAt(offsetOf(edited, "name.repeat"));
        QVERIFY(content);
        QCOMPARE(content->code, QStringLiteral("(parameter) name: number"));
    }

    void parametersHaveTheirOwnStyle() {
        EditorWidget editor;
        QVERIFY(editor.loadFile(writeSource(QStringLiteral("style.ts"), source)).ok);
        editor.send(message(Scintilla::Message::Colourise), 0, -1);
        const auto styleAt = [&](qint64 position) {
            return int(editor.send(message(Scintilla::Message::GetStyleAt),
                                   static_cast<uptr_t>(position)));
        };
        QCOMPARE(styleAt(offsetOf(source, "name.repeat")),
                 ketplus::syntax::identifierStyle::parameter);
        QCOMPARE(styleAt(offsetOf(source, "times);")), ketplus::syntax::identifierStyle::parameter);
        QVERIFY(styleAt(offsetOf(source, "total))")) !=
                ketplus::syntax::identifierStyle::parameter);
    }

    void otherLanguagesHaveNoTree() {
        EditorWidget editor;
        QVERIFY(
            editor.loadFile(writeSource(QStringLiteral("notes.py"), "def f(a):\n    return a\n"))
                .ok);
        auto* hover = editor.findChild<EditorHover*>();
        QVERIFY(!hover->contentAt(18));
    }

    void cardShowsTheHover() {
        EditorWidget editor;
        editor.resize(800, 400);
        QVERIFY(editor.loadFile(writeSource(QStringLiteral("card.ts"), source)).ok);
        editor.show();
        QVERIFY(QTest::qWaitForWindowExposed(&editor));
        auto* hover = editor.findChild<EditorHover*>();
        hover->hoverAt(offsetOf(source, "name.repeat"));
        QVERIFY(hover->card());
        QTRY_VERIFY(hover->card()->isVisible());
        QCOMPARE(hover->card()->code(), QStringLiteral("(parameter) name: string"));
        QCOMPARE(hover->card()->markdown(), QStringLiteral("who to greet"));
        // Below the name, inside the window.
        QVERIFY(hover->card()->geometry().top() >= hover->card()->target().top());
        hover->card()->dismiss();
        QVERIFY(!hover->card()->isVisible());
    }

    void lookupTimeOnALargeBuffer() {
        // Not a benchmark: guards against a hover that blocks the UI for long.
        QByteArray large;
        for (int i = 0; i < 4000; ++i)
            large += "function f" + QByteArray::number(i) +
                     "(a: number, b = " + QByteArray::number(i) +
                     "): number {\n    return a + b;\n}\n";
        EditorWidget editor;
        QVERIFY(editor.loadFile(writeSource(QStringLiteral("large.ts"), large)).ok);
        auto* hover = editor.findChild<EditorHover*>();
        const qint64 position = large.lastIndexOf("a + b") + 1;
        QElapsedTimer timer;
        timer.start();
        QVERIFY(hover->contentAt(position));
        const qint64 first = timer.restart();
        QVERIFY(hover->contentAt(position));
        const qint64 second = timer.elapsed();
        qInfo("large buffer: %lld bytes, first hover %lld ms, next %lld ms", qint64(large.size()),
              first, second);
        QVERIFY(first < 2000);
    }
};

QTEST_MAIN(EditorHoverTest)
#include "EditorHoverTest.moc"
