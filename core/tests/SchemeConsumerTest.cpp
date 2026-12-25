#include "FaifoTokens.h"
#include "RenamedFont.h"
#include "editor/EditorWidget.h"
#include "editor/SyntaxRoleAdapter.h"
#include "terminal/TerminalSession.h"
#include "terminal/TerminalView.h"
#include "ui/BundledFonts.h"
#include "ui/theme/ColorScheme.h"
#include "ui/theme/ColorSchemeCatalog.h"
#include <QDir>
#include <QHBoxLayout>
#include <QLabel>
#include <QScreen>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QVBoxLayout>
#include <QtTest>
#include <SciLexer.h>
#include <Scintilla.h>
#include <ScintillaMessages.h>
#include <ketplus/syntax/Lexers.h>
using namespace faifocode;
namespace {
constexpr unsigned int message(Scintilla::Message value) {
    return static_cast<unsigned int>(value);
}
int rgb(const QColor& color) { return color.red() | (color.green() << 8) | (color.blue() << 16); }
} // namespace
class SchemeConsumerTest final : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName(QStringLiteral("FaifoCodeTests"));
        QCoreApplication::setApplicationName(QStringLiteral("SchemeConsumers"));
        QStandardPaths::setTestModeEnabled(true);
        QVERIFY(registerBundledFonts().contains(QStringLiteral("Porto Faifo Mono")));
        upToMedium_ =
            renamedMonoFamily({QStringLiteral("Regular"), QStringLiteral("Medium")}, "Half");
        QVERIFY(!upToMedium_.isEmpty());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QVERIFY(settings_.isValid());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
    }
    void nativeBuiltinComparisonOnDell() {
        if (!qEnvironmentVariableIsSet("FAIFOCODE_NATIVE_SCHEME_CAPTURE_DIR"))
            QSKIP("Explicit native DELL capture only");
        QScreen* dell = nullptr;
        for (auto* screen : qApp->screens())
            if ((screen->name() + screen->model())
                    .contains(QStringLiteral("DELL"), Qt::CaseInsensitive))
                dell = screen;
        QVERIFY2(dell, "A DELL display is required; no window was opened");
        QTemporaryDir directory;
        ThemeManager theme(*qApp, nullptr, directory.path());
        QWidget window;
        window.setWindowTitle(QStringLiteral("Color scheme native comparison"));
        window.setScreen(dell);
        window.setGeometry(
            QRect(dell->availableGeometry().topLeft() + QPoint(50, 60), QSize(1100, 700)));
        auto* layout = new QHBoxLayout(&window);
        auto* left = new QVBoxLayout;
        auto* right = new QVBoxLayout;
        layout->addLayout(left);
        layout->addLayout(right);
        left->addWidget(new QLabel(QStringLiteral("Legacy baseline")));
        right->addWidget(new QLabel(QStringLiteral("Canonical scheme")));
        EditorWidget legacy, canonical;
        TerminalSession first, second;
        TerminalView oldTerminal(first), newTerminal(second);
        left->addWidget(&legacy, 3);
        right->addWidget(&canonical, 3);
        left->addWidget(&oldTerminal, 1);
        right->addWidget(&newTerminal, 1);
        const auto code =
            QByteArray("// Native comment and keyword parity\n#include <string>\nint main() {\n    "
                       "const std::string name = \"FaifoCode\";\n    return 42;\n}\n");
        for (auto* editor : {&legacy, &canonical}) {
            editor->setText(code);
            editor->configureLexerForPath(QStringLiteral("example.cpp"));
        }
        first.feedOutput("\x1b[31mred\x1b[0m  \x1b[32mgreen\x1b[0m  "
                         "\x1b[34mblue\x1b[0m\r\nterminal buffer retained");
        second.feedOutput("\x1b[31mred\x1b[0m  \x1b[32mgreen\x1b[0m  "
                          "\x1b[34mblue\x1b[0m\r\nterminal buffer retained");
        const auto output = qEnvironmentVariable("FAIFOCODE_NATIVE_SCHEME_CAPTURE_DIR");
        QVERIFY(QDir().mkpath(output));
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QCOMPARE(window.screen(), dell);
        for (auto kind : {SchemeKind::Light, SchemeKind::Dark}) {
            theme.setMode(kind == SchemeKind::Light ? ThemeManager::Mode::Light
                                                    : ThemeManager::Mode::Dark);
            const auto scheme = builtinColorScheme(kind);
            legacy.applyTheme(theme.palette());
            canonical.applyColorScheme(scheme);
            oldTerminal.applyTheme(theme.palette());
            newTerminal.applyColorScheme(scheme);
            QTest::qWait(700);
            const auto name =
                kind == SchemeKind::Light ? QStringLiteral("light") : QStringLiteral("dark");
            QVERIFY(window.grab().save(
                QDir(output).filePath(name + QStringLiteral("-native-widgets.png"))));
        }
        qInfo() << "Native display" << dell->name() << dell->model();
    }
    void roleMapping_data() {
        QTest::addColumn<QByteArray>("lexer");
        QTest::addColumn<int>("style");
        QTest::addColumn<QString>("role");
        QTest::newRow("cpp-keyword")
            << QByteArray("cpp") << SCE_C_WORD << QStringLiteral("keyword");
        QTest::newRow("python-comment")
            << QByteArray("python") << SCE_P_COMMENTLINE << QStringLiteral("comment");
        QTest::newRow("json-string")
            << QByteArray("json") << SCE_JSON_STRING << QStringLiteral("string");
        QTest::newRow("python-function")
            << QByteArray("python") << SCE_P_DEFNAME << QStringLiteral("function");
        QTest::newRow("cpp-declaration")
            << QByteArray("cpp") << SCE_C_GLOBALCLASS << QStringLiteral("declaration");
        QTest::newRow("cpp-function")
            << QByteArray("cpp") << ketplus::syntax::identifierStyle::function
            << QStringLiteral("function");
        QTest::newRow("cpp-property")
            << QByteArray("cpp") << ketplus::syntax::identifierStyle::property
            << QStringLiteral("property");
        QTest::newRow("cpp-constant")
            << QByteArray("cpp") << ketplus::syntax::identifierStyle::constant
            << QStringLiteral("constant");
        QTest::newRow("cpp-type-name")
            << QByteArray("cpp") << ketplus::syntax::identifierStyle::type
            << QStringLiteral("type");
        QTest::newRow("cpp-operator")
            << QByteArray("cpp") << SCE_C_OPERATOR << QStringLiteral("operator");
        QTest::newRow("bash-variable")
            << QByteArray("bash") << SCE_SH_SCALAR << QStringLiteral("variable");
    }
    void roleMapping() {
        QFETCH(QByteArray, lexer);
        QFETCH(int, style);
        QFETCH(QString, role);
        auto scheme = builtinColorScheme(SchemeKind::Light);
        scheme.ui["chrome.accent"] = QColor(255, 0, 0);
        scheme.syntax[role] = {QColor(1, 2, 3), true, true, true};
        const auto styles = lexillaSchemeStyles(lexer.toStdString(), scheme);
        QCOMPARE(styles[static_cast<std::size_t>(style)].fg, QColor(1, 2, 3));
        QVERIFY(styles[static_cast<std::size_t>(style)].bold);
        QVERIFY(styles[static_cast<std::size_t>(style)].italic);
        QVERIFY(styles[static_cast<std::size_t>(style)].underline);
    }
    void builtinEditorStateParity() {
        EditorWidget editor;
        editor.configureLexerForPath(QStringLiteral("file.cpp"));
        const auto state = [&] {
            return QList<sptr_t>{
                editor.send(message(Scintilla::Message::StyleGetFore), STYLE_DEFAULT),
                editor.send(message(Scintilla::Message::StyleGetBack), STYLE_DEFAULT),
                editor.send(message(Scintilla::Message::StyleGetFore), STYLE_LINENUMBER),
                editor.send(message(Scintilla::Message::StyleGetBack), STYLE_LINENUMBER),
                editor.send(message(Scintilla::Message::StyleGetFore), SCE_C_WORD),
                editor.send(message(Scintilla::Message::GetCaretFore)),
                editor.send(message(Scintilla::Message::GetCaretLineBack)),
                editor.send(message(Scintilla::Message::GetCaretLineBackAlpha))};
        };
        for (auto kind : {SchemeKind::Light, SchemeKind::Dark}) {
            const auto scheme = builtinColorScheme(kind);
            editor.applyTheme(colorSchemePalette(scheme));
            const auto legacy = state();
            editor.applyColorScheme(scheme);
            QCOMPARE(state(), legacy);
        }
    }
    // An opaque scheme line highlight must not cover the code on the caret's line: the caret line
    // is drawn under the text, its colour blended onto the editor background.
    void caretLineStaysUnderTheText() {
        EditorWidget editor;
        editor.configureLexerForPath(QStringLiteral("file.cpp"));
        auto scheme = builtinColorScheme(SchemeKind::Dark);
        scheme.editor[QStringLiteral("bg")] = QColor(0x12, 0x13, 0x14);
        scheme.editor[QStringLiteral("lineHighlight")] = QColor(0x24, 0x25, 0x26);
        editor.applyColorScheme(scheme);
        QCOMPARE(editor.send(message(Scintilla::Message::GetCaretLineBackAlpha)),
                 sptr_t(SC_ALPHA_NOALPHA));
        QCOMPARE(editor.send(message(Scintilla::Message::GetCaretLineBack)),
                 sptr_t(0x24 | (0x25 << 8) | (0x26 << 16)));
        // A translucent highlight is blended onto the background.
        scheme.editor[QStringLiteral("lineHighlight")] = QColor(0xff, 0xff, 0xff, 0);
        editor.applyColorScheme(scheme);
        QCOMPARE(editor.send(message(Scintilla::Message::GetCaretLineBackAlpha)),
                 sptr_t(SC_ALPHA_NOALPHA));
        QCOMPARE(editor.send(message(Scintilla::Message::GetCaretLineBack)),
                 sptr_t(0x12 | (0x13 << 8) | (0x14 << 16)));
    }
    void typescriptDeclarationsUseTheirOwnRole() {
        EditorWidget editor;
        editor.replaceAllText(QByteArrayLiteral("const forms: Record<string, number> = {};\n"
                                                "export function load() { return forms; }\n"));
        editor.configureLexerForPath(QStringLiteral("forms.ts"));
        const auto styleAt = [&](int position) {
            editor.send(message(Scintilla::Message::Colourise), 0, -1);
            return int(editor.send(message(Scintilla::Message::GetStyleAt), position));
        };
        const auto fore = [&](int style) {
            return int(editor.send(message(Scintilla::Message::StyleGetFore), style));
        };
        const int exportAt = int(QByteArray("const forms: Record<string, number> = {};\n").size());
        QCOMPARE(styleAt(0), SCE_C_GLOBALCLASS);
        QCOMPARE(styleAt(exportAt), SCE_C_WORD);
        QCOMPARE(styleAt(13), SCE_C_WORD2);
        QCOMPARE(styleAt(6), SCE_C_IDENTIFIER);
        for (const auto kind : {SchemeKind::Light, SchemeKind::Dark}) {
            const auto scheme = builtinColorScheme(kind);
            editor.applyColorScheme(scheme);
            QCOMPARE(fore(SCE_C_GLOBALCLASS), rgb(*scheme.syntax.value("declaration").fg));
            QCOMPARE(fore(SCE_C_WORD), rgb(*scheme.syntax.value("keyword").fg));
            QVERIFY(fore(SCE_C_GLOBALCLASS) != fore(SCE_C_WORD));
        }
        // A scheme written before the declaration role shows declarations as keywords.
        auto older = builtinColorScheme(SchemeKind::Dark);
        older.id = QStringLiteral("older-scheme");
        older.syntax.remove(QStringLiteral("declaration"));
        older.syntax[QStringLiteral("keyword")].fg = QColor(10, 20, 30);
        editor.applyColorScheme(older);
        QCOMPARE(fore(SCE_C_GLOBALCLASS), rgb(QColor(10, 20, 30)));
        QCOMPARE(fore(SCE_C_WORD), rgb(QColor(10, 20, 30)));
    }
    void typescriptIdentifiersFollowVsCodeDark2026() {
        EditorWidget editor;
        const QByteArray text = "class BrowserService {\n"
                                "  summarize(nodes) {\n"
                                "    return Buffer.byteLength(nodes.text, LIMITS);\n"
                                "  }\n"
                                "}\n";
        editor.replaceAllText(text);
        editor.configureLexerForPath(QStringLiteral("service.ts"));
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        ColorScheme dark2026;
        for (const auto& scheme : ColorSchemeCatalog(directory.path()).list())
            if (scheme.id == u"builtin.vscode-dark-2026")
                dark2026 = scheme;
        QVERIFY(!dark2026.id.isEmpty());
        editor.applyColorScheme(dark2026);
        editor.send(message(Scintilla::Message::Colourise), 0, -1);
        const auto resolved = resolveColorScheme(dark2026);
        const auto foreAt = [&](const char* word) {
            const auto style =
                editor.send(message(Scintilla::Message::GetStyleAt), text.indexOf(word));
            return int(editor.send(message(Scintilla::Message::StyleGetFore), style));
        };
        const auto role = [&](const char* name) { return rgb(*resolved.syntax.value(name).fg); };
        QCOMPARE(foreAt("BrowserService"), role("type"));
        QCOMPARE(foreAt("Buffer"), role("type"));
        QCOMPARE(foreAt("summarize"), role("function"));
        QCOMPARE(foreAt("byteLength"), role("function"));
        QCOMPARE(foreAt("text"), role("property"));
        QCOMPARE(foreAt("LIMITS"), role("constant"));
        QCOMPARE(foreAt("nodes"), role("variable"));
        QVERIFY(role("function") != role("variable"));
        QVERIFY(role("type") != role("variable"));
        QVERIFY(role("constant") != role("variable"));
        QVERIFY(role("keyword") != role("declaration"));
    }
    void builtinsTellCodeApartByColour() {
        for (const auto kind : {SchemeKind::Light, SchemeKind::Dark}) {
            const auto scheme = builtinColorScheme(kind);
            const auto cpp = lexillaSchemeStyles("cpp", scheme);
            const auto python = lexillaSchemeStyles("python", scheme);
            const auto markdown = lexillaSchemeStyles("markdown", scheme);
            QVERIFY(!cpp[SCE_C_WORD].bold);
            QVERIFY(!cpp[SCE_C_WORD2].bold);
            QVERIFY(cpp[SCE_C_COMMENT].italic);
            QVERIFY(!python[SCE_P_DEFNAME].bold);
            QVERIFY(python[SCE_P_COMMENTLINE].italic);
            QVERIFY(markdown[SCE_MARKDOWN_STRONG1].bold);
            QVERIFY(markdown[SCE_MARKDOWN_HEADER1].bold);
        }
    }
    void builtinEditorsAskForNoHeavierWeight_data() {
        QTest::addColumn<QString>("file");
        for (const char* file : {"a.js", "a.ts", "a.cpp", "a.py", "a.html", "a.json", "a.rs",
                                 "a.sh", "a.css", "a.diff"})
            QTest::newRow(file) << QString::fromLatin1(file);
    }
    // Every style, the brace highlights too: the weight the theme requests, whatever faces the
    // font has.
    void builtinEditorsAskForNoHeavierWeight() {
        QFETCH(QString, file);
        EditorWidget editor;
        editor.configureLexerForPath(file);
        const auto heaviest = [&] {
            sptr_t weight = 0;
            for (int style = 0; style < 256; ++style)
                weight =
                    qMax(weight, editor.send(message(Scintilla::Message::StyleGetWeight), style));
            return weight;
        };
        for (const auto kind : {SchemeKind::Light, SchemeKind::Dark}) {
            editor.applyColorScheme(builtinColorScheme(kind));
            QCOMPARE(heaviest(), sptr_t(QFont::Normal));
        }
        editor.applyTheme(colorSchemePalette(builtinColorScheme(SchemeKind::Light)));
        QCOMPARE(heaviest(), sptr_t(QFont::Normal));
    }
    void boldUsesARealFace_data() {
        QTest::addColumn<QString>("family");
        QTest::addColumn<int>("weight");
        QTest::newRow("stops at Medium") << upToMedium_ << 500;
        QTest::newRow("has a Bold") << QStringLiteral("Porto Faifo Mono") << 700;
    }
    void boldUsesARealFace() {
        QFETCH(QString, family);
        QFETCH(int, weight);
        EditorWidget editor;
        auto settings = EditorSettings::defaults();
        settings.fontFamily = family;
        editor.setEditorSettings(settings);
        editor.configureLexerForPath(QStringLiteral("a.cpp"));
        auto scheme = builtinColorScheme(SchemeKind::Light);
        scheme.syntax["keyword"].bold = true;
        editor.applyColorScheme(scheme);
        QCOMPARE(editor.send(message(Scintilla::Message::StyleGetWeight), SCE_C_WORD),
                 sptr_t(weight));
        editor.configureLexerForPath(QStringLiteral("a.md"));
        QCOMPARE(editor.send(message(Scintilla::Message::StyleGetWeight), SCE_MARKDOWN_STRONG1),
                 sptr_t(weight));
    }
    // An imported bold keyword is drawn with another face and stays on the column grid.
    void braceMatchFollowsTheThemeNotThePalette() {
        EditorWidget editor;
        const auto brace = [&] {
            return editor.send(message(Scintilla::Message::StyleGetFore), STYLE_BRACELIGHT);
        };
        auto palette = colorSchemePalette(builtinColorScheme(SchemeKind::Light));
        palette.accentText = QStringLiteral("#010203"); // no longer read by the editor
        editor.applyTheme(palette);
        QCOMPARE(brace(), sptr_t(rgb(faifo::Tokens::color(u"accent-text", faifo::Theme::Light))));
        // An imported theme keeps its own brace colour.
        auto scheme = builtinColorScheme(SchemeKind::Light);
        scheme.ui[QStringLiteral("chrome.accentText")] = QColor(10, 120, 30);
        editor.applyColorScheme(scheme);
        QCOMPARE(brace(), sptr_t(rgb(QColor(10, 120, 30))));
    }
    void boldIsDrawnAndKeepsColumns_data() { boldUsesARealFace_data(); }
    void boldIsDrawnAndKeepsColumns() {
        QFETCH(QString, family);
        EditorWidget editor;
        auto settings = EditorSettings::defaults();
        settings.fontFamily = family;
        editor.setEditorSettings(settings);
        editor.resize(500, 120);
        editor.replaceAllText(QByteArray("const await return false true |\n"
                                         "nnnnn nnnnn nnnnnn nnnnn nnnn |\n"));
        editor.configureLexerForPath(QStringLiteral("a.js"));
        auto scheme = builtinColorScheme(SchemeKind::Light);
        // Not a built-in, so that only the weight differs between the two renders.
        scheme.id = QStringLiteral("test.bold");
        editor.applyColorScheme(scheme);
        editor.show();
        QVERIFY(QTest::qWaitForWindowExposed(&editor));
        const auto markerX = [&](const int line) {
            const auto end = editor.send(message(Scintilla::Message::GetLineEndPosition), line);
            return editor.send(message(Scintilla::Message::PointXFromPosition), 0, end - 1);
        };
        QCOMPARE(markerX(0), markerX(1));
        const QImage regular = editor.grab().toImage();
        scheme.syntax["keyword"].bold = true;
        editor.applyColorScheme(scheme);
        QCOMPARE(markerX(0), markerX(1));
        QVERIFY(editor.grab().toImage() != regular);
    }
    void editorPreservesDocumentAndUndo() {
        EditorWidget editor;
        editor.resize(500, 250);
        QByteArray content;
        for (int i = 0; i < 60; ++i)
            content += "int value = 1; // line\n";
        editor.replaceAllText(content);
        editor.configureLexerForPath(QStringLiteral("file.cpp"));
        editor.send(message(Scintilla::Message::SetSel), 5, 17);
        editor.send(message(Scintilla::Message::SetFirstVisibleLine), 10);
        const auto* document = &editor.document();
        const auto firstVisible = editor.send(message(Scintilla::Message::GetFirstVisibleLine));
        const auto canUndo = editor.send(message(Scintilla::Message::CanUndo));
        auto scheme = builtinColorScheme(SchemeKind::Dark);
        scheme.syntax["keyword"] = {QColor(11, 22, 33), true, true, true};
        scheme.editor["bg"] = QColor(1, 2, 3);
        scheme.editor["caret"] = QColor(44, 55, 66);
        editor.applyColorScheme(scheme);
        QCOMPARE(&editor.document(), document);
        QCOMPARE(editor.text(), content);
        QCOMPARE(editor.send(message(Scintilla::Message::GetSelectionStart)), sptr_t(5));
        QCOMPARE(editor.send(message(Scintilla::Message::GetSelectionEnd)), sptr_t(17));
        QCOMPARE(editor.send(message(Scintilla::Message::GetFirstVisibleLine)), firstVisible);
        QCOMPARE(editor.send(message(Scintilla::Message::CanUndo)), canUndo);
        QCOMPARE(editor.send(message(Scintilla::Message::StyleGetFore), SCE_C_WORD),
                 sptr_t(rgb(QColor(11, 22, 33))));
        QCOMPARE(editor.send(message(Scintilla::Message::StyleGetBold), SCE_C_WORD), sptr_t(1));
        QCOMPARE(editor.send(message(Scintilla::Message::StyleGetItalic), SCE_C_WORD), sptr_t(1));
        QCOMPARE(editor.send(message(Scintilla::Message::StyleGetUnderline), SCE_C_WORD),
                 sptr_t(1));
        scheme.syntax["keyword"].bold = false;
        scheme.syntax["keyword"].italic = false;
        scheme.syntax["keyword"].underline = false;
        editor.applyColorScheme(scheme);
        QCOMPARE(editor.send(message(Scintilla::Message::StyleGetBold), SCE_C_WORD), sptr_t(0));
        editor.configureLexerForPath(QStringLiteral("file.py"));
        QCOMPARE(editor.send(message(Scintilla::Message::StyleGetFore), SCE_P_WORD),
                 sptr_t(rgb(QColor(11, 22, 33))));
    }
    void terminalPalettePreservesScreenAndSelection() {
        TerminalSession session;
        session.resizeTerminal(6, 50);
        TerminalView view(session);
        session.feedOutput("\x1b[31mhello ANSI\x1b[0m\r\nsecond line");
        view.selectAll();
        const auto text = view.visibleText(), selected = view.selectedText();
        const auto cursor = session.cursorPosition();
        QSignalSpy started(&session, &TerminalSession::started);
        auto scheme = builtinColorScheme(SchemeKind::Dark);
        scheme.terminal["fg"] = QColor(1, 2, 3);
        scheme.terminal["bg"] = QColor(4, 5, 6);
        scheme.terminal["cursor"] = QColor(7, 8, 9);
        for (int i = 0; i < 16; ++i)
            scheme.terminal[QStringLiteral("ansi%1").arg(i)] = QColor(10 + i, 30 + i, 50 + i);
        view.applyColorScheme(scheme);
        QCOMPARE(started.count(), 0);
        QCOMPARE(view.visibleText(), text);
        QCOMPARE(view.selectedText(), selected);
        QCOMPARE(session.cursorPosition().row, cursor.row);
        QCOMPARE(session.cursorPosition().col, cursor.col);
        QCOMPARE(view.viewport()->palette().color(QPalette::Base), QColor(4, 5, 6));
        for (int i = 0; i < 16; ++i) {
            VTermColor color;
            vterm_color_indexed(&color, static_cast<uint8_t>(i));
            session.convertColorToRgb(color);
            QCOMPARE(QColor(color.rgb.red, color.rgb.green, color.rgb.blue),
                     QColor(10 + i, 30 + i, 50 + i));
        }
        auto cell = session.cellAt(0, 0);
        session.convertColorToRgb(cell.fg);
        QCOMPARE(QColor(cell.fg.rgb.red, cell.fg.rgb.green, cell.fg.rgb.blue), QColor(11, 31, 51));
    }

  private:
    QTemporaryDir settings_;
    QString upToMedium_;
};
QTEST_MAIN(SchemeConsumerTest)
#include "SchemeConsumerTest.moc"
