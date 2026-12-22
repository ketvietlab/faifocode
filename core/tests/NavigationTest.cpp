#include "TestSymlink.h"
#include "editor/DefinitionPattern.h"
#include "editor/EditorWidget.h"
#include "editor/SymbolExtractor.h"
#include "workspace/FuzzyMatcher.h"
#include "workspace/QuickOpenPopup.h"
#include "workspace/WorkspaceFileIndex.h"

#include <ScintillaMessages.h>

#include "FaifoDialog.h"
#include "ui/MessageDialog.h"
#include <QAbstractButton>
#include <QDir>
#include <QFile>
#include <QLineEdit>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

#include <atomic>

class NavigationTest final : public QObject {
    Q_OBJECT

  private slots:
    void scoresFuzzyMatches();
    void messageDialogKeepsSafeDismissalAndExplicitChoices();
    void numberDialogAcceptsOnlyTheRange();
    void filtersAndActivatesQuickOpenItems();
    void collectsWorkspaceFiles();
    void listsRepositoryFilesByIgnoreRules();
    void extractsCppSymbols();
    void extractsScriptAndMarkdownSymbols();
    void movesCaretToPosition();
    void buildsDefinitionPatterns();
    void readsSymbolsAndFileTokensUnderTheCaret();
    void requestsDefinitionOnModifierClick();
};

void NavigationTest::buildsDefinitionPatterns() {
    const auto matches = [](const QString& pattern, const QString& line) {
        const QRegularExpression expression(pattern);
        return expression.isValid() && expression.match(line).hasMatch();
    };

    const QString cpp =
        faifocode::definitionExpression(QStringLiteral("Widget"), QStringLiteral("c-cpp"));
    QVERIFY(matches(cpp, QStringLiteral("class Widget final : public QWidget {")));
    QVERIFY(!matches(cpp, QStringLiteral("    auto* widget = new Widget(this);")));

    const QString python =
        faifocode::definitionExpression(QStringLiteral("render"), QStringLiteral("python"));
    QVERIFY(matches(python, QStringLiteral("def render(self):")));
    QVERIFY(!matches(python, QStringLiteral("    self.render()")));

    const QString js = faifocode::definitionExpression(QStringLiteral("handler"),
                                                       QStringLiteral("javascript-typescript"));
    QVERIFY(matches(js, QStringLiteral("const handler = (event) => {")));
    QVERIFY(matches(js, QStringLiteral("function handler(event) {")));

    const QString css =
        faifocode::definitionExpression(QStringLiteral("panel"), QStringLiteral("css"));
    QVERIFY(matches(css, QStringLiteral(".panel { color: red; }")));

    // Not a name, so there is nothing to look for.
    QVERIFY(
        faifocode::definitionExpression(QStringLiteral("10"), QStringLiteral("c-cpp")).isEmpty());

    // An unrecognised syntax still finds the shapes other languages use.
    const QString unknown =
        faifocode::definitionExpression(QStringLiteral("helpUrl"), QStringLiteral("generic"));
    QVERIFY(matches(unknown, QStringLiteral("export const helpUrl = 'https://example.com';")));
    QVERIFY(!matches(unknown, QStringLiteral("import { helpUrl } from '../data/help';")));

    // An import without an extension may mean any of several files.
    const QStringList candidates =
        faifocode::fileReferenceCandidates(QStringLiteral("../data/help"));
    QVERIFY(candidates.contains(QStringLiteral("../data/help")));
    QVERIFY(candidates.contains(QStringLiteral("../data/help.ts")));
    QVERIFY(candidates.contains(QStringLiteral("../data/help/index.ts")));
    QVERIFY(faifocode::fileReferenceCandidates(QStringLiteral("helpUrl")).isEmpty());
    // TypeScript projects import the built "./menus.js" from a file that is "./menus.ts".
    QVERIFY(faifocode::fileReferenceCandidates(QStringLiteral("./menus.js"))
                .contains(QStringLiteral("./menus.ts")));

    // The module a name is imported from, so a click follows the import.
    QCOMPARE(faifocode::importedModuleOnLine(QStringLiteral("import { menus } from './menus.js';")),
             QStringLiteral("./menus.js"));
    QCOMPARE(faifocode::importedModuleOnLine(QStringLiteral("const a = require(\"../lib/a\")")),
             QStringLiteral("../lib/a"));
    QCOMPARE(faifocode::importedModuleOnLine(QStringLiteral("#include \"app/main.h\"")),
             QStringLiteral("app/main.h"));
    QCOMPARE(faifocode::importedModuleOnLine(QStringLiteral("from .helpers import render")),
             QStringLiteral("/helpers"));
    QVERIFY(
        faifocode::importedModuleOnLine(QStringLiteral("const menus = buildMenus();")).isEmpty());

    QVERIFY(faifocode::looksLikeFileReference(QStringLiteral("./theme.css")));
    QVERIFY(faifocode::looksLikeFileReference(QStringLiteral("app/main.h")));
    QVERIFY(!faifocode::looksLikeFileReference(QStringLiteral("renderWidget")));
}

void NavigationTest::readsSymbolsAndFileTokensUnderTheCaret() {
    faifocode::EditorWidget editor;
    const QByteArray text = "#include \"app/MainWindow.h\"\nWidget* widget = nullptr;\n";
    editor.setText(text);

    QCOMPARE(editor.wordAtPosition(text.indexOf("Widget*") + 2), QStringLiteral("Widget"));
    QCOMPARE(editor.fileTokenAtPosition(text.indexOf("app/MainWindow.h") + 4),
             QStringLiteral("app/MainWindow.h"));
    // A word is not a file reference, and whitespace has neither.
    QVERIFY(
        !faifocode::looksLikeFileReference(editor.fileTokenAtPosition(text.indexOf("* widget"))));
}

void NavigationTest::requestsDefinitionOnModifierClick() {
    faifocode::EditorWidget editor;
    editor.resize(420, 200);
    editor.setText("Widget* widget = nullptr;\n");
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));

    QSignalSpy spy(&editor, &faifocode::EditorWidget::definitionRequested);
    // Aim at the third character of the word, in the editor's own coordinates.
    const auto messageOf = [](const Scintilla::Message value) {
        return static_cast<unsigned int>(value);
    };
    const QPointF point(
        static_cast<qreal>(editor.send(messageOf(Scintilla::Message::PointXFromPosition), 0, 3)),
        static_cast<qreal>(editor.send(messageOf(Scintilla::Message::PointYFromPosition), 0, 3)) +
            2);
    QMouseEvent plain(QEvent::MouseButtonPress, point, editor.mapToGlobal(point), Qt::LeftButton,
                      Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(editor.viewport(), &plain);
    QCOMPARE(spy.count(), 0);

    QMouseEvent modified(QEvent::MouseButtonPress, point, editor.mapToGlobal(point), Qt::LeftButton,
                         Qt::LeftButton, Qt::ControlModifier);
    QApplication::sendEvent(editor.viewport(), &modified);
    QCOMPARE(spy.count(), 1);
}

void NavigationTest::scoresFuzzyMatches() {
    QCOMPARE(faifocode::fuzzyMatchScore(u"", u"anything"), 0);
    QCOMPARE(faifocode::fuzzyMatchScore(u"xyz", u"MainWindow.cpp"), -1);
    QVERIFY(faifocode::fuzzyMatchScore(u"mwc", u"src/app/MainWindow.cpp") >= 0);
    QVERIFY(faifocode::fuzzyMatchScore(u"mw", u"MainWindow") >
            faifocode::fuzzyMatchScore(u"mw", u"somewhere"));
    QVERIFY(faifocode::fuzzyMatchScore(u"main", u"src/main.cpp") >
            faifocode::fuzzyMatchScore(u"main", u"main/src/other.cpp"));
}

void NavigationTest::filtersAndActivatesQuickOpenItems() {
    QWidget window;
    window.resize(900, 600);
    faifocode::QuickOpenPopup popup(&window);
    window.show();

    popup.open(QStringLiteral("Go to file"),
               {{QStringLiteral("docs/readme.md"), {}, QStringLiteral("readme")},
                {QStringLiteral("src/app/MainWindow.cpp"), {}, QStringLiteral("main")},
                {QStringLiteral("src/editor/EditorWidget.cpp"), QStringLiteral("open"),
                 QStringLiteral("editor")}});
    QCOMPARE(popup.visibleItems().size(), 3);

    auto* queryEdit = popup.findChild<QLineEdit*>();
    QVERIFY(queryEdit != nullptr);
    queryEdit->setText(QStringLiteral("mwin"));
    QCOMPARE(popup.visibleItems().size(), 1);
    QCOMPARE(popup.visibleItems().first().label, QStringLiteral("src/app/MainWindow.cpp"));

    QSignalSpy activated(&popup, &faifocode::QuickOpenPopup::itemActivated);
    QTest::keyClick(queryEdit, Qt::Key_Return);
    QCOMPARE(activated.size(), 1);
    QCOMPARE(activated.first().first().toString(), QStringLiteral("main"));
    QVERIFY(!popup.isVisible());
}

void NavigationTest::collectsWorkspaceFiles() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QDir root(directory.path());
    for (const QString& path :
         {QStringLiteral("a.txt"), QStringLiteral("src/b.cpp"), QStringLiteral("node_modules/x.js"),
          QStringLiteral(".git/config"), QStringLiteral("build/out.o")}) {
        QVERIFY(root.mkpath(QFileInfo(path).path()));
        QFile file(root.filePath(path));
        QVERIFY(file.open(QIODevice::WriteOnly));
    }

    const auto files = faifocode::collectWorkspaceFiles(directory.path());
    QCOMPARE(files.relativePaths,
             QStringList({QStringLiteral("a.txt"), QStringLiteral("src/b.cpp")}));
    QVERIFY(!files.truncated);

    const auto limited = faifocode::collectWorkspaceFiles(directory.path(), 1);
    QCOMPARE(limited.relativePaths.size(), 1);
    QVERIFY(limited.truncated);

    const std::atomic_bool cancelled{true};
    const auto stopped = faifocode::collectWorkspaceFiles(directory.path(), 100, &cancelled);
    QVERIFY(stopped.relativePaths.isEmpty());
    QVERIFY(stopped.truncated);
}

void NavigationTest::listsRepositoryFilesByIgnoreRules() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QDir root(directory.path());
    const auto git = [&root](const QStringList& arguments) {
        QProcess process;
        process.start(QStringLiteral("git"),
                      QStringList{QStringLiteral("-C"), root.path()} + arguments);
        return process.waitForFinished() && process.exitCode() == 0;
    };
    QVERIFY(git({QStringLiteral("init"), QStringLiteral("-q")}));
    for (const QString& path :
         {QStringLiteral(".gitignore"), QStringLiteral("vendor/lib.c"),
          QStringLiteral("src/out/gen.c"), QStringLiteral("cmake-build-debug/big.o"),
          QStringLiteral("notes.txt"), QStringLiteral("gone.txt")}) {
        QVERIFY(root.mkpath(QFileInfo(path).path()));
        QFile file(root.filePath(path));
        QVERIFY(file.open(QIODevice::WriteOnly));
        if (path == QStringLiteral(".gitignore")) {
            file.write("cmake-build-debug/\n");
        }
    }
    QVERIFY(git({QStringLiteral("add"), QStringLiteral(".gitignore"), QStringLiteral("vendor"),
                 QStringLiteral("src"), QStringLiteral("gone.txt")}));
    QVERIFY(QFile::remove(root.filePath(QStringLiteral("gone.txt"))));

    const auto files = faifocode::collectWorkspaceFiles(directory.path());
    // Committed vendor/ and src/out/ are listed, the ignored folder and the deleted file are not,
    // and untracked notes.txt is.
    QCOMPARE(files.relativePaths,
             QStringList({QStringLiteral(".gitignore"), QStringLiteral("notes.txt"),
                          QStringLiteral("src/out/gen.c"), QStringLiteral("vendor/lib.c")}));
    QVERIFY(!files.truncated);
    const auto limited = faifocode::collectWorkspaceFiles(directory.path(), 2);
    QCOMPARE(limited.relativePaths.size(), 2);
    QVERIFY(limited.truncated);
    // A listing cut by size keeps whole names only.
    const auto cut = faifocode::collectWorkspaceFiles(directory.path(), 100, nullptr, 20);
    QVERIFY(cut.truncated);
    QVERIFY(cut.relativePaths.size() < files.relativePaths.size());
    for (const QString& path : cut.relativePaths) {
        QVERIFY(files.relativePaths.contains(path));
    }

    // The index still names src/out/gen.c after src/ became a link out of the workspace.
    QTemporaryDir outside;
    QVERIFY(outside.isValid());
    QVERIFY(QDir(outside.path()).mkpath(QStringLiteral("out")));
    QFile outsideFile(QDir(outside.path()).filePath(QStringLiteral("out/gen.c")));
    QVERIFY(outsideFile.open(QIODevice::WriteOnly));
    outsideFile.close();
    QVERIFY(QDir(root.filePath(QStringLiteral("src"))).removeRecursively());
    const QString linkError =
        faifocode::test::createSymlink(outside.path(), root.filePath(QStringLiteral("src")), true);
    QVERIFY2(linkError.isEmpty(), qPrintable(linkError));
    QVERIFY(QFileInfo(root.filePath(QStringLiteral("src/out/gen.c"))).isFile());
    const auto linked = faifocode::collectWorkspaceFiles(directory.path());
    QVERIFY2(!linked.relativePaths.contains(QStringLiteral("src/out/gen.c")),
             qPrintable(linked.relativePaths.join(u',')));
    QVERIFY(linked.relativePaths.contains(QStringLiteral("vendor/lib.c")));
    // Remove the directory link before its target's QTemporaryDir is destroyed.
    // Qt's recursive cleanup cannot remove a dangling Windows directory link.
    std::error_code unlinkError;
    QVERIFY(std::filesystem::remove(
        QFile(root.filePath(QStringLiteral("src"))).filesystemFileName(), unlinkError));
    QVERIFY2(!unlinkError, unlinkError.message().c_str());
    QVERIFY(QFileInfo(outsideFile.fileName()).isFile());
}

void NavigationTest::extractsCppSymbols() {
    const QByteArray source = "namespace faifocode {\n"
                              "class MainWindow final : public QMainWindow {\n"
                              "enum class Mode { A };\n"
                              "void MainWindow::openFile(const QString& path) {\n"
                              "    if (path.isEmpty()) {\n"
                              "        helper(path);\n"
                              "    }\n"
                              "}\n"
                              "static int helper(int value)\n";
    const auto symbols = faifocode::extractDocumentSymbols(source, QStringLiteral("c-cpp"));

    QStringList names;
    for (const auto& symbol : symbols) {
        names.append(symbol.name);
    }
    QCOMPARE(names, QStringList({QStringLiteral("faifocode"), QStringLiteral("MainWindow"),
                                 QStringLiteral("Mode"), QStringLiteral("MainWindow::openFile"),
                                 QStringLiteral("helper")}));
    QCOMPARE(symbols.at(0).kind, QStringLiteral("namespace"));
    QCOMPARE(symbols.at(2).kind, QStringLiteral("enum"));
    QCOMPARE(symbols.at(3).kind, QStringLiteral("function"));
    QCOMPARE(symbols.at(3).line, 4);
}

void NavigationTest::extractsScriptAndMarkdownSymbols() {
    const auto python = faifocode::extractDocumentSymbols(
        "class Foo:\n    def bar(self):\n        pass\n", QStringLiteral("python"));
    QCOMPARE(python.size(), 2);
    QCOMPARE(python.at(1).name, QStringLiteral("bar"));
    QCOMPARE(python.at(1).kind, QStringLiteral("function"));
    QCOMPARE(python.at(1).depth, 1);

    const auto script = faifocode::extractDocumentSymbols(
        "export const load = async (id) => {\n}\nfunction save() {}\n",
        QStringLiteral("javascript-typescript"));
    QCOMPARE(script.size(), 2);
    QCOMPARE(script.at(0).name, QStringLiteral("load"));
    QCOMPARE(script.at(1).name, QStringLiteral("save"));

    const auto markdown = faifocode::extractDocumentSymbols("# Title\ntext\n## Details\n",
                                                            QStringLiteral("markdown"));
    QCOMPARE(markdown.size(), 2);
    QCOMPARE(markdown.at(1).name, QStringLiteral("Details"));
    QCOMPARE(markdown.at(1).depth, 1);
    QCOMPARE(markdown.at(1).line, 3);

    QVERIFY(faifocode::extractDocumentSymbols("{\"a\": 1}", QStringLiteral("json")).isEmpty());
}

void NavigationTest::movesCaretToPosition() {
    faifocode::EditorWidget editor;
    editor.setText("one\ntwo\nthree");
    editor.setCaretPosition(5);
    QCOMPARE(editor.caretPosition(), 5);
    QCOMPARE(editor.currentLine(), 2);
    editor.setCaretPosition(999);
    QCOMPARE(editor.caretPosition(), 13);
}

QTEST_MAIN(NavigationTest)
#include "NavigationTest.moc"

void NavigationTest::messageDialogKeepsSafeDismissalAndExplicitChoices() {
    QWidget window;
    window.resize(900, 600);
    window.show();
    QTimer::singleShot(0, &window, [&window] {
        if (auto* dialog = window.findChild<faifo::Dialog*>())
            QTest::keyClick(dialog, Qt::Key_Escape);
    });
    QCOMPARE(faifocode::message_dialog::warning(
                 &window, "Unsaved changes", "Keep or discard edits?",
                 QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel),
             QMessageBox::Cancel);
    QTimer::singleShot(0, &window, [&window] {
        auto* dialog = window.findChild<faifo::Dialog*>();
        if (!dialog)
            return;
        for (auto* button : dialog->findChildren<QAbstractButton*>())
            if (button->property("standardButton").toInt() == int(QMessageBox::Discard))
                button->click();
    });
    QCOMPARE(faifocode::message_dialog::warning(&window, "Unsaved changes", "Discard edits?",
                                                QMessageBox::Discard | QMessageBox::Cancel,
                                                QMessageBox::Cancel),
             QMessageBox::Discard);
    QVERIFY(window.findChild<faifo::Dialog*>() == nullptr);
}

void NavigationTest::numberDialogAcceptsOnlyTheRange() {
    QWidget window;
    window.resize(900, 600);
    window.show();
    const auto ask = [&window] {
        return faifocode::message_dialog::number(&window, "Go to Line", "Line number (1–40)", 7, 1,
                                                 40, "Go");
    };
    // Escape cancels; the field starts at the current value.
    QString initial;
    QTimer::singleShot(0, &window, [&window, &initial] {
        auto* field = window.findChild<QLineEdit*>("numberField");
        initial = field ? field->text() : QString();
        QTest::keyClick(window.findChild<faifo::Dialog*>(), Qt::Key_Escape);
    });
    QVERIFY(!ask().has_value());
    QCOMPARE(initial, QStringLiteral("7"));

    // Out of range stays open; Return then submits a valid line.
    bool stayedOpen = false;
    QTimer::singleShot(0, &window, [&window, &stayedOpen] {
        auto* field = window.findChild<QLineEdit*>("numberField");
        field->setText("99");
        QTest::keyClick(field, Qt::Key_Return);
        auto* dialog = window.findChild<faifo::Dialog*>();
        stayedOpen = dialog != nullptr && dialog->isOpen();
        field->setText("12");
        QTest::keyClick(field, Qt::Key_Return);
    });
    QCOMPARE(ask().value_or(-1), 12);
    QVERIFY(stayedOpen);
    QVERIFY(window.findChild<faifo::Dialog*>() == nullptr);

    // Return on the focused button presses it: Go submits, Cancel cancels.
    const auto pressOn = [&window, &ask](const QString& label) {
        QTimer::singleShot(0, &window, [&window, label] {
            window.findChild<QLineEdit*>("numberField")->setText("5");
            auto* dialog = window.findChild<faifo::Dialog*>();
            for (auto* button : dialog->findChildren<QAbstractButton*>())
                if (button->text() == label) {
                    button->setFocus(Qt::TabFocusReason);
                    QTest::keyClick(button, Qt::Key_Return);
                }
            // A dialog that ignored Return would wait forever; Escape ends the case.
            if (dialog->isOpen())
                QTest::keyClick(dialog, Qt::Key_Escape);
        });
        return ask();
    };
    QCOMPARE(pressOn("Go").value_or(-1), 5);
    QVERIFY(!pressOn("Cancel").has_value());
}
