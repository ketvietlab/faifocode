#include "codeintel/CodeIndexStore.h"
#include "codeintel/HoverContent.h"
#include "codeintel/LineMap.h"
#include "codeintel/ScipIndexer.h"
#include "codeintel/ScipLookup.h"

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QtTest>

using namespace ketplus::codeintel;

namespace {

QString fixtureDir() { return QStringLiteral(SCIP_FIXTURE_DIR); }

QByteArray readFile(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool writeFile(const QString& path, const QByteArray& content) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
}

bool git(const QString& directory, const QStringList& arguments) {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start(QStringLiteral("git"),
                  QStringList{QStringLiteral("-c"), QStringLiteral("user.name=Test"),
                              QStringLiteral("-c"), QStringLiteral("user.email=test@example.com"),
                              QStringLiteral("-c"), QStringLiteral("commit.gpgsign=false")} +
                      arguments);
    return process.waitForFinished(20000) && process.exitCode() == 0;
}

// A checkout with the fixture's sources committed, and the fixture index stored for HEAD.
struct Checkout final {
    QTemporaryDir repository;
    QTemporaryDir store;
    std::optional<RepositoryState> state;

    bool create() {
        const QString root = repository.path();
        if (!git(root, {QStringLiteral("init"), QStringLiteral("-q")}))
            return false;
        for (const char* file : {"src/greet.ts", "src/main.ts"}) {
            const QString name = QString::fromLatin1(file);
            if (!writeFile(QDir(root).filePath(name), readFile(QDir(fixtureDir()).filePath(name))))
                return false;
        }
        if (!git(root, {QStringLiteral("add"), QStringLiteral(".")}) ||
            !git(root, {QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("one")}))
            return false;
        state = readRepositoryState(QDir(root).filePath(QStringLiteral("src/main.ts")));
        if (!state)
            return false;
        const CodeIndexStore codeIndex(store.path());
        const QString directory = codeIndex.directoryFor(*state, state->head, {});
        IndexManifest manifest;
        manifest.indexer = QStringLiteral("scip-typescript");
        manifest.language = QStringLiteral("typescript");
        manifest.commit = state->head;
        for (const char* file : {"src/greet.ts", "src/main.ts"}) {
            const QString name = QString::fromLatin1(file);
            manifest.files.insert(name, gitBlobId(readFile(QDir(root).filePath(name))));
        }
        return writeFile(QDir(directory).filePath(QStringLiteral("manifest.json")),
                         manifest.toJson()) &&
               writeFile(QDir(directory).filePath(QStringLiteral("typescript.scip")),
                         readFile(QDir(fixtureDir()).filePath(QStringLiteral("index.scip"))));
    }

    [[nodiscard]] QString path(const char* file) const {
        return QDir(repository.path()).filePath(QString::fromLatin1(file));
    }
};

} // namespace

class CodeIntelTest final : public QObject {
    Q_OBJECT

  private slots:
    void lineMapFollowsInsertedAndDeletedLines() {
        const LineMap same("a\nb\nc\n", "a\nb\nc\n");
        QVERIFY(same.valid());
        QCOMPARE(same.toNewer(1), std::optional<int>(1));

        const LineMap map("a\nb\nc\nd\n", "x\na\nc\nd\ny\n");
        QVERIFY(map.valid());
        QCOMPARE(map.toNewer(0), std::optional<int>(1));
        QCOMPARE(map.toNewer(1), std::nullopt); // `b` was deleted
        QCOMPARE(map.toNewer(2), std::optional<int>(2));
        QCOMPARE(map.toOlder(3), std::optional<int>(3));
        QCOMPARE(map.toOlder(0), std::nullopt); // `x` is new
        QCOMPARE(map.toOlder(4), std::nullopt);
    }

    void lineMapGivesUpOnLargeRewrites() {
        QByteArray older;
        QByteArray newer;
        for (int i = 0; i < 400; ++i) {
            older += "old " + QByteArray::number(i) + '\n';
            newer += "new " + QByteArray::number(i) + '\n';
        }
        const LineMap map(older, newer, 100);
        QVERIFY(!map.valid());
        QCOMPARE(map.toNewer(0), std::nullopt);
    }

    void docCommentsBecomeMarkdown() {
        const QString comment = QStringLiteral("/**\n"
                                               " * Adds two numbers.\n"
                                               " *\n"
                                               " * @param {number} a - the first\n"
                                               " * @param [b=1] the second,\n"
                                               " *   continued\n"
                                               " * @returns the sum\n"
                                               " */");
        QCOMPARE(docCommentMarkdown(comment),
                 QStringLiteral("Adds two numbers.\n\n"
                                "*@param* `a` — the first\n\n"
                                "*@param* `b` — the second, continued\n\n"
                                "*@returns* — the sum"));
        QCOMPARE(docCommentMarkdown(comment, QStringLiteral("b")),
                 QStringLiteral("the second, continued"));
        QCOMPARE(docCommentMarkdown(comment, QStringLiteral("c")), QString());
        QCOMPARE(docCommentMarkdown(QStringLiteral("// one\n// two")), QStringLiteral("one\ntwo"));
    }

    void localHoverReadsAsWritten() {
        LocalHoverInput parameter;
        parameter.kind = LocalHoverInput::Kind::parameter;
        parameter.name = QStringLiteral("name");
        parameter.signature = QStringLiteral("name:   string");
        parameter.comment = QStringLiteral("/** @param name who to greet */");
        parameter.language = QStringLiteral("typescript");
        HoverContent content = localHover(parameter);
        QCOMPARE(content.code, QStringLiteral("(parameter) name: string"));
        QCOMPARE(content.markdown, QStringLiteral("who to greet"));
        QCOMPARE(content.language, QStringLiteral("typescript"));

        LocalHoverInput function;
        function.kind = LocalHoverInput::Kind::function;
        function.signature =
            QStringLiteral("function f(\n        a: number,\n        b: string\n    ): void");
        function.comment = QStringLiteral("/** Does f. */");
        content = localHover(function);
        QCOMPARE(content.code,
                 QStringLiteral("function f(\n    a: number,\n    b: string\n): void"));
        QCOMPARE(content.markdown, QStringLiteral("Does f."));

        LocalHoverInput declarator;
        declarator.signature = QStringLiteral("second = 2");
        QCOMPARE(localHover(declarator).code, QStringLiteral("(local) second = 2"));
    }

    void trimCodeCutsLongCode() {
        QStringList lines;
        for (int i = 0; i < 30; ++i)
            lines << QStringLiteral("line %1").arg(i);
        const QStringList trimmed =
            trimCode(lines.join(QLatin1Char('\n'))).split(QLatin1Char('\n'));
        QCOMPARE(trimmed.size(), maxHoverCodeLines);
        QCOMPARE(trimmed.last(), QStringLiteral("…"));
    }

    void scipHoverDropsTheRepeatedSignature() {
        ScipSymbol symbol;
        symbol.signature = "function greet(name: string): string";
        symbol.signatureLanguage = "typescript";
        symbol.documentation = {"```ts\nfunction greet(name: string): string\n```",
                                "Greets someone by name."};
        HoverContent content = scipHover(symbol, QStringLiteral("javascript"));
        QCOMPARE(content.code, QStringLiteral("function greet(name: string): string"));
        QCOMPARE(content.language, QStringLiteral("typescript"));
        QCOMPARE(content.markdown, QStringLiteral("Greets someone by name."));

        // Older indexers put the signature only in a fence.
        ScipSymbol fenced;
        fenced.documentation = {"```ts\nconst x: number\n```", "The x."};
        content = scipHover(fenced, QStringLiteral("typescript"));
        QCOMPARE(content.code, QStringLiteral("const x: number"));
        QCOMPARE(content.language, QStringLiteral("typescript"));
        QCOMPARE(content.markdown, QStringLiteral("The x."));
    }

    void manifestRoundTrips() {
        IndexManifest manifest;
        manifest.indexer = QStringLiteral("scip-typescript");
        manifest.indexerVersion = QStringLiteral("0.6.2");
        manifest.language = QStringLiteral("typescript");
        manifest.commit = QString(40, QLatin1Char('a'));
        manifest.project = QStringLiteral("web");
        manifest.started = QDateTime::fromSecsSinceEpoch(1700000000, QTimeZone::UTC);
        manifest.finished = manifest.started.addSecs(30);
        manifest.files.insert(QStringLiteral("src/a.ts"), QByteArray(40, 'b'));
        const auto read = IndexManifest::fromJson(manifest.toJson());
        QVERIFY(read);
        QCOMPARE(read->commit, manifest.commit);
        QCOMPARE(read->project, manifest.project);
        QCOMPARE(read->finished, manifest.finished);
        QCOMPARE(read->files, manifest.files);
        QVERIFY(!IndexManifest::fromJson("{\"version\": 2}"));
        QVERIFY(!IndexManifest::fromJson("not json"));
    }

    void storeKeysAreStable() {
        QCOMPARE(CodeIndexStore::projectKey({}), QStringLiteral("root"));
        const QString key = CodeIndexStore::projectKey(QStringLiteral("apps/web site"));
        QVERIFY(key.startsWith(QStringLiteral("web_site-")));
        QCOMPARE(CodeIndexStore::repositoryId(QStringLiteral("/a/.git")).size(), 16);
        QCOMPARE(gitBlobId("hello\n"), QByteArray("ce013625030ba8dba906f756967f9e9ca394464a"));
    }

    void lookupFindsHoverInTheStore() {
        if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty())
            QSKIP("git is not installed");
        Checkout checkout;
        QVERIFY(checkout.create());
        ScipLookup lookup(checkout.store.path());
        const QString main = checkout.path("src/main.ts");
        const QByteArray text = readFile(main);

        ScipHoverResult result = lookup.hoverAt(main, text, 1, 18);
        QCOMPARE(result.status, ScipHoverResult::Status::found);
        QVERIFY(!result.stale);
        QCOMPARE(result.commit, checkout.state->head);
        QCOMPARE(result.content.code, QStringLiteral("function greet(name: string): string"));
        QCOMPARE(result.content.markdown, QStringLiteral("Greets someone by name."));
        QVERIFY(result.content.footer.isEmpty());
        QCOMPARE(lookup.openIndexCount(), 1);

        QCOMPARE(lookup.hoverAt(main, text, 1, 14).status, ScipHoverResult::Status::notFound);

        // Two lines added above: the index still answers, through the line map, and says the
        // file changed since.
        const QByteArray edited = "// one\n// two\n" + text;
        result = lookup.hoverAt(main, edited, 3, 18);
        QCOMPARE(result.status, ScipHoverResult::Status::found);
        QVERIFY(result.stale);
        QCOMPARE(result.content.code, QStringLiteral("function greet(name: string): string"));
        QVERIFY(result.content.footer.contains(checkout.state->head.left(7)));
        // The changed line itself has no answer.
        const QByteArray changedLine = QByteArray(text).replace("\"world\"", "\"you\"");
        QCOMPARE(lookup.hoverAt(main, changedLine, 1, 18).status,
                 ScipHoverResult::Status::notFound);

        lookup.releaseIdle(true);
        QCOMPARE(lookup.openIndexCount(), 0);
    }

    void lookupUsesAnAncestorsIndex() {
        if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty())
            QSKIP("git is not installed");
        Checkout checkout;
        QVERIFY(checkout.create());
        // A new commit that does not touch main.ts: the parent's index still serves it.
        QVERIFY(writeFile(checkout.path("README.md"), "readme\n"));
        QVERIFY(git(checkout.repository.path(), {QStringLiteral("add"), QStringLiteral(".")}));
        QVERIFY(git(checkout.repository.path(),
                    {QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("two")}));
        ScipLookup lookup(checkout.store.path());
        const QString main = checkout.path("src/main.ts");
        const ScipHoverResult result = lookup.hoverAt(main, readFile(main), 1, 18);
        QCOMPARE(result.status, ScipHoverResult::Status::found);
        QCOMPARE(result.commit, checkout.state->head);
        QVERIFY(!result.stale);

        ScipLookup empty(checkout.store.path() + QStringLiteral("/nothing"));
        QCOMPARE(empty.hoverAt(main, readFile(main), 1, 18).status,
                 ScipHoverResult::Status::noIndex);
    }

    void lookupOutsideGitAnswersNothing() {
        QTemporaryDir directory;
        const QString file = QDir(directory.path()).filePath(QStringLiteral("a.ts"));
        QVERIFY(writeFile(file, "const a = 1;\n"));
        ScipLookup lookup(directory.path() + QStringLiteral("/store"));
        QCOMPARE(lookup.hoverAt(file, "const a = 1;\n", 0, 6).status,
                 ScipHoverResult::Status::notInGit);
    }

    void resolvesThePackageScriptBehindABin() {
        QTemporaryDir prefix;
        const QDir root(prefix.path());
        const QString package =
            root.filePath(QStringLiteral("lib/node_modules/@sourcegraph/scip-typescript"));
        QVERIFY(writeFile(package + QStringLiteral("/package.json"),
                          R"({"name": "@sourcegraph/scip-typescript", "version": "0.6.2",
                              "bin": {"scip-typescript": "dist/src/main.js"}})"));
        QVERIFY(writeFile(package + QStringLiteral("/dist/src/main.js"), "// main\n"));
        const QString expected = QDir::cleanPath(package + QStringLiteral("/dist/src/main.js"));

        // A Unix bin link into the package.
        QVERIFY(root.mkpath(QStringLiteral("bin")));
        const QString link = root.filePath(QStringLiteral("bin/scip-typescript"));
        QVERIFY(QFile::link(package + QStringLiteral("/dist/src/main.js"), link));
        auto script = resolvePackageScript(link, QStringLiteral("@sourcegraph/scip-typescript"));
        QVERIFY(script);
        QCOMPARE(QFileInfo(*script).canonicalFilePath(), QFileInfo(expected).canonicalFilePath());

        // A Windows npm shim: `scip-typescript.cmd` beside `node_modules`.
        const QString shimDirectory = root.filePath(QStringLiteral("npm"));
        QVERIFY(writeFile(shimDirectory + QStringLiteral("/scip-typescript.cmd"), "@echo off\n"));
        const QString shimPackage =
            shimDirectory + QStringLiteral("/node_modules/@sourcegraph/scip-typescript");
        QVERIFY(writeFile(shimPackage + QStringLiteral("/package.json"),
                          R"({"name": "@sourcegraph/scip-typescript",
                              "bin": "dist/src/main.js"})"));
        QVERIFY(writeFile(shimPackage + QStringLiteral("/dist/src/main.js"), "// main\n"));
        script = resolvePackageScript(shimDirectory + QStringLiteral("/scip-typescript.cmd"),
                                      QStringLiteral("@sourcegraph/scip-typescript"));
        QVERIFY(script);
        QCOMPARE(*script, QDir::cleanPath(shimPackage + QStringLiteral("/dist/src/main.js")));

        QVERIFY(!resolvePackageScript(root.filePath(QStringLiteral("missing")),
                                      QStringLiteral("@sourcegraph/scip-typescript")));
    }
};

QTEST_GUILESS_MAIN(CodeIntelTest)
#include "CodeIntelTest.moc"
