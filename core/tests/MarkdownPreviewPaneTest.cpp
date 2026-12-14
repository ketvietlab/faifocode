#include "preview/MarkdownPreviewPane.h"
#include "FaifoRichRecipes.h"
#include "preview/MermaidDiagramDialog.h"
#include "preview/MermaidRenderer.h"
#include "ui/Theme.h"

#include <QAbstractButton>
#include <QDir>
#include <QFile>
#include <QGraphicsSvgItem>
#include <QGraphicsView>
#include <QImage>
#include <QLabel>
#include <QNativeGestureEvent>
#include <QPainter>
#include <QPointingDevice>
#include <QSvgRenderer>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextLayout>
#include <QTextTable>
#include <QUuid>
#include <QtTest>

class MarkdownPreviewPaneTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() { new faifocode::ThemeManager(*qApp, qApp); }
    void rendersMarkdownFromTheLiveBuffer();
    void appliesReadableDocumentTypography();
    void appliesCustomDocumentTypography();
    void coloursFencedCode();
    void explainsHowToInstallMissingMmdc();
    void discoversMmdcInstalledByNvm();
    void rendersMermaidAndOpensThePopup();
    void rendersMermaidThroughACmdShimInAFolderWithSpaces();
    void opensVectorDiagramWithPanControls();
    void classColoursSurviveQtSvg();
    void sequenceColoursSurviveQtSvg();
    void canonicalSemanticColoursSurviveQtSvg();
    void keepsDiagramRectangleCorners();
    void hslColoursSurviveQtSvg();
};

faifocode::ThemePalette previewTestPalette() {
    faifocode::ThemePalette palette;
    palette.panelBackground = QStringLiteral("#FFFFFF");
    palette.panelSubtle = QStringLiteral("#F7F5F5");
    palette.surfaceRaised = QStringLiteral("#FBFAFA");
    palette.textMain = QStringLiteral("#24262A");
    palette.textSecondary = QStringLiteral("#5A5C5E");
    palette.border = QStringLiteral("#E9E7E8");
    palette.borderStrong = QStringLiteral("#CCCCCD");
    palette.accent = QStringLiteral("#5167C4");
    palette.accentSubtle = QStringLiteral("#EEF0FB");
    palette.accentMuted = QStringLiteral("#DDE2F7");
    return palette;
}

void MarkdownPreviewPaneTest::rendersMarkdownFromTheLiveBuffer() {
    faifocode::MarkdownPreviewPane preview;
    preview.setSource(QStringLiteral("# FaifoCode\n\n- live preview"),
                      QStringLiteral("/tmp/README.md"), faifocode::ThemePalette{});

    auto* browser = preview.findChild<QTextBrowser*>(QStringLiteral("markdownPreviewBrowser"));
    QVERIFY(browser != nullptr);
    QTRY_VERIFY(browser->toPlainText().contains(QStringLiteral("FaifoCode")));
    QVERIFY(browser->toPlainText().contains(QStringLiteral("live preview")));
}

void MarkdownPreviewPaneTest::appliesReadableDocumentTypography() {
    faifocode::MarkdownPreviewPane preview;
    preview.setSource(QStringLiteral(R"(# Heading

A paragraph with **strong text**, *emphasis*, `inline code`, and a [link](https://example.com).

## Section

> A concise quotation that should remain visually separate from the body.

- First item
- Second item

```cpp
EditorSettings settings = EditorSettings::load();
preview.applyTheme(theme.palette());
```

| Area | Status |
| --- | --- |
| Typography | Ready |
)"),
                      QStringLiteral("/tmp/README.md"), previewTestPalette());

    auto* browser = preview.findChild<QTextBrowser*>(QStringLiteral("markdownPreviewBrowser"));
    QVERIFY(browser != nullptr);
    QTRY_VERIFY(browser->toPlainText().contains(QStringLiteral("A paragraph with")));
    QCOMPARE(browser->document()->documentMargin(), 28.0);
    const QString style = browser->document()->defaultStyleSheet();
    QVERIFY(style.contains(QStringLiteral("font-size: 15px")));
    QVERIFY(style.contains(QStringLiteral("line-height: 26px")));
    QVERIFY(style.contains(QStringLiteral("font-size: 24px")));
    QVERIFY(style.contains(QStringLiteral("font-size: 21px")));
    QVERIFY(style.contains(QStringLiteral("border-bottom: 1px solid")));
    QVERIFY(style.contains(QStringLiteral("font-family: \"")));
    QVERIFY(style.contains(QStringLiteral("margin: 0")));

    bool sawCodeBlock = false;
    bool sawInlineCode = false;
    bool sawQuote = false;
    QTextTable* table = nullptr;
    for (QTextBlock block = browser->document()->begin(); block.isValid(); block = block.next()) {
        const bool isHeading = block.blockFormat().headingLevel() > 0;
        const bool isCodeBlock = block.blockFormat().hasProperty(QTextFormat::BlockCodeLanguage) ||
                                 block.blockFormat().hasProperty(QTextFormat::BlockCodeFence);
        QTextTable* currentTable = QTextCursor(block).currentTable();
        const bool isEmptySpacer = block.text().isEmpty() && currentTable == nullptr;
        table = table != nullptr ? table : currentTable;
        const qreal expectedLineHeight =
            isHeading ? (block.blockFormat().headingLevel() == 1 ? 34.0 : 29.0)
                      : (isCodeBlock ? 25.0 : (isEmptySpacer ? 60.0 : 26.0));
        QCOMPARE(block.blockFormat().lineHeight(), expectedLineHeight);
        const auto expectedLineHeightType =
            isEmptySpacer ? QTextBlockFormat::ProportionalHeight : QTextBlockFormat::FixedHeight;
        QCOMPARE(block.blockFormat().lineHeightType(), static_cast<int>(expectedLineHeightType));
        if (isCodeBlock) {
            sawCodeBlock = true;
            QCOMPARE(block.blockFormat().background().style(), Qt::NoBrush);
            const bool previousIsCode =
                block.previous().isValid() &&
                block.previous().blockFormat().hasProperty(QTextFormat::BlockCodeFence);
            const bool nextIsCode =
                block.next().isValid() &&
                block.next().blockFormat().hasProperty(QTextFormat::BlockCodeFence);
            QCOMPARE(block.blockFormat().topMargin(), previousIsCode ? 0.0 : 20.0);
            QCOMPARE(block.blockFormat().bottomMargin(), nextIsCode ? 0.0 : 20.0);
        }
        if (block.blockFormat().intProperty(QTextFormat::BlockQuoteLevel) > 0) {
            sawQuote = true;
            QCOMPARE(block.blockFormat().background().color(), QColor(QStringLiteral("#F7F5F5")));
        }
        for (auto fragment = block.begin(); !fragment.atEnd(); ++fragment) {
            if (fragment.fragment().text() == QStringLiteral("inline code")) {
                sawInlineCode = true;
                QVERIFY(fragment.fragment().charFormat().fontFixedPitch());
                QCOMPARE(fragment.fragment().charFormat().background().style(), Qt::NoBrush);
            }
        }
    }
    QVERIFY(sawCodeBlock);
    QVERIFY(sawInlineCode);
    QVERIFY(sawQuote);
    QVERIFY(table != nullptr);
    QCOMPARE(table->format().width().type(), QTextLength::PercentageLength);
    QCOMPARE(table->format().width().rawValue(), 100.0);
}

void MarkdownPreviewPaneTest::coloursFencedCode() {
    faifocode::MarkdownPreviewPane preview;
    preview.setSource(QStringLiteral("Setup:\n\n"
                                     "```\n"
                                     "MYSQL_IMAGE=docker.io/library/mysql:8.4.3\n"
                                     "for PORT in 3306 5432; do\n"
                                     "  echo \"port $PORT\"\n"
                                     "done\n"
                                     "```\n\n"
                                     "```\n"
                                     "{\"ok\": true}\n"
                                     "```\n\n"
                                     "```bash\n"
                                     "read -r -p 'Host: ' DB_HOST\n"
                                     "```\n"),
                      QStringLiteral("/tmp/setup.md"), faifocode::ThemePalette{});
    auto* browser = preview.findChild<QTextBrowser*>(QStringLiteral("markdownPreviewBrowser"));
    QVERIFY(browser);
    QTRY_VERIFY(browser->toPlainText().contains(QStringLiteral("DB_HOST")));
    const auto blockWith = [&](const QString& text) {
        for (auto block = browser->document()->begin(); block.isValid(); block = block.next())
            if (block.text().contains(text))
                return block;
        return QTextBlock{};
    };
    const auto language = [](const QTextBlock& block) {
        return block.blockFormat().property(QTextFormat::BlockCodeLanguage).toString();
    };
    // An untagged block that reads as shell is coloured as shell, without a custom scheme.
    const auto loop = blockWith(QStringLiteral("for PORT"));
    QCOMPARE(language(loop), QStringLiteral("shell"));
    QTRY_VERIFY(!loop.layout()->formats().isEmpty());
    QCOMPARE(language(blockWith(QStringLiteral("\"ok\""))), QString{});
    const auto tagged = blockWith(QStringLiteral("DB_HOST"));
    QCOMPARE(language(tagged), QStringLiteral("bash"));
    QTRY_VERIFY(!tagged.layout()->formats().isEmpty());
}

void MarkdownPreviewPaneTest::appliesCustomDocumentTypography() {
    faifocode::MarkdownPreviewPane preview;
    preview.setTypography(17, 29);
    preview.setSource(QStringLiteral("# Heading\n\nParagraph\n\n```cpp\nreturn 0;\n```"),
                      QStringLiteral("/tmp/README.md"), previewTestPalette());

    auto* browser = preview.findChild<QTextBrowser*>(QStringLiteral("markdownPreviewBrowser"));
    QVERIFY(browser != nullptr);
    QTRY_VERIFY(browser->toPlainText().contains(QStringLiteral("Paragraph")));
    const QString style = browser->document()->defaultStyleSheet();
    QVERIFY(style.contains(QStringLiteral("font-size: 17px")));
    QVERIFY(style.contains(QStringLiteral("line-height: 29px")));
    QVERIFY(style.contains(QStringLiteral("font-size: 27px")));
    QVERIFY(style.contains(QStringLiteral("font-size: 24px")));

    for (QTextBlock block = browser->document()->begin(); block.isValid(); block = block.next()) {
        const bool isCodeBlock = block.blockFormat().hasProperty(QTextFormat::BlockCodeLanguage) ||
                                 block.blockFormat().hasProperty(QTextFormat::BlockCodeFence);
        const bool isEmptySpacer =
            block.text().isEmpty() && QTextCursor(block).currentTable() == nullptr;
        const qreal expectedLineHeight = block.blockFormat().headingLevel() > 0
                                             ? 38.0
                                             : (isCodeBlock ? 28.0 : (isEmptySpacer ? 60.0 : 29.0));
        QCOMPARE(block.blockFormat().lineHeight(), expectedLineHeight);
        const auto expectedLineHeightType =
            isEmptySpacer ? QTextBlockFormat::ProportionalHeight : QTextBlockFormat::FixedHeight;
        QCOMPARE(block.blockFormat().lineHeightType(), static_cast<int>(expectedLineHeightType));
    }
}

void MarkdownPreviewPaneTest::explainsHowToInstallMissingMmdc() {
    const bool overrideWasSet = qEnvironmentVariableIsSet("FAIFOCODE_MMDC");
    const QByteArray previousOverride = qgetenv("FAIFOCODE_MMDC");
    qputenv("FAIFOCODE_MMDC", QByteArray("/definitely/missing/mmdc"));
    {
        faifocode::MarkdownPreviewPane preview;
        preview.setSource(QStringLiteral("```mermaid\nflowchart LR\nA --> B\n```"),
                          QStringLiteral("/tmp/diagram.md"), faifocode::ThemePalette{});

        auto* notice = preview.findChild<QLabel*>(QStringLiteral("markdownPreviewNotice"));
        auto* browser = preview.findChild<QTextBrowser*>(QStringLiteral("markdownPreviewBrowser"));
        QVERIFY(notice != nullptr);
        QVERIFY(browser != nullptr);
        QTRY_VERIFY(!notice->isHidden());
        QVERIFY(notice->text().contains(QStringLiteral("npm install -g")));
        QVERIFY(browser->toPlainText().contains(QStringLiteral("flowchart LR")));
    }
    if (overrideWasSet) {
        qputenv("FAIFOCODE_MMDC", previousOverride);
    } else {
        qunsetenv("FAIFOCODE_MMDC");
    }
}

void MarkdownPreviewPaneTest::discoversMmdcInstalledByNvm() {
#ifndef Q_OS_UNIX
    QSKIP("The NVM layout is only used on POSIX platforms.");
#else
    QTemporaryDir temporaryHome;
    QVERIFY(temporaryHome.isValid());
    const QString binDirectory =
        temporaryHome.filePath(QStringLiteral(".nvm/versions/node/v24.0.0/bin"));
    QVERIFY(QDir().mkpath(binDirectory));
    const QString executablePath = QDir(binDirectory).filePath(QStringLiteral("mmdc"));
    QFile executable(executablePath);
    QVERIFY(executable.open(QIODevice::WriteOnly));
    const QByteArray script = "#!/bin/sh\nexit 0\n";
    QCOMPARE(executable.write(script), script.size());
    executable.close();
    QVERIFY(executable.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                      QFileDevice::ExeOwner));

    const QByteArray previousHome = qgetenv("HOME");
    const QByteArray previousPath = qgetenv("PATH");
    const bool overrideWasSet = qEnvironmentVariableIsSet("FAIFOCODE_MMDC");
    const QByteArray previousOverride = qgetenv("FAIFOCODE_MMDC");
    qputenv("HOME", temporaryHome.path().toUtf8());
    qputenv("PATH", QByteArray("/usr/bin:/bin"));
    qunsetenv("FAIFOCODE_MMDC");
    QString discoveredPath;
    {
        faifocode::MermaidRenderer renderer;
        discoveredPath = renderer.executablePath();
    }
    qputenv("HOME", previousHome);
    qputenv("PATH", previousPath);
    if (overrideWasSet) {
        qputenv("FAIFOCODE_MMDC", previousOverride);
    } else {
        qunsetenv("FAIFOCODE_MMDC");
    }

    QCOMPARE(discoveredPath, executablePath);
#endif
}

void MarkdownPreviewPaneTest::rendersMermaidAndOpensThePopup() {
#ifndef Q_OS_UNIX
    QSKIP("The lightweight fake mmdc used by this test requires a POSIX shell.");
#else
    QTemporaryDir temporaryDirectory;
    QVERIFY(temporaryDirectory.isValid());
    const QString executablePath = temporaryDirectory.filePath(QStringLiteral("mmdc"));
    QFile executable(executablePath);
    QVERIFY(executable.open(QIODevice::WriteOnly));
    const QByteArray script = R"(#!/bin/sh
output=""
config=""
while [ "$#" -gt 0 ]; do
  if [ "$1" = "-o" ]; then output="$2"; shift 2
  elif [ "$1" = "-c" ]; then config="$2"; shift 2
  else shift
  fi
done
if [ -z "$config" ] || ! grep -q '"stateLabelColor":"#f2f4f7"' "$config"; then
  exit 12
fi
if grep -q '{{' "$config"; then
  exit 15
fi
if ! grep -q '"theme":"redux-dark"' "$config" || ! grep -q '"look":"neo"' "$config"; then
  exit 14
fi
if ! grep -q '"layout":"elk"' "$config" || ! grep -q '.label text{fill:#f2f4f7;}' "$config"; then
  exit 13
fi
printf '%s' '<svg xmlns="http://www.w3.org/2000/svg" width="320" height="160"><rect x="10" y="10" width="300" height="140" fill="#8b5cf6"/></svg>' > "$output"
)";
    QCOMPARE(executable.write(script), script.size());
    executable.close();
    QVERIFY(executable.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                      QFileDevice::ExeOwner));

    const bool overrideWasSet = qEnvironmentVariableIsSet("FAIFOCODE_MMDC");
    const QByteArray previousOverride = qgetenv("FAIFOCODE_MMDC");
    qputenv("FAIFOCODE_MMDC", executablePath.toUtf8());
    {
        faifocode::MarkdownPreviewPane preview;
        faifocode::ThemePalette darkPalette;
        darkPalette.dark = true;
        const QString uniqueNode = QUuid::createUuid().toString(QUuid::WithoutBraces);
        preview.setSource(
            QStringLiteral("```mermaid\nflowchart LR\nA[%1] --> B\n```").arg(uniqueNode),
            temporaryDirectory.filePath(QStringLiteral("diagram.md")), darkPalette);

        auto* browser = preview.findChild<QTextBrowser*>(QStringLiteral("markdownPreviewBrowser"));
        QVERIFY(browser != nullptr);
        QString diagramLink;
        QTRY_VERIFY_WITH_TIMEOUT(
            [&] {
                for (QTextBlock block = browser->document()->begin(); block.isValid();
                     block = block.next()) {
                    for (auto fragment = block.begin(); !fragment.atEnd(); ++fragment) {
                        const QTextCharFormat format = fragment.fragment().charFormat();
                        if (format.isImageFormat() && format.isAnchor()) {
                            diagramLink = format.anchorHref();
                            return diagramLink.startsWith(
                                QStringLiteral("faifocode-mermaid-open:"));
                        }
                    }
                }
                return false;
            }(),
            5000);

        QVERIFY(QMetaObject::invokeMethod(browser, "anchorClicked", Qt::DirectConnection,
                                          Q_ARG(QUrl, QUrl(diagramLink))));
        QTRY_VERIFY(preview.findChild<faifocode::MermaidDiagramDialog*>() != nullptr);
    }
    if (overrideWasSet) {
        qputenv("FAIFOCODE_MMDC", previousOverride);
    } else {
        qunsetenv("FAIFOCODE_MMDC");
    }
#endif
}

void MarkdownPreviewPaneTest::rendersMermaidThroughACmdShimInAFolderWithSpaces() {
#ifndef Q_OS_WIN
    QSKIP("mmdc is an npm .cmd shim run through cmd.exe only on Windows.");
#else
    // The shim's folder has spaces, as a user profile can; the renderer must still start it
    // and pass the -o path through intact.
    QTemporaryDir temporaryDirectory(QDir::tempPath() +
                                     QStringLiteral("/faifocode mermaid XXXXXX"));
    QVERIFY(temporaryDirectory.isValid());
    QVERIFY(QDir().mkpath(temporaryDirectory.filePath(QStringLiteral("npm bin"))));
    const QString executablePath = temporaryDirectory.filePath(QStringLiteral("npm bin/mmdc.cmd"));
    QFile executable(executablePath);
    QVERIFY(executable.open(QIODevice::WriteOnly));
    const QByteArray script =
        "@echo off\r\n"
        ":loop\r\n"
        "if \"%~1\"==\"\" exit /b 9\r\n"
        "if \"%~1\"==\"-o\" goto found\r\n"
        "shift\r\n"
        "goto loop\r\n"
        ":found\r\n"
        "> \"%~2\" echo ^<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"320\" "
        "height=\"160\"^>^<rect x=\"10\" y=\"10\" width=\"300\" height=\"140\" "
        "fill=\"#8b5cf6\"/^>^</svg^>\r\n";
    QCOMPARE(executable.write(script), script.size());
    executable.close();

    const bool overrideWasSet = qEnvironmentVariableIsSet("FAIFOCODE_MMDC");
    const QByteArray previousOverride = qgetenv("FAIFOCODE_MMDC");
    qputenv("FAIFOCODE_MMDC", QDir::toNativeSeparators(executablePath).toUtf8());
    {
        faifocode::MarkdownPreviewPane preview;
        const QString uniqueNode = QUuid::createUuid().toString(QUuid::WithoutBraces);
        preview.setSource(
            QStringLiteral("```mermaid\nflowchart LR\nA[%1] --> B\n```").arg(uniqueNode),
            temporaryDirectory.filePath(QStringLiteral("diagram.md")), faifocode::ThemePalette{});
        auto* browser = preview.findChild<QTextBrowser*>(QStringLiteral("markdownPreviewBrowser"));
        QVERIFY(browser != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(
            [&] {
                for (QTextBlock block = browser->document()->begin(); block.isValid();
                     block = block.next()) {
                    for (auto fragment = block.begin(); !fragment.atEnd(); ++fragment) {
                        const QTextCharFormat format = fragment.fragment().charFormat();
                        if (format.isImageFormat() && format.isAnchor())
                            return format.anchorHref().startsWith(
                                QStringLiteral("faifocode-mermaid-open:"));
                    }
                }
                return false;
            }(),
            15000);
    }
    if (overrideWasSet) {
        qputenv("FAIFOCODE_MMDC", previousOverride);
    } else {
        qunsetenv("FAIFOCODE_MMDC");
    }
#endif
}

void MarkdownPreviewPaneTest::opensVectorDiagramWithPanControls() {
    QTemporaryDir temporaryDirectory;
    QVERIFY(temporaryDirectory.isValid());
    const QString svgPath = temporaryDirectory.filePath(QStringLiteral("diagram.svg"));
    QFile svg(svgPath);
    QVERIFY(svg.open(QIODevice::WriteOnly));
    const QByteArray svgContents =
        R"(<svg xmlns="http://www.w3.org/2000/svg" width="320" height="160">
        <rect x="10" y="10" width="300" height="140" fill="#8b5cf6"/>
    </svg>)";
    QVERIFY(svg.write(svgContents) > 0);
    svg.close();

    faifocode::MermaidDiagramDialog dialog(svgPath, faifocode::ThemePalette{});
    auto* view = dialog.findChild<QGraphicsView*>(QStringLiteral("mermaidDiagramView"));
    auto* zoomIn = dialog.findChild<QAbstractButton*>(QStringLiteral("mermaidZoomIn"));
    QVERIFY(view != nullptr);
    QVERIFY(zoomIn != nullptr);
    QCOMPARE(view->dragMode(), QGraphicsView::ScrollHandDrag);
    QVERIFY(!view->scene()->items().isEmpty());
    QVERIFY(dynamic_cast<QGraphicsSvgItem*>(view->scene()->items().constFirst()) != nullptr);
    const qreal initialScale = view->transform().m11();
    zoomIn->click();
    QVERIFY(view->transform().m11() > initialScale);

    const QPointF position = view->viewport()->rect().center();
    QNativeGestureEvent pinch(Qt::ZoomNativeGesture, QPointingDevice::primaryPointingDevice(), 2,
                              position, position, view->viewport()->mapToGlobal(position.toPoint()),
                              0.25, QPointF{});
    const qreal buttonScale = view->transform().m11();
    QApplication::sendEvent(view->viewport(), &pinch);
    QVERIFY(pinch.isAccepted());
    QVERIFY(view->transform().m11() > buttonScale);
}

// What mermaid-cli writes for `classDef zalo fill:#c0392b,color:#fff` and `class SIG zalo`.
void MarkdownPreviewPaneTest::classColoursSurviveQtSvg() {
    const QByteArray svg =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 40">)"
        R"(<style>#d .node rect{fill:#23282F;}#d .zalo rect{fill:rgb(192, 57, 43)!important;})"
        R"(#d .zalo tspan{fill:rgb(255, 255, 255)!important;}</style><g id="d">)"
        R"(<g class="node default zalo"><rect style="fill:#c0392b !important;stroke:#f1948a !IMPORTANT" )"
        R"(x="0" y="0" width="100" height="40"/>)"
        R"(<text x="5" y="30"><tspan>Say !important; &quot;!important&quot;</tspan></text></g></g></svg>)";
    const QByteArray readable = faifocode::MermaidRenderer::qtReadableSvg(svg);
    QVERIFY(!readable.contains("43)!important;"));
    QVERIFY(!readable.contains("!IMPORTANT"));
    QVERIFY(readable.contains("Say !important; &quot;!important&quot;</tspan>"));

    QSvgRenderer renderer(readable);
    QVERIFY(renderer.isValid());
    QImage image(100, 40, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    renderer.render(&painter);
    painter.end();
    // The class colour, not the black Qt SVG falls back to for `#c0392b !important`.
    QCOMPARE(image.pixelColor(90, 5).name(), QStringLiteral("#c0392b"));
}

void MarkdownPreviewPaneTest::sequenceColoursSurviveQtSvg() {
    const QByteArray svg =
        R"(<svg id="my-svg" xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 40">)"
        R"(<rect x="0" y="0" width="40" height="40" fill="#eaeaea" stroke="#666" class="actor actor-top"/>)"
        R"(<style>#my-svg .actor{stroke:#394985;fill:#252C42;})"
        R"(#my-svg .activation0{fill:#23282F;stroke:#5968DF;}</style>)"
        R"(<rect x="60" y="0" width="40" height="40" fill="#EDF2AE" stroke="#666" class="activation0"/></svg>)";
    QSvgRenderer renderer(faifocode::MermaidRenderer::qtReadableSvg(svg));
    QVERIFY(renderer.isValid());
    QImage image(100, 40, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    renderer.render(&painter);
    painter.end();
    QCOMPARE(image.pixelColor(20, 20).name(), QStringLiteral("#252c42"));
    QCOMPARE(image.pixelColor(80, 20).name(), QStringLiteral("#23282f"));
}

void MarkdownPreviewPaneTest::canonicalSemanticColoursSurviveQtSvg() {
    const QByteArray svg =
        R"(<svg xmlns="http://www.w3.org/2000/svg" id="diagram" viewBox="0 0 100 40">)"
        R"(<style>#diagram .node.kv-positive rect{fill:#223833;stroke:#40c97b;})"
        R"(#diagram .node.kv-danger path{fill:#382b2f;stroke:#ef665c;}</style>)"
        R"(<g class="node kv-positive"><rect width="40" height="40"/></g>)"
        R"(<g class="node kv-danger"><path d="M60 0H100V40H60Z"/></g></svg>)";
    QSvgRenderer renderer(faifocode::MermaidRenderer::qtReadableSvg(svg));
    QVERIFY(renderer.isValid());
    QImage image(100, 40, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    renderer.render(&painter);
    painter.end();
    QCOMPARE(image.pixelColor(20, 20).name(), QStringLiteral("#223833"));
    QCOMPARE(image.pixelColor(80, 20).name(), QStringLiteral("#382b2f"));
}

void MarkdownPreviewPaneTest::keepsDiagramRectangleCorners() {
    const QByteArray svg =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 40">)"
        R"(<rect width="40" height="40" fill="#252c42"/>)"
        R"(<rect x="60" width="40" height="40" rx="10" ry="10" fill="#252c42"/></svg>)";
    const QByteArray readable = faifocode::MermaidRenderer::qtReadableSvg(svg);
    // The mermaid theme owns corner radii: square nodes stay square.
    QVERIFY(readable.contains(R"(<rect width="40" height="40" fill="#252c42"/>)"));
    QVERIFY(readable.contains(R"(rx="10" ry="10")"));
    QSvgRenderer renderer(readable);
    QVERIFY(renderer.isValid());
    QImage image(100, 40, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    renderer.render(&painter);
    painter.end();
    QCOMPARE(image.pixelColor(0, 0).name(), QStringLiteral("#252c42"));
    QCOMPARE(image.pixelColor(60, 0).alpha(), 0);
}

// What the redux themes write: stylesheet colours as hsl(), which Qt SVG paints black.
void MarkdownPreviewPaneTest::hslColoursSurviveQtSvg() {
    const QByteArray svg =
        R"(<svg xmlns="http://www.w3.org/2000/svg" id="d" viewBox="0 0 100 40">)"
        R"(<style>#d .edgeLabel rect{fill:hsl(-120, 0%, 80%);}#d .cluster rect{fill:HSLA(240deg, 50%, 50%, 0.5);})"
        R"(</style><g class="edgeLabel"><rect width="40" height="40"/></g>)"
        R"(<g class="cluster"><rect x="60" width="40" height="40"/></g>)"
        R"(<text x="0" y="30">hsl(0, 0%, 0%)</text></svg>)";
    const QByteArray readable = faifocode::MermaidRenderer::qtReadableSvg(svg);
    QVERIFY(!readable.contains("hsl(-120"));
    QVERIFY(readable.contains(">hsl(0, 0%, 0%)</text>"));
    QCOMPARE(faifocode::MermaidRenderer::qtReadableSvg(readable), readable);
    QSvgRenderer renderer(readable);
    QVERIFY(renderer.isValid());
    QImage image(100, 40, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    renderer.render(&painter);
    painter.end();
    QCOMPARE(image.pixelColor(20, 5).name(), QStringLiteral("#cccccc"));
    QCOMPARE(image.pixelColor(80, 5).name(), QStringLiteral("#4040bf"));
}

QTEST_MAIN(MarkdownPreviewPaneTest)
#include "MarkdownPreviewPaneTest.moc"
