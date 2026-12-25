#include "RenamedFont.h"
#include "preview/MarkdownPreviewPane.h"
#include "preview/MermaidRenderer.h"
#include "ui/BundledFonts.h"
#include "ui/Theme.h"
#include "ui/theme/SchemeDocumentSyntax.h"
#include <QScopeGuard>
#include <QScrollBar>
#include <QSignalSpy>
#include <QSyntaxHighlighter>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextLayout>
#include <QtTest>
using namespace faifocode;
class SchemeRenderingTest : public QObject {
    Q_OBJECT
  private slots:
    void emptyUntitledSourceReplacesThePlaceholder() {
        MarkdownPreviewPane pane;
        const auto palette = colorSchemePalette(builtinColorScheme(SchemeKind::Light));
        pane.showEmpty(palette);
        auto* browser = pane.findChild<QTextBrowser*>();
        QVERIFY(browser);
        QVERIFY(!browser->document()->isEmpty());
        pane.setSource({}, {}, palette);
        QTRY_VERIFY(browser->document()->isEmpty());
    }
    void untaggedShellFencesAreTagged() {
        // Only the fence whose lines read as shell gains a language; adjacent fences stay apart.
        const auto source = QStringLiteral("Setup:\n\n"
                                           "```\n"
                                           "# mysql client\n"
                                           "MYSQL_IMAGE=docker.io/library/mysql:8.4.3\n"
                                           "docker run --rm -i \\\n"
                                           "  -v /ca.pem:/ca.pem:ro,z \\\n"
                                           "  \"$MYSQL_IMAGE\"\n"
                                           "```\n"
                                           "```\n"
                                           "{\"ok\": true}\n"
                                           "```\n"
                                           "~~~bash\n"
                                           "echo tagged\n"
                                           "~~~\n"
                                           "Inline ```echo span``` stays.\n");
        const auto tagged = tagShellFences(source);
        const auto lines = tagged.split(u'\n');
        QCOMPARE(lines.at(2), QStringLiteral("```shell"));
        QCOMPARE(lines.at(9), QStringLiteral("```"));
        QCOMPARE(lines.at(12), QStringLiteral("~~~bash"));
        QCOMPARE(lines.size(), source.split(u'\n').size());
        QCOMPARE(tagShellFences(QStringLiteral("No code here")), QStringLiteral("No code here"));
    }
    void fencedSyntaxRefreshesWithinTheSameDocument_data() {
        QTest::addColumn<QString>("family");
        QTest::addColumn<int>("boldWeight");
        // The bundled faces: offscreen on Windows has no system fonts to choose from.
        QVERIFY(registerBundledFonts().contains(QStringLiteral("Porto Faifo Mono")));
        const QString upToMedium =
            renamedMonoFamily({QStringLiteral("Regular"), QStringLiteral("Medium")}, "Half");
        QVERIFY(!upToMedium.isEmpty());
        QTest::newRow("stops at Medium") << upToMedium << 500;
        QTest::newRow("has a Bold") << QStringLiteral("Porto Faifo Mono") << 700;
    }
    void fencedSyntaxRefreshesWithinTheSameDocument() {
        QFETCH(QString, family);
        QFETCH(int, boldWeight);
        QTextDocument document;
        document.setMarkdown(QStringLiteral("```cpp\nint n = 7; // note\n```"));
        QTextCharFormat codeFont;
        codeFont.setFontFamilies({family});
        QTextCursor cursor(&document);
        cursor.select(QTextCursor::Document);
        cursor.mergeCharFormat(codeFont);
        const auto before = document.toPlainText();
        auto scheme = resolveColorScheme(builtinColorScheme(SchemeKind::Light));
        auto& style = scheme.syntax[QStringLiteral("keyword")];
        style.fg = QColor(11, 22, 33);
        style.bold = style.italic = style.underline = true;
        applySchemeDocumentSyntax(&document, scheme);
        auto* highlighter = document.findChild<QSyntaxHighlighter*>();
        QVERIFY(highlighter);
        const auto keyword = [&] {
            for (const auto& format : document.begin().layout()->formats())
                if (format.start == 0 && format.length == 3)
                    return format.format;
            return QTextCharFormat{};
        };
        QCOMPARE(keyword().foreground().color(), QColor(11, 22, 33));
        QCOMPARE(keyword().fontWeight(), boldWeight);
        QVERIFY(keyword().fontItalic());
        QVERIFY(keyword().fontUnderline());
        style.fg = QColor(44, 55, 66);
        style.bold = style.italic = style.underline = false;
        applySchemeDocumentSyntax(&document, scheme);
        QCOMPARE(document.findChild<QSyntaxHighlighter*>(), highlighter);
        QCOMPARE(keyword().foreground().color(), QColor(44, 55, 66));
        QCOMPARE(keyword().fontWeight(), QFont::Normal);
        QVERIFY(!keyword().fontItalic());
        QVERIFY(!keyword().fontUnderline());
        QCOMPARE(document.toPlainText(), before);
        QSignalSpy changes(&document, &QTextDocument::contentsChanged);
        applySchemeDocumentSyntax(&document, scheme);
        QCOMPARE(changes.size(), 0);
    }
    void mermaidCacheTracksTheColorConfiguration() {
        const auto previous = qgetenv("FAIFOCODE_MMDC");
        const bool wasSet = qEnvironmentVariableIsSet("FAIFOCODE_MMDC");
        const auto restore = qScopeGuard([&] {
            if (wasSet)
                qputenv("FAIFOCODE_MMDC", previous);
            else
                qunsetenv("FAIFOCODE_MMDC");
        });
        qputenv("FAIFOCODE_MMDC", "/missing/mmdc");
        QTemporaryDir directory;
        ThemeManager manager(*qApp, nullptr, directory.path());
        manager.setMode(ThemeManager::Mode::Light);
        MermaidRenderer renderer;
        const auto first = renderer.request(QStringLiteral("graph LR; A-->B"), false).cacheKey;
        auto custom = builtinColorScheme(SchemeKind::Light);
        custom.id = QStringLiteral("custom");
        // The diagrams use mermaid's theme; only the Qt state label fill follows the scheme.
        custom.ui[QStringLiteral("chrome.textMain")] = QColor(11, 22, 33);
        manager.previewColorScheme(custom);
        QTRY_COMPARE(manager.colorScheme().id, QStringLiteral("custom"));
        const auto second = renderer.request(QStringLiteral("graph LR; A-->B"), false).cacheKey;
        QVERIFY(first != second);
        manager.cancelPreview();
        QCOMPARE(renderer.request(QStringLiteral("graph LR; A-->B"), false).cacheKey, first);
    }
    void previewThemePreservesDocumentSelectionAndScroll() {
        QTemporaryDir directory;
        ThemeManager manager(*qApp, nullptr, directory.path());
        manager.setMode(ThemeManager::Mode::Light);
        MarkdownPreviewPane pane;
        pane.resize(420, 320);
        pane.applyColorScheme(manager.colorScheme());
        pane.setSource(QStringLiteral("# Heading\n\nA paragraph.\n\n").repeated(50),
                       QStringLiteral("test.md"), manager.palette());
        pane.show();
        auto* browser = pane.findChild<QTextBrowser*>();
        QVERIFY(browser);
        QTRY_VERIFY(browser->document()->toPlainText().contains(QStringLiteral("Heading")));
        QTRY_VERIFY(browser->verticalScrollBar()->maximum() > 100);
        QCoreApplication::processEvents();
        auto* document = browser->document();
        const auto text = document->toPlainText();
        QTextCursor cursor(document);
        cursor.setPosition(2);
        cursor.setPosition(8, QTextCursor::KeepAnchor);
        browser->setTextCursor(cursor);
        browser->verticalScrollBar()->setValue(browser->verticalScrollBar()->maximum() / 2);
        const auto scroll = browser->verticalScrollBar()->value();
        auto scheme = manager.colorScheme();
        scheme.ui[QStringLiteral("chrome.textMain")] = QColor(22, 33, 44);
        pane.applyColorScheme(scheme);
        QTest::qWait(80);
        QCOMPARE(browser->document(), document);
        QCOMPARE(document->toPlainText(), text);
        QCOMPARE(browser->textCursor().selectionStart(), 2);
        QCOMPARE(browser->textCursor().selectionEnd(), 8);
        QVERIFY(qAbs(browser->verticalScrollBar()->value() - scroll) <= 1);
    }
};
QTEST_MAIN(SchemeRenderingTest)
#include "SchemeRenderingTest.moc"
