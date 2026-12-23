#include "editor/EditorWidget.h"
#include "editor/SyntaxDefinition.h"
#include "workspace/SearchPanel.h"
#include "workspace/WorkspaceSearch.h"

#include <ScintillaMessages.h>

#include <QAbstractButton>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QStringEncoder>
#include <QTemporaryDir>
#include <QtTest>

#include <atomic>

namespace {

constexpr unsigned int message(const Scintilla::Message value) {
    return static_cast<unsigned int>(value);
}

bool writeFile(const QString& path, const QByteArray& content) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
}

} // namespace

class SearchViewTest final : public QObject {
    Q_OBJECT

  private slots:
    void buildsSearchExpressions();
    void searchesTextLineByLine();
    void replacesTextLineByLine();
    void filtersIncludePatterns();
    void readsOnlySearchableFiles();
    void searchesWorkspaceWithOpenBuffers();
    void searchDoesNotFollowSymlinkedFolders();
    void skipsAssetsByFileSuffix();
    void collectsSearchPanelResults();
    void highlightsSelectedWordMatches();
    void convertsLineEndingsAndOverridesSyntax();
    void replacesAllTextAsOneUndoStep();
    void listsSyntaxChoices();
};

void SearchViewTest::buildsSearchExpressions() {
    QString error;
    auto expression = faifocode::buildSearchExpression({.query = QStringLiteral("a.b")}, &error);
    QVERIFY(error.isEmpty());
    QVERIFY(expression.match(QStringLiteral("xa.by")).hasMatch());
    QVERIFY(!expression.match(QStringLiteral("axb")).hasMatch());

    expression = faifocode::buildSearchExpression(
        {.query = QStringLiteral("cat"), .matchCase = true, .wholeWord = true}, &error);
    QVERIFY(expression.match(QStringLiteral("a cat")).hasMatch());
    QVERIFY(!expression.match(QStringLiteral("a Cat")).hasMatch());
    QVERIFY(!expression.match(QStringLiteral("scatter")).hasMatch());

    expression =
        faifocode::buildSearchExpression({.query = QStringLiteral("("), .regex = true}, &error);
    QVERIFY(!error.isEmpty());
    faifocode::buildSearchExpression({}, &error);
    QVERIFY(!error.isEmpty());
}

void SearchViewTest::searchesTextLineByLine() {
    QString error;
    const auto expression =
        faifocode::buildSearchExpression({.query = QStringLiteral("one")}, &error);
    const auto matches =
        faifocode::searchText(QStringLiteral("one two\r\nthree One\n"), expression, 100);

    QCOMPARE(matches.size(), 2);
    QCOMPARE(matches.at(0).line, 1);
    QCOMPARE(matches.at(0).column, 0);
    QCOMPARE(matches.at(0).length, 3);
    QCOMPARE(matches.at(0).preview, QStringLiteral("one two"));
    QCOMPARE(matches.at(1).line, 2);
    QCOMPARE(matches.at(1).column, 6);
    QCOMPARE(faifocode::searchText(QStringLiteral("one one one"), expression, 2).size(), 2);
    const std::atomic_bool cancelled{true};
    QVERIFY(
        faifocode::searchText(QStringLiteral("one\none"), expression, 10, &cancelled).isEmpty());
}

void SearchViewTest::replacesTextLineByLine() {
    QString error;
    int replacements = 0;
    const auto plain = faifocode::buildSearchExpression({.query = QStringLiteral("a.b")}, &error);
    QCOMPARE(faifocode::replaceInText(QStringLiteral("a.b\r\naxb a.b"), plain, QStringLiteral("$1"),
                                      false, &replacements),
             QStringLiteral("$1\r\naxb $1"));
    QCOMPARE(replacements, 2);

    const auto regex = faifocode::buildSearchExpression(
        {.query = QStringLiteral("id=(\\d+)"), .regex = true}, &error);
    QCOMPARE(faifocode::replaceInText(QStringLiteral("id=12 id=3\nnone"), regex,
                                      QStringLiteral("#\\1 $1"), true, &replacements),
             QStringLiteral("#12 12 #3 3\nnone"));
    QCOMPARE(replacements, 2);

    // Empty matches are never listed by search, so replace leaves them alone.
    const auto emptyMatches =
        faifocode::buildSearchExpression({.query = QStringLiteral("x*"), .regex = true}, &error);
    QCOMPARE(faifocode::replaceInText(QStringLiteral("abc\nxx"), emptyMatches, QStringLiteral("-"),
                                      true, &replacements),
             QStringLiteral("abc\n-"));
    QCOMPARE(replacements, 1);

    // A lone CR is a line break too, and is written back unchanged.
    const auto word = faifocode::buildSearchExpression({.query = QStringLiteral("two")}, &error);
    QCOMPARE(faifocode::replaceInText(QStringLiteral("one\rtwo\r\ntwo"), word, QStringLiteral("2"),
                                      false, &replacements),
             QStringLiteral("one\r2\r\n2"));
    const auto classicMac = faifocode::searchText(QStringLiteral("one\rtwo"), word, 10);
    QCOMPARE(classicMac.size(), 1);
    QCOMPARE(classicMac.first().line, 2);
    QCOMPARE(classicMac.first().column, 0);
}

void SearchViewTest::filtersIncludePatterns() {
    QVERIFY(faifocode::matchesIncludePatterns(QStringLiteral("src/a.cpp"), QString()));
    QVERIFY(
        faifocode::matchesIncludePatterns(QStringLiteral("src/a.cpp"), QStringLiteral("*.cpp")));
    QVERIFY(!faifocode::matchesIncludePatterns(QStringLiteral("src/a.h"), QStringLiteral("*.cpp")));
    QVERIFY(
        faifocode::matchesIncludePatterns(QStringLiteral("src/x/y.h"), QStringLiteral("src/**")));
    QVERIFY(faifocode::matchesIncludePatterns(QStringLiteral("src/x/y.h"), QStringLiteral("src/")));
    QVERIFY(
        !faifocode::matchesIncludePatterns(QStringLiteral("lib/src.h"), QStringLiteral("src/**")));
    QVERIFY(faifocode::matchesIncludePatterns(QStringLiteral("docs/a.md"),
                                              QStringLiteral("*.cpp, *.md")));
}

void SearchViewTest::readsOnlySearchableFiles() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString text = directory.filePath(QStringLiteral("text.txt"));
    const QString binary = directory.filePath(QStringLiteral("binary.bin"));
    const QString latin1 = directory.filePath(QStringLiteral("latin1.txt"));
    QVERIFY(writeFile(text, QByteArray("\xEF\xBB\xBFXin ch\xC3\xA0o")));
    QVERIFY(writeFile(binary, QByteArray("abc\0def", 7)));
    QVERIFY(writeFile(latin1, QByteArray("caf\xE9")));

    QString content;
    QVERIFY(faifocode::readSearchableFile(text, &content));
    QCOMPARE(content, QStringLiteral("Xin chào"));
    QVERIFY(!faifocode::readSearchableFile(binary, &content));
    // Decoded as the editor shows them.
    QVERIFY(faifocode::readSearchableFile(latin1, &content));
    QCOMPARE(content, QStringLiteral("café"));
    const QString utf16 = directory.filePath(QStringLiteral("Localizable.strings"));
    QStringEncoder encoder(QStringConverter::Utf16LE);
    QVERIFY(writeFile(utf16, QByteArray("\xFF\xFE", 2) + QByteArray(encoder.encode(QStringLiteral(
                                                             "\"key\" = \"Xin chào\";")))));
    QVERIFY(faifocode::readSearchableFile(utf16, &content));
    QCOMPARE(content, QStringLiteral("\"key\" = \"Xin chào\";"));
    QVERIFY(
        !faifocode::readSearchableFile(directory.filePath(QStringLiteral("missing")), &content));
}

void SearchViewTest::searchDoesNotFollowSymlinkedFolders() {
    QTemporaryDir directory;
    QTemporaryDir outside;
    QVERIFY(directory.isValid() && outside.isValid());
    const QDir root(directory.path());
    const auto git = [&root](const QStringList& arguments) {
        QProcess process;
        process.start(QStringLiteral("git"),
                      QStringList{QStringLiteral("-C"), root.path()} + arguments);
        return process.waitForFinished() && process.exitCode() == 0;
    };
    QVERIFY(git({QStringLiteral("init"), QStringLiteral("-q")}));
    QVERIFY(root.mkpath(QStringLiteral("src")));
    QVERIFY(writeFile(root.filePath(QStringLiteral("src/note.txt")), "needle inside\n"));
    QVERIFY(git({QStringLiteral("add"), QStringLiteral("src/note.txt")}));
    // src/ is replaced by a link out of the workspace while the index still names the file.
    QVERIFY(
        writeFile(QDir(outside.path()).filePath(QStringLiteral("note.txt")), "needle outside\n"));
    QVERIFY(QDir(root.filePath(QStringLiteral("src"))).removeRecursively());
    QVERIFY(QFile::link(outside.path(), root.filePath(QStringLiteral("src"))));

    QString error;
    const faifocode::WorkspaceSearchOptions options{.query = QStringLiteral("needle")};
    const auto expression = faifocode::buildSearchExpression(options, &error);
    QStringList found;
    const auto summary = faifocode::searchWorkspace(
        root.absolutePath(), options, expression, {}, nullptr,
        [&found](const faifocode::WorkspaceSearchFileResult& file) { found.append(file.path); });
    // Replace All works from these results, so the outside file is never listed.
    QVERIFY2(found.isEmpty(), qPrintable(found.join(u',')));
    QCOMPARE(summary.matchCount, 0);
}

void SearchViewTest::skipsAssetsByFileSuffix() {
    QVERIFY(faifocode::hasBinaryFileSuffix(QStringLiteral("output/img/photo.JPG")));
    QVERIFY(faifocode::hasBinaryFileSuffix(QStringLiteral("docs/manual.pdf")));
    QVERIFY(!faifocode::hasBinaryFileSuffix(QStringLiteral("src/main.cpp")));
    QVERIFY(!faifocode::hasBinaryFileSuffix(QStringLiteral("Makefile")));
    // A dot in a folder name says nothing about the file.
    QVERIFY(!faifocode::hasBinaryFileSuffix(QStringLiteral("a.b/README")));

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QDir root(directory.path());
    QVERIFY(writeFile(root.filePath(QStringLiteral("page.html")), "alpha\n"));
    // Text inside an asset is never read, so thousands of images cost nothing to skip.
    QVERIFY(writeFile(root.filePath(QStringLiteral("banner.png")), "alpha\n"));

    QString error;
    const faifocode::WorkspaceSearchOptions options{.query = QStringLiteral("alpha")};
    const auto expression = faifocode::buildSearchExpression(options, &error);
    QStringList found;
    const auto summary =
        faifocode::searchWorkspace(root.absolutePath(), options, expression, {}, nullptr,
                                   [&found](const faifocode::WorkspaceSearchFileResult& file) {
                                       found.append(file.relativePath);
                                   });
    QCOMPARE(found, QStringList{QStringLiteral("page.html")});
    QCOMPARE(summary.fileCount, 1);

    // A caller that already listed the tree searches that list instead of walking again.
    const faifocode::WorkspaceFileList known{{QStringLiteral("page.html")}, false};
    QCOMPARE(faifocode::searchWorkspaceFiles(root.absolutePath(), known, options, expression, {},
                                             nullptr, {})
                 .matchCount,
             1);
}

void SearchViewTest::searchesWorkspaceWithOpenBuffers() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QDir root(directory.path());
    QVERIFY(root.mkpath(QStringLiteral("src")));
    QVERIFY(writeFile(root.filePath(QStringLiteral("a.txt")), "hello\n"));
    QVERIFY(writeFile(root.filePath(QStringLiteral("src/b.cpp")), "hello world\n"));
    QVERIFY(writeFile(root.filePath(QStringLiteral("data.bin")), QByteArray("hello\0", 6)));

    QString error;
    const faifocode::WorkspaceSearchOptions options{.query = QStringLiteral("hello")};
    const auto expression = faifocode::buildSearchExpression(options, &error);
    // Keys are canonical paths, as MainWindow builds them; macOS temp folders are symlinks.
    const QHash<QString, QString> buffers{
        {QFileInfo(root.absoluteFilePath(QStringLiteral("src/b.cpp"))).canonicalFilePath(),
         QStringLiteral("bye")}};

    QStringList found;
    const auto summary =
        faifocode::searchWorkspace(root.absolutePath(), options, expression, buffers, nullptr,
                                   [&found](const faifocode::WorkspaceSearchFileResult& file) {
                                       found.append(file.relativePath);
                                   });
    QCOMPARE(found, QStringList{QStringLiteral("a.txt")});
    QCOMPARE(summary.fileCount, 1);
    QCOMPARE(summary.matchCount, 1);

    auto filtered = options;
    filtered.includePatterns = QStringLiteral("*.cpp");
    QCOMPARE(faifocode::searchWorkspace(root.absolutePath(), filtered, expression, {}, nullptr, {})
                 .fileCount,
             1);
    // A leading `!` leaves files out; a name without a slash matches a folder too.
    filtered.includePatterns = QStringLiteral("!src");
    QStringList included;
    faifocode::searchWorkspace(root.absolutePath(), filtered, expression, {}, nullptr,
                               [&included](const faifocode::WorkspaceSearchFileResult& file) {
                                   included.append(file.relativePath);
                               });
    QCOMPARE(included, QStringList{QStringLiteral("a.txt")});
    filtered.includePatterns = QStringLiteral("src, !*.txt");
    QCOMPARE(faifocode::searchWorkspace(root.absolutePath(), filtered, expression, {}, nullptr, {})
                 .fileCount,
             1);
    filtered.includePatterns = QStringLiteral("*.txt, !a.txt");
    QCOMPARE(faifocode::searchWorkspace(root.absolutePath(), filtered, expression, {}, nullptr, {})
                 .fileCount,
             0);

    const std::atomic_bool cancelled{true};
    QCOMPARE(
        faifocode::searchWorkspace(root.absolutePath(), options, expression, {}, &cancelled, {})
            .matchCount,
        0);
}

void SearchViewTest::collectsSearchPanelResults() {
    faifocode::SearchPanel panel;
    panel.addFileResult(
        {QStringLiteral("/tmp/a.txt"),
         QStringLiteral("a.txt"),
         {{1, 0, 5, QStringLiteral("hello")}, {3, 2, 5, QStringLiteral("  hello")}}});
    panel.addFileResult({QStringLiteral("/tmp/b.txt"),
                         QStringLiteral("b.txt"),
                         {{2, 0, 5, QStringLiteral("hello")}}});

    QCOMPARE(panel.resultPaths(),
             QStringList({QStringLiteral("/tmp/a.txt"), QStringLiteral("/tmp/b.txt")}));
    QCOMPARE(panel.resultMatchCount(), 3);
    auto* replaceAll = panel.findChild<QAbstractButton*>(QStringLiteral("searchReplaceAllButton"));
    QVERIFY(replaceAll != nullptr);
    QVERIFY(replaceAll->isEnabled());
    // Past the match limit the list is not every match, so Replace All waits for a narrower search.
    panel.setResultsTruncated(true);
    QVERIFY(panel.resultsTruncated());
    QVERIFY(!replaceAll->isEnabled());
    panel.clearResults();
    QVERIFY(panel.resultPaths().isEmpty());
    QCOMPARE(panel.resultMatchCount(), 0);
    QVERIFY(!panel.resultsTruncated());
}

void SearchViewTest::highlightsSelectedWordMatches() {
    constexpr uptr_t selectionIndicator = 9;
    faifocode::EditorWidget editor;
    editor.setText("foo bar foo foobar");

    editor.send(message(Scintilla::Message::SetSel), 0, 3);
    QCOMPARE(editor.highlightSelectionMatches(), 1);
    QCOMPARE(editor.send(message(Scintilla::Message::IndicatorValueAt), selectionIndicator, 8), 1);
    QCOMPARE(editor.send(message(Scintilla::Message::IndicatorValueAt), selectionIndicator, 12), 0);

    editor.send(message(Scintilla::Message::SetSel), 0, 2);
    QCOMPARE(editor.highlightSelectionMatches(), 0);
    QCOMPARE(editor.send(message(Scintilla::Message::IndicatorValueAt), selectionIndicator, 8), 0);

    auto options = editor.viewOptions();
    options.highlightSelectionMatches = false;
    editor.setViewOptions(options);
    editor.send(message(Scintilla::Message::SetSel), 0, 3);
    QCOMPARE(editor.highlightSelectionMatches(), 0);
}

void SearchViewTest::convertsLineEndingsAndOverridesSyntax() {
    faifocode::EditorWidget editor;
    editor.setText("a\nb");
    QCOMPARE(editor.lineEnding(), faifocode::LineEnding::Lf);
    editor.setLineEnding(faifocode::LineEnding::CrLf);
    QCOMPARE(editor.text(), QByteArray("a\r\nb"));
    QCOMPARE(editor.lineEnding(), faifocode::LineEnding::CrLf);
    editor.undoEdit();
    QCOMPARE(editor.text(), QByteArray("a\nb"));

    editor.configureLexerForPath(QStringLiteral("notes.txt"));
    QCOMPARE(editor.syntaxName(), QStringLiteral("plain"));
    editor.setSyntaxOverride(QStringLiteral("python"));
    QCOMPARE(editor.syntaxName(), QStringLiteral("python"));
    QCOMPARE(editor.syntaxOverride(), QStringLiteral("python"));
    editor.configureLexerForPath(QStringLiteral("renamed.txt"));
    QCOMPARE(editor.syntaxName(), QStringLiteral("python"));

    editor.setSyntaxOverride(QStringLiteral("not-a-language"));
    QVERIFY(editor.syntaxOverride().isEmpty());
    editor.configureLexerForPath(QStringLiteral("notes.txt"));
    QCOMPARE(editor.syntaxName(), QStringLiteral("plain"));
}

void SearchViewTest::replacesAllTextAsOneUndoStep() {
    faifocode::EditorWidget editor;
    editor.setText("x\n\xC3\xA1 y");

    editor.replaceAllText("changed");
    QCOMPARE(editor.text(), QByteArray("changed"));
    QVERIFY(editor.document().isModified());
    editor.undoEdit();
    QCOMPARE(editor.text(), QByteArray("x\n\xC3\xA1 y"));

    editor.selectTextRange(2, 2, 1);
    QCOMPARE(editor.selectedText(), QStringLiteral("y"));
}

void SearchViewTest::listsSyntaxChoices() {
    const auto& choices = faifocode::syntaxChoices();
    QVERIFY(choices.size() >= 28);
    for (std::size_t index = 1; index < choices.size(); ++index) {
        QVERIFY(QLatin1String(choices[index - 1].displayName)
                    .compare(QLatin1String(choices[index].displayName), Qt::CaseInsensitive) <= 0);
    }
    QVERIFY(faifocode::syntaxDefinitionByName(QStringLiteral("rust")) != nullptr);
    QVERIFY(faifocode::syntaxDefinitionByName(QStringLiteral("nope")) == nullptr);
    QCOMPARE(faifocode::syntaxDisplayName(QStringLiteral("c-cpp")), QStringLiteral("C / C++"));
}

QTEST_MAIN(SearchViewTest)
#include "SearchViewTest.moc"
