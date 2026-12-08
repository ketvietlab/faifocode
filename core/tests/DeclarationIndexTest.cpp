#include "codeindex/DeclarationIndex.h"
#include "codeindex/ModuleResolver.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest>

using namespace faifocode;
using namespace faifocode::codeindex;

namespace {

bool writeFile(const QString& path, const QByteArray& content) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
}

bool copyTree(const QString& from, const QString& to) {
    const QDir source(from);
    QDir().mkpath(to);
    for (const QFileInfo& entry :
         source.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden)) {
        // The repository ignores node_modules, so the fixture keeps it under another name.
        const QString name = entry.fileName() == QLatin1String("installed_modules")
                                 ? QStringLiteral("node_modules")
                                 : entry.fileName();
        const QString target = to + QLatin1Char('/') + name;
        if (entry.isDir() ? !copyTree(entry.filePath(), target)
                          : !QFile::copy(entry.filePath(), target))
            return false;
    }
    return true;
}

ketplus::syntax::ModuleImport import(const char* name, const char* specifier) {
    return {name, name, specifier};
}

// A small workspace: an app with tsconfig paths, a workspace package with `exports`, a barrel
// that re-exports, and a package installed in node_modules.
struct Workspace final {
    QTemporaryDir directory;
    QString root;

    bool create() {
        root = QFileInfo(directory.path()).canonicalFilePath();
        return copyTree(QStringLiteral(DECLARATION_FIXTURE_DIR) + QStringLiteral("/workspace"),
                        root);
    }

    QString file(const QString& path) const { return root + QLatin1Char('/') + path; }
};

} // namespace

class DeclarationIndexTest final : public QObject {
    Q_OBJECT

  private slots:
    void resolvesLikeTheCompiler() {
        Workspace workspace;
        QVERIFY(workspace.create());
        ModuleResolver resolver;
        const QString main = workspace.file("apps/web/src/main.ts");
        QCOMPARE(resolver.resolve(main, "./math.js"), workspace.file("apps/web/src/math.ts"));
        QCOMPARE(resolver.resolve(main, "./math"), workspace.file("apps/web/src/math.ts"));
        QCOMPARE(resolver.resolve(main, "./util"), workspace.file("apps/web/src/util/index.ts"));
        QCOMPARE(resolver.resolve(main, "@app/math"), workspace.file("apps/web/src/math.ts"));
        QCOMPARE(resolver.resolve(main, "@app"), workspace.file("apps/web/src/index.ts"));
        QCOMPARE(resolver.resolve(main, "src/util"), workspace.file("apps/web/src/util/index.ts"));
        QCOMPARE(resolver.resolve(main, "@demo/shapes"),
                 workspace.file("packages/shapes/src/index.ts"));
        QCOMPARE(resolver.resolve(main, "@demo/shapes/circle"),
                 workspace.file("packages/shapes/src/circle.ts"));
        QCOMPARE(resolver.resolve(main, "left-pad"),
                 workspace.file("node_modules/left-pad/index.d.ts"));
        // Declaration files whose specifiers name the `.ts` sources.
        QCOMPARE(resolver.resolve(main, "kit"), workspace.file("node_modules/kit/dist/index.d.ts"));
        QCOMPARE(
            resolver.resolve(workspace.file("node_modules/kit/dist/index.d.ts"), "./server/fn.ts"),
            workspace.file("node_modules/kit/dist/server/fn.d.ts"));
        QVERIFY(!resolver.resolve(main, "node:fs"));
        QVERIFY(!resolver.resolve(main, "./missing"));
        QVERIFY(!resolver.resolve(main, "not-installed"));
    }

    void looksUpThroughReexports() {
        Workspace workspace;
        QVERIFY(workspace.create());
        DeclarationIndex index(workspace.file(".store/declarations.sqlite"));
        const QString main = workspace.file("apps/web/src/main.ts");

        auto found = index.lookup(main, import("add", "./math.js"));
        QVERIFY(found);
        QCOMPARE(found->signature, QStringLiteral("function add(a: number, b: number)"));
        QCOMPARE(found->comment, QStringLiteral("/** Adds. */"));
        QCOMPARE(found->kind, ketplus::syntax::LocalKind::function);
        QCOMPARE(found->filePath, workspace.file("apps/web/src/math.ts"));

        found = index.lookup(main, import("add", "@app")); // export * from './math'
        QVERIFY(found);
        QCOMPARE(found->filePath, workspace.file("apps/web/src/math.ts"));
        found = index.lookup(main, {"plus", "plus", "@app"}); // export { add as plus }
        QVERIFY(found && found->name == QStringLiteral("add"));
        found = index.lookup(main, {"Main", "Main", "@app"}); // a default export, renamed
        QVERIFY(found);
        QVERIFY(found->signature.startsWith(QStringLiteral("function MainView(")));
        QCOMPARE(found->comment, QStringLiteral("/** The main view. */"));

        // An imported name exported again: `import { Circle } ...; export { Circle }`.
        found = index.lookup(main, import("Circle", "@demo/shapes"));
        QVERIFY(found);
        QCOMPARE(found->signature, QStringLiteral("class Circle"));
        QCOMPARE(found->filePath, workspace.file("packages/shapes/src/circle.ts"));
        QVERIFY(index.lookup(main, import("Shape", "@demo/shapes")));
        found = index.lookup(main, import("leftPad", "left-pad"));
        QVERIFY(found && found->signature.contains(QStringLiteral("leftPad(text: string")));

        found = index.lookup(main, import("defineFn", "kit"));
        QVERIFY(found);
        QCOMPARE(found->signature, QStringLiteral("function defineFn(spec: Row): Row"));
        QCOMPARE(found->comment, QStringLiteral("/** Declares a server function. */"));
        QCOMPARE(found->filePath, workspace.file("node_modules/kit/dist/server/fn.d.ts"));
        found = index.lookup(main, import("Row", "kit")); // `export type { Row } from`
        QVERIFY(found);
        QCOMPARE(found->signature, QStringLiteral("type Row = Record<string, unknown>"));

        found = index.lookup(main, {"shapes", "*", "@demo/shapes"});
        QVERIFY(found && found->isModule);
        QVERIFY(!index.lookup(main, import("missing", "./math")));
        QVERIFY(!index.lookup(main, import("default", "@app"))); // `export *` has no default
    }

    void storesEachContentOnce() {
        Workspace workspace;
        QVERIFY(workspace.create());
        const QString storePath = workspace.file(".store/declarations.sqlite");
        DeclarationIndex index(storePath);
        // The same file in two worktrees is one module.
        QVERIFY(writeFile(workspace.file("one/a.ts"), "export const a = 1;\n"));
        QVERIFY(writeFile(workspace.file("two/a.ts"), "export const a = 1;\n"));
        const auto first = index.moduleFor(workspace.file("one/a.ts"));
        const auto second = index.moduleFor(workspace.file("two/a.ts"));
        QVERIFY(first && second);
        QCOMPARE(*first, *second);
        QCOMPARE(index.counters().parsed, 1);
        QCOMPARE(index.counters().reused, 1);
        QCOMPARE(index.moduleFor(workspace.file("one/a.ts")), first);
        QCOMPARE(index.counters().cached, 1);

        // An edit is new content, read at the next lookup; the old module stays for others.
        QTest::qWait(10);
        QVERIFY(writeFile(workspace.file("one/a.ts"), "export const a: number = 2;\n"));
        QFile edited(workspace.file("one/a.ts"));
        QVERIFY(edited.open(QIODevice::Append));
        QVERIFY(edited.setFileTime(QDateTime::currentDateTime().addSecs(5),
                                   QFileDevice::FileModificationTime));
        edited.close();
        const auto found = index.lookup(workspace.file("one/main.ts"), import("a", "./a"));
        QVERIFY(found);
        QCOMPARE(found->signature, QStringLiteral("const a: number = 2"));
        QCOMPARE(index.counters().parsed, 2);

        // Another index on the same file finds everything without parsing.
        DeclarationIndex other(storePath);
        QVERIFY(other.lookup(workspace.file("two/main.ts"), import("a", "./a")));
        QCOMPARE(other.counters().parsed, 0);
        const auto stats = other.store().stats();
        QCOMPARE(stats.modules, 2);
        QCOMPARE(stats.exports, 2);
    }

    void blobIdsAreGits() {
        // `git hash-object` of "hello\n".
        QCOMPARE(DeclarationIndex::blobId("hello\n").toHex(),
                 QByteArray("ce013625030ba8dba906f756967f9e9ca394464a"));
    }

    void jsonWithCommentsIsRead() {
        const QJsonObject json = readJsonWithComments(QStringLiteral(DECLARATION_FIXTURE_DIR) +
                                                      QStringLiteral("/jsonc.json"));
        QCOMPARE(json.value("a").toString(), QStringLiteral("http://x/"
                                                            "*y*/"));
        QCOMPARE(json.value("b").toArray().size(), 2);
    }
};

QTEST_GUILESS_MAIN(DeclarationIndexTest)
#include "DeclarationIndexTest.moc"
