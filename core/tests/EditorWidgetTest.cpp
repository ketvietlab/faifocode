#include "editor/EditorWidget.h"
#include "FaifoAppearance.h"
#include "FaifoChrome.h"
#include "editor/EditorSplitPane.h"
#include "ui/Theme.h"

#include <QColor>
#include <QContextMenuEvent>
#include <QElapsedTimer>
#include <QFile>
#include <QSettings>
#include <QSignalSpy>
#include <QTabBar>
#include <QTemporaryDir>
#include <QtTest>
#include <SciLexer.h>
#include <Scintilla.h>
#include <ScintillaMessages.h>

namespace {

constexpr unsigned int message(const Scintilla::Message value) {
    return static_cast<unsigned int>(value);
}

int scintillaColor(const QString& value) {
    const QColor color(value);
    return color.red() | (color.green() << 8) | (color.blue() << 16);
}

} // namespace

class EditorWidgetTest final : public QObject {
    Q_OBJECT

  private slots:
    void editsThroughClipboardAndHistory();
    void scrollsALongLineSidewaysQuickly();
    void findsForwardBackwardAndWraps();
    void replacesMatchesAsOneUndoStep();
    void matchesEditorTypography();
    void breadcrumbReservesSpaceWithoutChangingTheDocument();
    void breadcrumbKeepsTheFirstLinesPainted();
    void appliesCustomTypography();
    void persistsEditorSettings();
    void emitsContextMenuRequest();
    void selectsSyntaxFromPath_data();
    void selectsSyntaxFromPath();
    void highlightsGenericCode();
    void highlightsPopularLanguages_data();
    void highlightsPopularLanguages();
    void revealsFoldArrowsOnMarginHover();
    void colorsCssInsideHtmlStyleBlocks();
    void splitPaneSwitchesBetweenSources();
    void splitPaneFollowsAReloadIntoLargeFileMode();
    void colorsYamlRolesDistinctly();
    void usesLargeFileModeAtThreshold();
    void hibernatesAndRestoresCleanFiles();
    void keepsDirtyFilesResident();
    void defersThemeChanges();
    void editsLinesAsUndoableSteps();
    void sortsAndTrimsLines();
    void togglesLineComments();
    void findsAndReplacesWithRegex();
    void limitsReplaceToSelection();
    void highlightsAllMatches();
    void navigatesLinesAndBookmarks();
    void jumpsToMatchingBrace();
    void autoClosesBracketsAndIndents();
    void appliesViewOptions();
    void persistsViewOptions();
    void sharesDocumentBetweenViews();
    void appliesZoom();
    void addsNextOccurrencesAsCursors();
    void addsCursorsVerticallyAndSplitsLines();
    void suggestsWordsFromDocument();
};

void EditorWidgetTest::editsThroughClipboardAndHistory() {
    faifocode::EditorWidget editor;
    editor.setText("FaifoCode");

    editor.selectAllText();
    QVERIFY(editor.hasSelection());
    editor.cutSelection();
    QCOMPARE(editor.text(), QByteArray());

    editor.pasteClipboard();
    QCOMPARE(editor.text(), QByteArray("FaifoCode"));
    QVERIFY(editor.canUndoEdit());
    editor.undoEdit();
    QCOMPARE(editor.text(), QByteArray());
    QVERIFY(editor.canRedoEdit());
    editor.redoEdit();
    QCOMPARE(editor.text(), QByteArray("FaifoCode"));

    editor.selectAllText();
    editor.copySelection();
    editor.deleteSelection();
    QCOMPARE(editor.text(), QByteArray());
    editor.pasteClipboard();
    QCOMPARE(editor.text(), QByteArray("FaifoCode"));
}

void EditorWidgetTest::findsForwardBackwardAndWraps() {
    faifocode::EditorWidget editor;
    editor.setText("one TWO one");

    auto result = editor.findText(QStringLiteral("one"), false, true, true);
    QVERIFY(result.found);
    QVERIFY(!result.wrapped);
    QCOMPARE(editor.selectedText(), QStringLiteral("one"));

    result = editor.findText(QStringLiteral("one"), false, true, true);
    QVERIFY(result.found);
    QVERIFY(!result.wrapped);

    result = editor.findText(QStringLiteral("one"), false, true, true);
    QVERIFY(result.found);
    QVERIFY(result.wrapped);

    result = editor.findText(QStringLiteral("two"), false, true, true);
    QVERIFY(!result.found);
    result = editor.findText(QStringLiteral("two"), false, false, true);
    QVERIFY(result.found);
    QCOMPARE(editor.selectedText(), QStringLiteral("TWO"));

    result = editor.findText(QStringLiteral("one"), true, true, true);
    QVERIFY(result.found);
}

void EditorWidgetTest::replacesMatchesAsOneUndoStep() {
    faifocode::EditorWidget editor;
    editor.setText("cat scatter cat CAT");

    QCOMPARE(editor.replaceAll(QStringLiteral("cat"), QStringLiteral("dog"), false, true), 3);
    QCOMPARE(editor.text(), QByteArray("dog scatter dog dog"));

    editor.undoEdit();
    QCOMPARE(editor.text(), QByteArray("cat scatter cat CAT"));

    QVERIFY(editor.findText(QStringLiteral("cat"), false, true, true).found);
    QVERIFY(editor.replaceSelection(QStringLiteral("cat"), QStringLiteral("fox"), true, true));
    QCOMPARE(editor.text(), QByteArray("cat scatter fox CAT"));
}

void EditorWidgetTest::breadcrumbReservesSpaceWithoutChangingTheDocument() {
    faifocode::EditorWidget editor;
    editor.resize(640, 400);
    editor.setText("const value = 1;\n");
    const auto before = editor.text();
    editor.setBreadcrumbPath(QStringLiteral("src/app.cpp"));
    editor.show();
    auto* breadcrumb = editor.findChild<faifo::Breadcrumb*>(QStringLiteral("editorBreadcrumb"));
    QVERIFY(breadcrumb);
    QCOMPARE(breadcrumb->path(), QStringList({"src", "app.cpp"}));
    for (qreal zoom : {1.0, 1.25, 1.0}) {
        faifo::Appearance::instance().setZoom(zoom);
        QCoreApplication::processEvents();
        QVERIFY(editor.viewport()->geometry().top() >= breadcrumb->height());
        QCOMPARE(editor.text(), before);
    }
    editor.setBreadcrumbPath({});
    QVERIFY(breadcrumb->isHidden());
    QVERIFY(editor.viewport()->geometry().top() < 4);
}

void EditorWidgetTest::breadcrumbKeepsTheFirstLinesPainted() {
    // Scintilla's Qt port measured its client area from the viewport's position in the editor,
    // so the lines under the breadcrumb's viewport margin were never painted.
    faifocode::EditorWidget editor;
    editor.resize(640, 400);
    QByteArray text;
    for (int line = 1; line <= 60; ++line)
        text += "line " + QByteArray::number(line) + '\n';
    editor.setText(text);
    editor.setBreadcrumbPath(QStringLiteral("src/app.cpp"));
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));
    QCOMPARE(editor.send(SCI_GETFIRSTVISIBLELINE), sptr_t(0));
    const QImage image = editor.grab().toImage();
    const int top = editor.viewport()->geometry().top();
    const int lineHeight = int(editor.send(SCI_TEXTHEIGHT, 0));
    const QColor background = image.pixelColor(editor.width() - 40, top + lineHeight / 2);
    int inked = 0;
    for (int y = top + 1; y < top + lineHeight - 1; ++y)
        for (int x = 0; x < editor.viewport()->width(); ++x)
            inked += qAbs(image.pixelColor(x, y).lightness() - background.lightness()) > 60;
    QVERIFY2(inked > 10, "the first line is not painted below the breadcrumb");
}

void EditorWidgetTest::matchesEditorTypography() {
    faifocode::EditorWidget editor;
    editor.applyTheme(faifocode::ThemePalette{});

    const int expectedSizeHundredthPoints = qRound(14.0 * 72.0 * 100.0 / editor.logicalDpiY());
    QCOMPARE(editor.send(message(Scintilla::Message::StyleGetSizeFractional), STYLE_DEFAULT),
             expectedSizeHundredthPoints);
    QCOMPARE(editor.send(message(Scintilla::Message::TextHeight), 0), 24);
}

void EditorWidgetTest::appliesCustomTypography() {
    auto settings = faifocode::EditorSettings::defaults();
    settings.fontSizePixels = 17;
    settings.lineHeightPixels = 31;

    faifocode::EditorWidget editor;
    editor.setEditorSettings(settings);
    editor.applyTheme(faifocode::ThemePalette{});

    const int expectedSizeHundredthPoints = qRound(17.0 * 72.0 * 100.0 / editor.logicalDpiY());
    QCOMPARE(editor.send(message(Scintilla::Message::StyleGetSizeFractional), STYLE_DEFAULT),
             expectedSizeHundredthPoints);
    QCOMPARE(editor.send(message(Scintilla::Message::TextHeight), 0), 31);
    QCOMPARE(editor.editorSettings(), settings);
}

void EditorWidgetTest::persistsEditorSettings() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString settingsPath = directory.filePath(QStringLiteral("settings.ini"));

    auto expected = faifocode::EditorSettings::defaults();
    expected.fontSizePixels = 16;
    expected.lineHeightPixels = 29;
    {
        QSettings settings(settingsPath, QSettings::IniFormat);
        expected.save(settings);
        settings.sync();
        QCOMPARE(settings.status(), QSettings::NoError);
    }

    const QSettings settings(settingsPath, QSettings::IniFormat);
    QCOMPARE(faifocode::EditorSettings::load(settings), expected);
}

void EditorWidgetTest::emitsContextMenuRequest() {
    faifocode::EditorWidget editor;
    QSignalSpy requestSpy(&editor, &faifocode::EditorWidget::contextMenuRequested);
    const QPoint localPosition(32, 24);
    QContextMenuEvent event(QContextMenuEvent::Mouse, localPosition,
                            editor.mapToGlobal(localPosition));

    QVERIFY(QApplication::sendEvent(editor.viewport(), &event));
    QCOMPARE(requestSpy.count(), 1);
    QCOMPARE(requestSpy.first().first().toPoint(), localPosition);
    QVERIFY(event.isAccepted());
}

void EditorWidgetTest::selectsSyntaxFromPath_data() {
    QTest::addColumn<QString>("path");
    QTest::addColumn<QString>("syntax");

    QTest::newRow("generic") << QStringLiteral("component.unknown") << QStringLiteral("generic");
    QTest::newRow("plain text") << QStringLiteral("notes.txt") << QStringLiteral("plain");
    QTest::newRow("cpp") << QStringLiteral("main.cpp") << QStringLiteral("c-cpp");
    QTest::newRow("typescript") << QStringLiteral("app.tsx")
                                << QStringLiteral("javascript-typescript");
    QTest::newRow("python") << QStringLiteral("tool.py") << QStringLiteral("python");
    QTest::newRow("html") << QStringLiteral("index.html") << QStringLiteral("html");
    QTest::newRow("json") << QStringLiteral("package.json") << QStringLiteral("json");
    QTest::newRow("css") << QStringLiteral("theme.css") << QStringLiteral("css");
    QTest::newRow("shell") << QStringLiteral("install.zsh") << QStringLiteral("shell");
    QTest::newRow("yaml") << QStringLiteral("compose.yaml") << QStringLiteral("yaml");
    QTest::newRow("toml") << QStringLiteral("Cargo.toml") << QStringLiteral("toml");
    QTest::newRow("sql") << QStringLiteral("schema.sql") << QStringLiteral("sql");
    QTest::newRow("rust") << QStringLiteral("lib.rs") << QStringLiteral("rust");
    QTest::newRow("ruby") << QStringLiteral("server.rb") << QStringLiteral("ruby");
    QTest::newRow("lua") << QStringLiteral("init.lua") << QStringLiteral("lua");
    QTest::newRow("dart") << QStringLiteral("widget.dart") << QStringLiteral("dart");
    QTest::newRow("zig") << QStringLiteral("main.zig") << QStringLiteral("zig");
    QTest::newRow("cmake") << QStringLiteral("CMakeLists.txt") << QStringLiteral("cmake");
    QTest::newRow("make") << QStringLiteral("Makefile") << QStringLiteral("makefile");
    QTest::newRow("properties") << QStringLiteral(".env") << QStringLiteral("properties");
    QTest::newRow("diff") << QStringLiteral("change.patch") << QStringLiteral("diff");
    QTest::newRow("scss") << QStringLiteral("theme.scss") << QStringLiteral("scss");
    QTest::newRow("perl") << QStringLiteral("tool.pl") << QStringLiteral("perl");
    QTest::newRow("powershell") << QStringLiteral("setup.ps1") << QStringLiteral("powershell");
    QTest::newRow("haskell") << QStringLiteral("Main.hs") << QStringLiteral("haskell");
    QTest::newRow("clojure") << QStringLiteral("core.clj") << QStringLiteral("lisp");
    QTest::newRow("latex") << QStringLiteral("paper.tex") << QStringLiteral("latex");
    QTest::newRow("scala") << QStringLiteral("App.scala") << QStringLiteral("scala");
    QTest::newRow("objective-c") << QStringLiteral("View.mm") << QStringLiteral("objective-c");
    QTest::newRow("gemfile") << QStringLiteral("Gemfile") << QStringLiteral("ruby");
    QTest::newRow("astro") << QStringLiteral("page.astro")
                           << QStringLiteral("javascript-typescript");
}

void EditorWidgetTest::selectsSyntaxFromPath() {
    QFETCH(QString, path);
    QFETCH(QString, syntax);

    faifocode::EditorWidget editor;
    editor.configureLexerForPath(path);
    QCOMPARE(editor.syntaxName(), syntax);
}

void EditorWidgetTest::highlightsGenericCode() {
    const QByteArray code = "if (value == 42) return \"ok\"; // comment";
    faifocode::EditorWidget editor;
    editor.setText(code);
    editor.configureLexerForPath(QStringLiteral("source.unknown"));
    editor.applyTheme(faifocode::ThemePalette{});

    QCOMPARE(editor.syntaxName(), QStringLiteral("generic"));
    QCOMPARE(editor.send(message(Scintilla::Message::GetStyleAt), 0), SCE_C_WORD);
    QCOMPARE(editor.send(message(Scintilla::Message::GetStyleAt),
                         static_cast<uptr_t>(code.indexOf("42"))),
             SCE_C_NUMBER);
    QCOMPARE(editor.send(message(Scintilla::Message::GetStyleAt),
                         static_cast<uptr_t>(code.indexOf("\"ok\""))),
             SCE_C_STRING);
    QCOMPARE(editor.send(message(Scintilla::Message::GetStyleAt),
                         static_cast<uptr_t>(code.indexOf("//"))),
             SCE_C_COMMENTLINE);
}

void EditorWidgetTest::highlightsPopularLanguages_data() {
    QTest::addColumn<QString>("path");
    QTest::addColumn<QByteArray>("code");
    QTest::addColumn<int>("expectedStyle");

    QTest::newRow("javascript") << QStringLiteral("app.js") << QByteArray("export const value = 1;")
                                << SCE_C_WORD;
    QTest::newRow("python") << QStringLiteral("app.py") << QByteArray("def greet():") << SCE_P_WORD;
    QTest::newRow("shell") << QStringLiteral("run.sh") << QByteArray("if true; then")
                           << SCE_SH_WORD;
    QTest::newRow("sql") << QStringLiteral("query.sql") << QByteArray("select * from users")
                         << SCE_SQL_WORD;
    QTest::newRow("rust") << QStringLiteral("main.rs") << QByteArray("fn main() {}")
                          << SCE_RUST_WORD;
    QTest::newRow("ruby") << QStringLiteral("app.rb") << QByteArray("class Server") << SCE_RB_WORD;
    QTest::newRow("lua") << QStringLiteral("init.lua") << QByteArray("local value = true")
                         << SCE_LUA_WORD;
    QTest::newRow("dart") << QStringLiteral("app.dart") << QByteArray("class Widget {}")
                          << SCE_DART_KW_PRIMARY;
    QTest::newRow("zig") << QStringLiteral("main.zig") << QByteArray("const value = 1;")
                         << SCE_ZIG_KW_PRIMARY;
    QTest::newRow("perl") << QStringLiteral("tool.pl") << QByteArray("my $value = 1;")
                          << SCE_PL_WORD;
    QTest::newRow("powershell") << QStringLiteral("run.ps1") << QByteArray("function Get-Value {}")
                                << SCE_POWERSHELL_KEYWORD;
    QTest::newRow("haskell") << QStringLiteral("Main.hs") << QByteArray("module Main where")
                             << SCE_HA_KEYWORD;
    QTest::newRow("pascal") << QStringLiteral("app.pas") << QByteArray("begin end.")
                            << SCE_PAS_WORD;
    QTest::newRow("julia") << QStringLiteral("main.jl") << QByteArray("function f() end")
                           << SCE_JULIA_KEYWORD1;
}

void EditorWidgetTest::revealsFoldArrowsOnMarginHover() {
    faifocode::EditorWidget editor;
    editor.resize(400, 300);
    editor.setText("root:\n  child: 1\n  other: 2\n");
    editor.configureLexerForPath(QStringLiteral("values.yaml"));
    editor.applyTheme(faifocode::ThemePalette{});

    const auto symbolOf = [&editor](const int markerNumber) {
        return editor.send(message(Scintilla::Message::MarkerSymbolDefined),
                           static_cast<uptr_t>(markerNumber));
    };
    // A collapsed block always shows its arrow; an open one only shows it under the pointer.
    QCOMPARE(symbolOf(SC_MARKNUM_FOLDER), SC_MARK_RGBAIMAGE);
    QCOMPARE(symbolOf(SC_MARKNUM_FOLDEROPEN), SC_MARK_EMPTY);

    const auto sendMove = [&editor](const QPointF& position) {
        QMouseEvent move(QEvent::MouseMove, position, editor.mapToGlobal(position), Qt::NoButton,
                         Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(editor.viewport(), &move);
    };
    sendMove(QPointF(6, 40));
    QCOMPARE(symbolOf(SC_MARKNUM_FOLDEROPEN), SC_MARK_RGBAIMAGE);

    sendMove(QPointF(320, 40));
    QCOMPARE(symbolOf(SC_MARKNUM_FOLDEROPEN), SC_MARK_EMPTY);
}

void EditorWidgetTest::colorsCssInsideHtmlStyleBlocks() {
    const QByteArray code = "<style>\n:root { --app: #15181d; }\n.panel { color: red; "
                            "}\n</style>\n<p>color: red;</p>\n";
    faifocode::ThemePalette palette;
    palette.info = QStringLiteral("#3B82F6");
    palette.warning = QStringLiteral("#E5A93C");
    palette.positive = QStringLiteral("#22C55E");
    faifocode::EditorWidget editor;
    editor.resize(600, 300);
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));
    editor.setText(code);
    editor.configureLexerForPath(QStringLiteral("index.html"));
    editor.applyTheme(palette);

    const auto valueAt = [&editor](const qsizetype position) {
        return editor.send(message(Scintilla::Message::IndicatorValueAt), INDICATOR_CONTAINER + 2,
                           static_cast<sptr_t>(position));
    };
    const auto colored = [](const QString& color) {
        return static_cast<sptr_t>(scintillaColor(color) | SC_INDICVALUEBIT);
    };
    QCOMPARE(valueAt(code.indexOf("--app")), colored(palette.info));
    QCOMPARE(valueAt(code.indexOf("#15181d")), colored(palette.warning));
    QCOMPARE(valueAt(code.indexOf(".panel")), colored(palette.info));
    QCOMPARE(valueAt(code.indexOf("red")), colored(palette.positive));
    // Text outside the <style> block keeps the HTML lexer colors.
    QCOMPARE(valueAt(code.lastIndexOf("red")), 0);
}

void EditorWidgetTest::splitPaneSwitchesBetweenSources() {
    faifocode::EditorWidget first;
    first.setText("first");
    faifocode::EditorWidget second;
    second.setText("second");

    faifocode::EditorSplitPane pane;
    QSignalSpy emptied(&pane, &faifocode::EditorSplitPane::emptied);
    pane.showSource(&first);
    pane.showSource(&second);
    QCOMPARE(pane.tabBar()->count(), 2);
    QCOMPARE(pane.currentSource(), &second);
    QCOMPARE(pane.editor()->text(), QByteArray("second"));

    pane.tabBar()->setCurrentIndex(0);
    QCOMPARE(pane.currentSource(), &first);
    QCOMPARE(pane.editor()->text(), QByteArray("first"));

    pane.removeSource(&first);
    QCOMPARE(pane.currentSource(), &second);
    QCOMPARE(pane.editor()->text(), QByteArray("second"));
    QCOMPARE(emptied.count(), 0);
    pane.removeSource(&second);
    QCOMPARE(emptied.count(), 1);
}

void EditorWidgetTest::highlightsPopularLanguages() {
    QFETCH(QString, path);
    QFETCH(QByteArray, code);
    QFETCH(int, expectedStyle);

    faifocode::EditorWidget editor;
    editor.setText(code);
    editor.configureLexerForPath(path);
    editor.applyTheme(faifocode::ThemePalette{});

    QCOMPARE(editor.send(message(Scintilla::Message::GetStyleAt), 0), expectedStyle);
}

void EditorWidgetTest::colorsYamlRolesDistinctly() {
    const QByteArray code =
        "name: FaifoCode\ncount: 42\nenabled: true\ndescription: |\n  Lightweight editor\n";
    faifocode::ThemePalette palette;
    palette.textSecondary = QStringLiteral("#4E5156");
    palette.syntaxKeyword = QStringLiteral("#3F4DB8");
    palette.syntaxNumber = QStringLiteral("#B45309");
    palette.syntaxString = QStringLiteral("#0F7A43");
    palette.syntaxComment = QStringLiteral("#6A737D");
    palette.syntaxAttribute = QStringLiteral("#9A6700");

    faifocode::EditorWidget editor;
    editor.setText(code);
    editor.configureLexerForPath(QStringLiteral("faifocode.yaml"));
    editor.applyTheme(palette);

    const auto fore = [&editor](const int style) {
        return editor.send(message(Scintilla::Message::StyleGetFore), static_cast<uptr_t>(style));
    };
    QCOMPARE(fore(SCE_YAML_IDENTIFIER), scintillaColor(palette.syntaxKeyword));
    QCOMPARE(fore(SCE_YAML_KEYWORD), scintillaColor(palette.syntaxKeyword));
    QCOMPARE(fore(SCE_YAML_NUMBER), scintillaColor(palette.syntaxNumber));
    QCOMPARE(fore(SCE_YAML_DEFAULT), scintillaColor(palette.textSecondary));
    QCOMPARE(fore(SCE_YAML_TEXT), scintillaColor(palette.textSecondary));
    QVERIFY(fore(SCE_YAML_NUMBER) != fore(SCE_YAML_IDENTIFIER));
    QVERIFY(fore(SCE_YAML_TEXT) != fore(SCE_YAML_NUMBER));
}

void EditorWidgetTest::splitPaneFollowsAReloadIntoLargeFileMode() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("growing.log.cpp"));
    const auto write = [&](const QByteArray& content) {
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
    };
    QVERIFY(write("int small;\n"));
    faifocode::EditorWidget source;
    QVERIFY(source.loadFile(path).ok);
    faifocode::EditorSplitPane pane;
    pane.showSource(&source);
    QVERIFY(!pane.editor()->isLargeFileMode());

    // The file grows past the threshold on disk and the tab reloads it.
    QVERIFY(write(QByteArray(faifocode::EditorWidget::largeFileThresholdBytes, 'x')));
    QVERIFY(source.reloadFromDisk().ok);
    QVERIFY(source.isLargeFileMode());
    QVERIFY(pane.editor()->isLargeFileMode());
    QCOMPARE(pane.editor()->syntaxName(), QStringLiteral("large-file"));

    QVERIFY(write("int small;\n"));
    QVERIFY(source.reloadFromDisk().ok);
    QVERIFY(!pane.editor()->isLargeFileMode());
    QCOMPARE(pane.editor()->syntaxName(), source.syntaxName());
}

void EditorWidgetTest::usesLargeFileModeAtThreshold() {
    faifocode::EditorWidget editor;
    const QByteArray content(faifocode::EditorWidget::largeFileThresholdBytes, 'x');

    editor.setText(content);
    editor.configureLexerForPath(QStringLiteral("large.cpp"));

    QVERIFY(editor.isLargeFileMode());
    QCOMPARE(editor.syntaxName(), QStringLiteral("large-file"));
    QCOMPARE(editor.residentBytes(), content.size());
    QVERIFY(!editor.canUndoEdit());
}

void EditorWidgetTest::hibernatesAndRestoresCleanFiles() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("sample.cpp"));
    const QByteArray content("first line\nsecond line\nthird line\n");
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(content), content.size());
    file.close();

    faifocode::EditorWidget editor;
    const auto loadResult = editor.loadFile(path);
    QVERIFY2(loadResult.ok, qPrintable(loadResult.error));
    editor.send(message(Scintilla::Message::SetSel), 4, 15);

    QVERIFY(editor.hibernate());
    QVERIFY(editor.isHibernated());
    QCOMPARE(editor.residentBytes(), 0);
    QCOMPARE(editor.text(), QByteArray());

    const auto restoreResult = editor.restoreFromDisk();
    QVERIFY2(restoreResult.ok, qPrintable(restoreResult.error));
    QVERIFY(!editor.isHibernated());
    QCOMPARE(editor.text(), content);
    QCOMPARE(editor.send(message(Scintilla::Message::GetAnchor)), 4);
    QCOMPARE(editor.send(message(Scintilla::Message::GetCurrentPos)), 15);

    editor.send(message(Scintilla::Message::AddText), 1, reinterpret_cast<sptr_t>("x"));
    QVERIFY(editor.canUndoEdit());
}

void EditorWidgetTest::keepsDirtyFilesResident() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("dirty.txt"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("clean"), 5);
    file.close();

    faifocode::EditorWidget editor;
    const auto loadResult = editor.loadFile(path);
    QVERIFY2(loadResult.ok, qPrintable(loadResult.error));
    editor.send(message(Scintilla::Message::AddText), 1, reinterpret_cast<sptr_t>("!"));

    QVERIFY(editor.document().isModified());
    QVERIFY(!editor.hibernate());
    QVERIFY(!editor.isHibernated());
    QCOMPARE(editor.text(), QByteArray("!clean"));
}

void EditorWidgetTest::defersThemeChanges() {
    faifocode::EditorWidget editor;
    editor.markThemePending();
    QVERIFY(editor.hasPendingTheme());

    editor.applyTheme(faifocode::ThemePalette{});
    QVERIFY(!editor.hasPendingTheme());
}

void EditorWidgetTest::editsLinesAsUndoableSteps() {
    faifocode::EditorWidget editor;
    editor.setText("alpha\nbeta\ngamma");

    editor.goToLine(2);
    editor.duplicateLines();
    QCOMPARE(editor.text(), QByteArray("alpha\nbeta\nbeta\ngamma"));
    editor.undoEdit();
    QCOMPARE(editor.text(), QByteArray("alpha\nbeta\ngamma"));

    editor.goToLine(2);
    editor.moveLinesUp();
    QCOMPARE(editor.text(), QByteArray("beta\nalpha\ngamma"));
    editor.undoEdit();

    editor.goToLine(3);
    editor.deleteLines();
    QCOMPARE(editor.text(), QByteArray("alpha\nbeta"));
    editor.undoEdit();
    QCOMPARE(editor.text(), QByteArray("alpha\nbeta\ngamma"));

    editor.setText("  one  \n   two\nthree");
    editor.goToLine(1);
    editor.joinLines();
    QCOMPARE(editor.text(), QByteArray("  one two\nthree"));

    editor.setText("one\r\ntwo");
    editor.goToLine(1);
    editor.duplicateLines();
    QCOMPARE(editor.text(), QByteArray("one\r\none\r\ntwo"));
}

void EditorWidgetTest::sortsAndTrimsLines() {
    faifocode::EditorWidget editor;
    editor.setText("pear\napple\npear\nfig\n");

    editor.sortLines(false);
    QCOMPARE(editor.text(), QByteArray("apple\nfig\npear\npear\n"));
    editor.sortLines(true);
    QCOMPARE(editor.text(), QByteArray("apple\nfig\npear\n"));

    editor.setText("a  \nb\t\nc");
    editor.trimTrailingWhitespace();
    QCOMPARE(editor.text(), QByteArray("a\nb\nc"));
    editor.undoEdit();
    QCOMPARE(editor.text(), QByteArray("a  \nb\t\nc"));
}

void EditorWidgetTest::togglesLineComments() {
    faifocode::EditorWidget editor;
    editor.setText("int a;\n  int b;\n");
    editor.configureLexerForPath(QStringLiteral("sample.cpp"));
    editor.send(message(Scintilla::Message::SetSel), 0, 15);

    QVERIFY(editor.toggleComment());
    QCOMPARE(editor.text(), QByteArray("// int a;\n//   int b;\n"));
    QVERIFY(editor.toggleComment());
    QCOMPARE(editor.text(), QByteArray("int a;\n  int b;\n"));

    editor.setText("x = 1");
    editor.configureLexerForPath(QStringLiteral("script.py"));
    QVERIFY(editor.toggleComment());
    QCOMPARE(editor.text(), QByteArray("# x = 1"));

    editor.setText("<p>");
    editor.configureLexerForPath(QStringLiteral("page.html"));
    QVERIFY(editor.toggleComment());
    QCOMPARE(editor.text(), QByteArray("<!-- <p> -->"));
    QVERIFY(editor.toggleComment());
    QCOMPARE(editor.text(), QByteArray("<p>"));

    editor.setText("{}");
    editor.configureLexerForPath(QStringLiteral("data.json"));
    QVERIFY(!editor.toggleComment());
}

void EditorWidgetTest::findsAndReplacesWithRegex() {
    faifocode::EditorWidget editor;
    editor.setText("id=12 name=x id=345");
    const faifocode::SearchOptions options{.regex = true};

    const auto result = editor.findText(QStringLiteral("id=([0-9]+)"), false, options);
    QVERIFY(result.found);
    QCOMPARE(editor.selectedText(), QStringLiteral("id=12"));

    QCOMPARE(editor.replaceAll(QStringLiteral("id=([0-9]+)"), QStringLiteral("#\\1"), options), 2);
    QCOMPARE(editor.text(), QByteArray("#12 name=x #345"));

    editor.setText("a\nb");
    QCOMPARE(editor.replaceAll(QStringLiteral("^"), QStringLiteral("> "), options), 2);
    QCOMPARE(editor.text(), QByteArray("> a\n> b"));
}

void EditorWidgetTest::limitsReplaceToSelection() {
    faifocode::EditorWidget editor;
    editor.setText("cat cat cat");
    editor.send(message(Scintilla::Message::SetSel), 4, 11);
    editor.setSearchScopeToSelection();
    QVERIFY(editor.hasSearchScope());
    const faifocode::SearchOptions options{.matchCase = true, .inSelection = true};

    QCOMPARE(editor.replaceAll(QStringLiteral("cat"), QStringLiteral("tiger"), options), 2);
    QCOMPARE(editor.text(), QByteArray("cat tiger tiger"));
    QCOMPARE(editor.replaceAll(QStringLiteral("tiger"), QStringLiteral("ox"), options), 2);
    QCOMPARE(editor.text(), QByteArray("cat ox ox"));
    QCOMPARE(editor.replaceAll(QStringLiteral("cat"), QStringLiteral("dog"), options), 0);

    editor.clearSearchScope();
    QCOMPARE(editor.replaceAll(QStringLiteral("cat"), QStringLiteral("dog"), options), 1);
}

void EditorWidgetTest::highlightsAllMatches() {
    constexpr uptr_t findIndicator = 8;
    faifocode::EditorWidget editor;
    editor.setText("one two one two one");

    QCOMPARE(
        editor.highlightMatches(QStringLiteral("one"), faifocode::SearchOptions{.matchCase = true}),
        3);
    QCOMPARE(editor.send(message(Scintilla::Message::IndicatorValueAt), findIndicator, 0), 1);
    QCOMPARE(editor.send(message(Scintilla::Message::IndicatorValueAt), findIndicator, 4), 0);

    editor.clearMatchHighlights();
    QCOMPARE(editor.send(message(Scintilla::Message::IndicatorValueAt), findIndicator, 0), 0);
    QCOMPARE(editor.highlightMatches(QString(), faifocode::SearchOptions{}), 0);
}

void EditorWidgetTest::navigatesLinesAndBookmarks() {
    faifocode::EditorWidget editor;
    editor.setText("a\nb\nc\nd\n");
    QCOMPARE(editor.lineCount(), 5);

    editor.goToLine(3);
    QCOMPARE(editor.currentLine(), 3);
    editor.toggleBookmark();
    QVERIFY(editor.hasBookmark(3));
    editor.goToLine(1);
    editor.toggleBookmark();

    QVERIFY(editor.goToNextBookmark());
    QCOMPARE(editor.currentLine(), 3);
    QVERIFY(editor.goToNextBookmark());
    QCOMPARE(editor.currentLine(), 1);
    QVERIFY(editor.goToPreviousBookmark());
    QCOMPARE(editor.currentLine(), 3);

    editor.clearBookmarks();
    QVERIFY(!editor.hasBookmark(3));
    QVERIFY(!editor.goToNextBookmark());

    editor.goToLine(99);
    QCOMPARE(editor.currentLine(), 5);
}

void EditorWidgetTest::jumpsToMatchingBrace() {
    faifocode::EditorWidget editor;
    editor.setText("f(a[1]) x");

    editor.send(message(Scintilla::Message::SetEmptySelection), 1);
    QVERIFY(editor.jumpToMatchingBrace());
    QCOMPARE(editor.send(message(Scintilla::Message::GetCurrentPos)), 6);
    QVERIFY(editor.jumpToMatchingBrace());
    QCOMPARE(editor.send(message(Scintilla::Message::GetCurrentPos)), 1);

    editor.send(message(Scintilla::Message::SetEmptySelection), 9);
    QVERIFY(!editor.jumpToMatchingBrace());
}

void EditorWidgetTest::autoClosesBracketsAndIndents() {
    faifocode::EditorWidget editor;
    editor.setText("");

    QTest::keyClick(&editor, '(');
    QCOMPARE(editor.text(), QByteArray("()"));
    QTest::keyClick(&editor, ')');
    QCOMPARE(editor.text(), QByteArray("()"));
    QCOMPARE(editor.send(message(Scintilla::Message::GetCurrentPos)), 2);

    editor.setText("if (x) {");
    editor.send(message(Scintilla::Message::SetEmptySelection), 8);
    QTest::keyClick(&editor, Qt::Key_Return);
    QCOMPARE(editor.text(), QByteArray("if (x) {\n    "));

    auto options = editor.viewOptions();
    options.autoCloseBrackets = false;
    editor.setViewOptions(options);
    editor.setText("");
    QTest::keyClick(&editor, '[');
    QCOMPARE(editor.text(), QByteArray("["));
}

void EditorWidgetTest::appliesViewOptions() {
    faifocode::EditorWidget editor;
    editor.setText("int main() {\n  return 0;\n}\n");
    editor.configureLexerForPath(QStringLiteral("main.cpp"));

    faifocode::EditorViewOptions options;
    options.wordWrap = true;
    options.showWhitespace = true;
    options.showRuler = true;
    options.rulerColumn = 80;
    options.tabWidth = 2;
    options.useTabs = true;
    editor.setViewOptions(options);

    QCOMPARE(editor.send(message(Scintilla::Message::GetWrapMode)), 1);
    QCOMPARE(editor.send(message(Scintilla::Message::GetViewWS)), 1);
    QCOMPARE(editor.send(message(Scintilla::Message::GetEdgeMode)), 1);
    QCOMPARE(editor.send(message(Scintilla::Message::GetEdgeColumn)), 80);
    QCOMPARE(editor.send(message(Scintilla::Message::GetTabWidth)), 2);
    QCOMPARE(editor.send(message(Scintilla::Message::GetUseTabs)), 1);
    QVERIFY(editor.send(message(Scintilla::Message::GetMarginWidthN), 2) > 0);

    options.codeFolding = false;
    editor.setViewOptions(options);
    QCOMPARE(editor.send(message(Scintilla::Message::GetMarginWidthN), 2), 0);

    faifocode::EditorWidget largeEditor;
    options.codeFolding = true;
    largeEditor.setViewOptions(options);
    largeEditor.setText(QByteArray(faifocode::EditorWidget::largeFileThresholdBytes, 'x'));
    largeEditor.configureLexerForPath(QStringLiteral("large.cpp"));
    QCOMPARE(largeEditor.send(message(Scintilla::Message::GetWrapMode)), 0);
    QCOMPARE(largeEditor.send(message(Scintilla::Message::GetMarginWidthN), 2), 0);
}

void EditorWidgetTest::persistsViewOptions() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QSettings settings(directory.filePath(QStringLiteral("view.ini")), QSettings::IniFormat);

    faifocode::EditorViewOptions options;
    options.wordWrap = true;
    options.tabWidth = 99;
    options.rulerColumn = 0;
    options.save(settings);

    const auto loaded = faifocode::EditorViewOptions::load(settings);
    QVERIFY(loaded.wordWrap);
    QCOMPARE(loaded.tabWidth, faifocode::EditorViewOptions::maximumTabWidth);
    QCOMPARE(loaded.rulerColumn, faifocode::EditorViewOptions::minimumRulerColumn);

    options.zoom = 99;
    options.save(settings);
    QCOMPARE(faifocode::EditorViewOptions::load(settings).zoom,
             faifocode::EditorViewOptions::maximumZoom);
}

void EditorWidgetTest::sharesDocumentBetweenViews() {
    faifocode::EditorWidget source;
    source.setText("hello");
    source.configureLexerForPath(QStringLiteral("sample.cpp"));

    {
        faifocode::EditorWidget mirror;
        mirror.shareDocumentWith(source);
        QCOMPARE(mirror.text(), QByteArray("hello"));
        QCOMPARE(mirror.syntaxName(), source.syntaxName());

        mirror.send(message(Scintilla::Message::AppendText), 1, reinterpret_cast<sptr_t>("!"));
        QCOMPARE(source.text(), QByteArray("hello!"));
        QVERIFY(source.document().isModified());
    }

    source.send(message(Scintilla::Message::AppendText), 1, reinterpret_cast<sptr_t>("?"));
    QCOMPARE(source.text(), QByteArray("hello!?"));
}

void EditorWidgetTest::appliesZoom() {
    faifocode::EditorWidget editor;
    auto options = editor.viewOptions();
    options.zoom = 3;
    editor.setViewOptions(options);
    QCOMPARE(editor.send(message(Scintilla::Message::GetZoom)), 3);

    options.zoom = -50;
    editor.setViewOptions(options);
    QCOMPARE(editor.send(message(Scintilla::Message::GetZoom)),
             faifocode::EditorViewOptions::minimumZoom);
}

void EditorWidgetTest::addsNextOccurrencesAsCursors() {
    faifocode::EditorWidget editor;
    editor.setText("foo bar foo baz foo");
    editor.send(message(Scintilla::Message::SetEmptySelection), 1);

    editor.addNextOccurrence();
    QCOMPARE(editor.selectedText(), QStringLiteral("foo"));
    QCOMPARE(editor.selectionCount(), 1);
    editor.addNextOccurrence();
    QCOMPARE(editor.selectionCount(), 2);
    editor.selectAllOccurrences();
    QCOMPARE(editor.selectionCount(), 3);

    QTest::keyClicks(&editor, QStringLiteral("x"));
    QCOMPARE(editor.text(), QByteArray("x bar x baz x"));
    editor.collapseToMainSelection();
    QCOMPARE(editor.selectionCount(), 1);
}

void EditorWidgetTest::addsCursorsVerticallyAndSplitsLines() {
    faifocode::EditorWidget editor;
    editor.setText("abc\nabc\nabc");
    editor.send(message(Scintilla::Message::SetEmptySelection), 1);

    editor.addCursorVertically(false);
    editor.addCursorVertically(false);
    QCOMPARE(editor.selectionCount(), 3);
    editor.addCursorVertically(false);
    QCOMPARE(editor.selectionCount(), 3);
    QTest::keyClicks(&editor, QStringLiteral("-"));
    QCOMPARE(editor.text(), QByteArray("a-bc\na-bc\na-bc"));

    editor.setText("one\ntwo\nthree");
    editor.send(message(Scintilla::Message::SetSel), 0, 13);
    editor.splitSelectionIntoLines();
    QCOMPARE(editor.selectionCount(), 3);
}

void EditorWidgetTest::suggestsWordsFromDocument() {
    faifocode::EditorWidget editor;
    editor.setText("configure configuration 123abc\n");
    editor.send(message(Scintilla::Message::SetEmptySelection),
                static_cast<uptr_t>(editor.send(message(Scintilla::Message::GetLength))));

    QTest::keyClicks(&editor, QStringLiteral("con"));
    QVERIFY(editor.send(message(Scintilla::Message::AutoCActive)) != 0);
    editor.send(message(Scintilla::Message::AutoCCancel));

    auto options = editor.viewOptions();
    options.wordCompletion = false;
    editor.setViewOptions(options);
    QTest::keyClicks(&editor, QStringLiteral("f"));
    QVERIFY(editor.send(message(Scintilla::Message::AutoCActive)) == 0);

    QVERIFY(editor.showWordCompletions(true));
    editor.send(message(Scintilla::Message::AutoCCancel));
    QTest::keyClicks(&editor, QStringLiteral("zzz"));
    QVERIFY(!editor.showWordCompletions(true));
}

// A minified bundle is one long line. Scrolling it sideways redraws the same line at a new
// offset; that must not lay the whole line out again on every frame.
void EditorWidgetTest::scrollsALongLineSidewaysQuickly() {
    QByteArray line;
    while (line.size() < 266'000)
        line += "import{Fragment as gt,jsx as Qe}from\"/_ket/view/jsx-runtime.js\";async function "
                "hn(e){return!await e.mayDiscard()||e.readCurrent(\"x\")}";
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("turn-record.mjs"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(line + "\n" + line + "\n");
    file.close();

    faifocode::EditorWidget editor;
    editor.resize(1200, 700);
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));
    QVERIFY(editor.loadFile(path).ok);
    editor.send(SCI_SETXOFFSET, 4000);
    editor.grab();
    // The syntax lexer leaves the long line styled, so a paint does not lex it again.
    QVERIFY(editor.send(SCI_GETENDSTYLED) > line.size());

    QElapsedTimer timer;
    timer.start();
    constexpr int frames = 20;
    for (int frame = 1; frame <= frames; ++frame) {
        editor.send(SCI_SETXOFFSET, frame * 400);
        editor.grab();
    }
    const qint64 perFrame = timer.elapsed() / frames;
    qInfo("Sideways scroll of a %lld-character line: %lld ms a frame", qint64(line.size()),
          perFrame);
    QVERIFY2(perFrame < 40, qPrintable(QString::number(perFrame)));
}

QTEST_MAIN(EditorWidgetTest)
#include "EditorWidgetTest.moc"
