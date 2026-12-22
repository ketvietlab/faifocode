#include "TestSymlink.h"
#include "core/PathLinks.h"
#include "workspace/ReadOnlyWorkspaceFiles.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QProcess>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <QThreadPool>
#include <QtTest>

#include <algorithm>

#if defined(Q_OS_UNIX)
#include <sys/stat.h>
#endif

using faifocode::daemon::ReadOnlyWorkspaceFiles;
using faifocode::daemon::WorkspaceFileScope;

namespace {

void writeFile(const QString& path, const QByteArray& content) {
    QFile file(path);
    QVERIFY2(file.open(QIODevice::WriteOnly), qPrintable(file.errorString()));
    QCOMPARE(file.write(content), content.size());
}

void git(const QString& root, const QStringList& arguments) {
    QProcess process;
    process.setProgram(QStringLiteral("git"));
    process.setArguments(QStringList{QStringLiteral("-C"), root} + arguments);
    process.start();
    QVERIFY(process.waitForFinished());
    QCOMPARE(process.exitCode(), 0);
}

QJsonObject request(const QString& revision, const QString& path = {}) {
    QJsonObject value{{QStringLiteral("owner_subject_id"), QStringLiteral("owner-1")},
                      {QStringLiteral("workspace_id"), QStringLiteral("workspace-1")},
                      {QStringLiteral("machine_id"), QStringLiteral("machine-1")},
                      {QStringLiteral("repository_id"), QStringLiteral("repository-1")},
                      {QStringLiteral("worktree_id"), QStringLiteral("worktree-1")},
                      {QStringLiteral("revision"), revision}};
    if (!path.isEmpty())
        value.insert(QStringLiteral("path"), path);
    return value;
}

} // namespace

class DaemonWorkspaceFilesTest final : public QObject {
    Q_OBJECT

  private slots:
    void readOnlyOperationsAreRevisionFencedAndBounded();
    void treeBoundsEnumerationAndKeepsPageOrder();
    void rejectsScopeTraversalSymlinkBinaryOversizedAndStale();
    void searchHasBoundedDeadlineAndHonestTruncation();
    void revisionFingerprintsLargeDirtyFilesByMetadata();
    void gitInvocationsIgnoreRepositoryFsmonitor();
    void gitInvocationsIgnoreRepositoryFilters();
    void searchSkipsIgnoredFolders();
    void ignoredAndSecretFilesAreNotShared();
    void filterNamesWithEqualsAreNeutralized();
    void diffDoesNotSelectOtherPaths();
    void diffCoversDeletedExecutableAndLargeFiles_data();
    void diffCoversDeletedExecutableAndLargeFiles();
    void diffFollowsTheAttributesInTheCheckout_data();
    void diffFollowsTheAttributesInTheCheckout();
    void trackedDiffStopsReadingAtTheOutputLimit();
    void unresolvedRenameConsumesItsSourceRecord();
    void failingIgnorePolicySharesNothing();
    void revisionAsyncDeliversOnContextThread();
    void publishedFenceServesTheWorktreeAsItIsNow();
    void folderLinksAreNotFollowed();
    void aCheckoutOpenedThroughAFolderLinkIsReadable();
};

namespace {
WorkspaceFileScope scopeFor(const QString& root) {
    return {QStringLiteral("owner-1"),    QStringLiteral("workspace-1"),
            QStringLiteral("machine-1"),  QStringLiteral("repository-1"),
            QStringLiteral("worktree-1"), root};
}

void initRepository(const QString& root) {
    git(root, {QStringLiteral("init"), QStringLiteral("-q")});
    git(root, {QStringLiteral("config"), QStringLiteral("user.email"),
               QStringLiteral("fixture@example.invalid")});
    git(root, {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Fixture")});
    writeFile(QDir(root).filePath(QStringLiteral("README.md")), "Fixture\n");
    git(root, {QStringLiteral("add"), QStringLiteral(".")});
    git(root, {QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("fixture")});
}
} // namespace

void DaemonWorkspaceFilesTest::folderLinksAreNotFollowed() {
    QTemporaryDir root;
    QTemporaryDir outside;
    QVERIFY(root.isValid() && outside.isValid());
    initRepository(root.path());
    writeFile(outside.filePath(QStringLiteral("secret.txt")), "needle outside\n");
    QCOMPARE(
        faifocode::test::createFolderLink(outside.path(), root.filePath(QStringLiteral("linkdir"))),
        QString());

    const ReadOnlyWorkspaceFiles files(scopeFor(root.path()));
    const QString revision = files.revision();
    const auto error = [](const QJsonObject& reply) {
        return reply.value(QStringLiteral("error_code")).toString();
    };
    const QString unsupported = QStringLiteral("symlink_unsupported");
    const QString inside = QStringLiteral("linkdir/secret.txt");
    QCOMPARE(error(files.file(request(revision, inside))), unsupported);
    QCOMPARE(error(files.diff(request(revision, inside))), unsupported);
    QCOMPARE(error(files.tree(request(revision, QStringLiteral("linkdir")))), unsupported);
    QByteArray image;
    QCOMPARE(files.readImage(inside, &image), unsupported);
    QVERIFY(image.isEmpty());
#ifdef Q_OS_WIN
    // Win32 drops the trailing dot, so this names the junction too.
    const QJsonObject dotted = files.file(request(revision, QStringLiteral("linkdir./secret.txt")));
    QVERIFY(!dotted.value(QStringLiteral("ok")).toBool());
    QVERIFY(!dotted.contains(QStringLiteral("content")));
#endif
    for (const QJsonValue& value :
         files.tree(request(revision)).value(QStringLiteral("entries")).toArray()) {
        const QJsonObject entry = value.toObject();
        if (entry.value(QStringLiteral("name")).toString() != QStringLiteral("linkdir"))
            continue;
        QCOMPARE(entry.value(QStringLiteral("kind")).toString(), QStringLiteral("unsupported"));
        QVERIFY(!entry.value(QStringLiteral("readable")).toBool());
    }
    QJsonObject search = request(revision);
    search.insert(QStringLiteral("query"), QStringLiteral("needle"));
    const QJsonObject found = files.search(search);
    QVERIFY(found.value(QStringLiteral("ok")).toBool());
    QCOMPARE(found.value(QStringLiteral("matches")).toArray().size(), 0);
    QVERIFY(faifocode::path_links::removeRecursively(root.filePath(QStringLiteral("linkdir"))));
}

void DaemonWorkspaceFilesTest::aCheckoutOpenedThroughAFolderLinkIsReadable() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString real = directory.filePath(QStringLiteral("real"));
    const QString alias = directory.filePath(QStringLiteral("alias"));
    QVERIFY(QDir().mkpath(real + QStringLiteral("/repo")));
    initRepository(real + QStringLiteral("/repo"));
    QCOMPARE(faifocode::test::createFolderLink(real, alias), QString());

    const ReadOnlyWorkspaceFiles files(scopeFor(alias + QStringLiteral("/repo")));
    const QString revision = files.revision();
    const QJsonObject readme = files.file(request(revision, QStringLiteral("README.md")));
    QCOMPARE(readme.value(QStringLiteral("content")).toString(), QStringLiteral("Fixture\n"));
    QVERIFY(files.tree(request(revision)).value(QStringLiteral("ok")).toBool());
    QVERIFY(faifocode::path_links::removeRecursively(alias));
}

void DaemonWorkspaceFilesTest::revisionFingerprintsLargeDirtyFilesByMetadata() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    initRepository(root.path());
    const QString large = root.filePath(QStringLiteral("large.bin"));
    QByteArray content(ReadOnlyWorkspaceFiles::maximumRevisionHashFileBytes + 16, 'a');
    writeFile(large, content);
    const ReadOnlyWorkspaceFiles files(scopeFor(root.path()));
    QString error;
    const QString first = files.revision(&error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(!first.isEmpty());
    QCOMPARE(files.revision(), first);

    // Same size, different bytes: detected through mtime/ctime even though content is not read.
    content[0] = 'b';
    writeFile(large, content);
    QFile touched(large);
    QVERIFY(touched.open(QIODevice::ReadWrite));
    QVERIFY(touched.setFileTime(QDateTime::currentDateTimeUtc().addSecs(3600),
                                QFileDevice::FileModificationTime));
    touched.close();
    const QString second = files.revision();
    QVERIFY(!second.isEmpty());
    QVERIFY(second != first);
    QCOMPARE(files.revision(), second);
}

void DaemonWorkspaceFilesTest::gitInvocationsIgnoreRepositoryFsmonitor() {
#if !defined(Q_OS_UNIX)
    QSKIP("fsmonitor hook fixture uses a shell script.");
#else
    QTemporaryDir root;
    QVERIFY(root.isValid());
    initRepository(root.path());
    QTemporaryDir outside;
    QVERIFY(outside.isValid());
    const QString marker = outside.filePath(QStringLiteral("fsmonitor-ran"));
    const QString hook = outside.filePath(QStringLiteral("hook.sh"));
    writeFile(hook, QStringLiteral("#!/bin/sh\ntouch '%1'\nexit 1\n").arg(marker).toUtf8());
    QVERIFY(QFile::setPermissions(hook, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                            QFileDevice::ExeOwner));
    git(root.path(), {QStringLiteral("config"), QStringLiteral("core.fsmonitor"), hook});
    writeFile(root.filePath(QStringLiteral("dirty.txt")), "dirty\n");

    const ReadOnlyWorkspaceFiles files(scopeFor(root.path()));
    QString error;
    const QString revision = files.revision(&error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(!revision.isEmpty());
    QJsonObject modifiedRequest = request(revision);
    modifiedRequest.insert(QStringLiteral("modified_only"), true);
    QVERIFY(files.tree(modifiedRequest).value(QStringLiteral("ok")).toBool());
    QVERIFY(files.diff(request(revision, QStringLiteral("dirty.txt")))
                .value(QStringLiteral("ok"))
                .toBool());
    QVERIFY2(!QFile::exists(marker), "Repository core.fsmonitor was executed by FaifoEngine.");

    // Control: an unhardened status does run the hook, so the assertion above is meaningful.
    QProcess plain;
    plain.start(QStringLiteral("git"), {QStringLiteral("-C"), root.path(), QStringLiteral("status"),
                                        QStringLiteral("--porcelain")});
    QVERIFY(plain.waitForFinished());
    if (!QFile::exists(marker))
        QWARN("This git build did not invoke core.fsmonitor; control check inconclusive.");
#endif
}

void DaemonWorkspaceFilesTest::gitInvocationsIgnoreRepositoryFilters() {
#if !defined(Q_OS_UNIX)
    QSKIP("filter fixture uses a shell command.");
#else
    QTemporaryDir root;
    QVERIFY(root.isValid());
    initRepository(root.path());
    QTemporaryDir outside;
    QVERIFY(outside.isValid());
    const QString clean = outside.filePath(QStringLiteral("clean-ran"));
    const QString process = outside.filePath(QStringLiteral("process-ran"));
    git(root.path(), {QStringLiteral("config"), QStringLiteral("filter.probe.clean"),
                      QStringLiteral("sh -c 'touch \"%1\"; cat'").arg(clean)});
    git(root.path(), {QStringLiteral("config"), QStringLiteral("filter.probe.process"),
                      QStringLiteral("sh -c 'touch \"%1\"; exit 1'").arg(process)});
    writeFile(root.filePath(QStringLiteral(".git/info/attributes")), "* filter=probe\n");
    // Same bytes, new mtime: status has to rehash the tracked file through the filter.
    QTest::qWait(1100);
    writeFile(root.filePath(QStringLiteral("README.md")), "Fixture\n");
    const auto indexBytes = [&root] {
        QFile index(root.filePath(QStringLiteral(".git/index")));
        return index.open(QIODevice::ReadOnly) ? index.readAll() : QByteArray{};
    };
    const QByteArray index = indexBytes();

    const ReadOnlyWorkspaceFiles files(scopeFor(root.path()));
    QString error;
    const QString revision = files.revision(&error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QJsonObject modifiedRequest = request(revision);
    modifiedRequest.insert(QStringLiteral("modified_only"), true);
    QVERIFY(files.tree(modifiedRequest).value(QStringLiteral("ok")).toBool());
    QVERIFY(files.diff(request(revision, QStringLiteral("README.md")))
                .value(QStringLiteral("ok"))
                .toBool());
    QVERIFY2(!QFile::exists(clean) && !QFile::exists(process),
             "A repository filter driver was executed by FaifoEngine.");
    // Refreshing the stat-dirty entry would also make the control below skip the filter.
    QVERIFY2(indexBytes() == index, "A read rewrote the repository index.");

    // Control: an unhardened status runs the filter, so the assertion above is meaningful.
    QProcess plain;
    plain.start(QStringLiteral("git"), {QStringLiteral("-C"), root.path(), QStringLiteral("status"),
                                        QStringLiteral("--porcelain")});
    QVERIFY(plain.waitForFinished());
    QVERIFY(QFile::exists(clean) || QFile::exists(process));
#endif
}

void DaemonWorkspaceFilesTest::searchSkipsIgnoredFolders() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    initRepository(root.path());
    writeFile(root.filePath(QStringLiteral(".gitignore")), "node_modules/\n");
    QVERIFY(QDir(root.path()).mkpath(QStringLiteral("node_modules/pkg")));
    // More ignored files than the search budget, sorted before src/.
    for (int index = 0; index < 5'100; ++index)
        writeFile(root.filePath(QStringLiteral("node_modules/pkg/f%1.js").arg(index)), "x\n");
    QVERIFY(QDir(root.path()).mkpath(QStringLiteral("src")));
    writeFile(root.filePath(QStringLiteral("src/app.ts")), "const needleValue = 1;\n");

    const ReadOnlyWorkspaceFiles files(scopeFor(root.path()));
    const QString revision = files.revision();
    QJsonObject searchRequest = request(revision);
    searchRequest.insert(QStringLiteral("query"), QStringLiteral("needleValue"));
    const QJsonObject result = files.search(searchRequest);
    QVERIFY2(result.value(QStringLiteral("ok")).toBool(),
             qPrintable(QJsonDocument(result).toJson()));
    const QJsonArray matches = result.value(QStringLiteral("matches")).toArray();
    QCOMPARE(matches.size(), 1);
    QCOMPARE(matches.first().toObject().value(QStringLiteral("path")).toString(),
             QStringLiteral("src/app.ts"));
    QVERIFY(!result.value(QStringLiteral("truncated")).toBool());
}

void DaemonWorkspaceFilesTest::ignoredAndSecretFilesAreNotShared() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    initRepository(root.path());
    writeFile(root.filePath(QStringLiteral(".gitignore")), "local/\n");
    writeFile(root.filePath(QStringLiteral(".env")), "TOKEN=shared-secret\n");
    writeFile(root.filePath(QStringLiteral(".env.example")), "TOKEN=shared-placeholder\n");
    writeFile(root.filePath(QStringLiteral("deploy.pem")), "shared-secret key\n");
    QVERIFY(QDir(root.path()).mkpath(QStringLiteral("local")));
    writeFile(root.filePath(QStringLiteral("local/notes.txt")), "shared-secret notes\n");
    writeFile(root.filePath(QStringLiteral("notes.txt")), "shared-public notes\n");

    const ReadOnlyWorkspaceFiles files(scopeFor(root.path()));
    const QString revision = files.revision();
    const QJsonObject tree = files.tree(request(revision));
    QVERIFY(tree.value(QStringLiteral("ok")).toBool());
    QStringList names;
    for (const QJsonValue& entry : tree.value(QStringLiteral("entries")).toArray())
        names.append(entry.toObject().value(QStringLiteral("name")).toString());
    QVERIFY2(names.contains(QStringLiteral(".env.example")), qPrintable(names.join(u',')));
    QVERIFY(names.contains(QStringLiteral("notes.txt")));
    QVERIFY(!names.contains(QStringLiteral(".env")));
    QVERIFY(!names.contains(QStringLiteral("deploy.pem")));
    QVERIFY(!names.contains(QStringLiteral("local")));

    for (const QString& path : {QStringLiteral(".env"), QStringLiteral("deploy.pem"),
                                QStringLiteral("local/notes.txt")}) {
        QCOMPARE(files.file(request(revision, path)).value(QStringLiteral("error_code")).toString(),
                 QStringLiteral("permission_denied"));
        QCOMPARE(files.diff(request(revision, path)).value(QStringLiteral("error_code")).toString(),
                 QStringLiteral("permission_denied"));
    }
    QVERIFY(files.file(request(revision, QStringLiteral(".env.example")))
                .value(QStringLiteral("ok"))
                .toBool());

    QJsonObject searchRequest = request(revision);
    searchRequest.insert(QStringLiteral("query"), QStringLiteral("shared-"));
    QStringList found;
    for (const QJsonValue& match :
         files.search(searchRequest).value(QStringLiteral("matches")).toArray())
        found.append(match.toObject().value(QStringLiteral("path")).toString());
    found.sort();
    QCOMPARE(found, (QStringList{QStringLiteral(".env.example"), QStringLiteral("notes.txt")}));
    QByteArray image;
    QCOMPARE(files.readImage(QStringLiteral("deploy.pem"), &image),
             QStringLiteral("permission_denied"));
}

void DaemonWorkspaceFilesTest::filterNamesWithEqualsAreNeutralized() {
#if !defined(Q_OS_UNIX)
    QSKIP("filter fixture uses a shell command.");
#else
    QTemporaryDir root;
    QVERIFY(root.isValid());
    initRepository(root.path());
    QTemporaryDir outside;
    QVERIFY(outside.isValid());
    const QString marker = outside.filePath(QStringLiteral("clean-ran"));
    // A valid driver name; `-c filter.probe=other.clean=` would set `filter.probe` instead.
    git(root.path(), {QStringLiteral("config"), QStringLiteral("filter.probe=other.clean"),
                      QStringLiteral("sh -c 'touch \"%1\"; cat'").arg(marker)});
    writeFile(root.filePath(QStringLiteral(".git/info/attributes")), "* filter=probe=other\n");
    QTest::qWait(1100);
    writeFile(root.filePath(QStringLiteral("README.md")), "Fixture\n");

    QString error;
    (void)ReadOnlyWorkspaceFiles(scopeFor(root.path())).revision(&error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY2(!QFile::exists(marker), "A filter driver named with '=' was executed.");

    QProcess plain;
    plain.start(QStringLiteral("git"), {QStringLiteral("-C"), root.path(), QStringLiteral("status"),
                                        QStringLiteral("--porcelain")});
    QVERIFY(plain.waitForFinished());
    QVERIFY(QFile::exists(marker));
#endif
}

void DaemonWorkspaceFilesTest::diffDoesNotSelectOtherPaths() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    initRepository(root.path());
    QVERIFY(QDir(root.path()).mkpath(QStringLiteral("config")));
    writeFile(root.filePath(QStringLiteral("config/.env")), "TOKEN=old\n");
    git(root.path(), {QStringLiteral("add"), QStringLiteral(".")});
    git(root.path(), {QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("env")});
    writeFile(root.filePath(QStringLiteral("config/.env")), "TOKEN=new-secret\n");

    const ReadOnlyWorkspaceFiles files(scopeFor(root.path()));
    const QString revision = files.revision();
    QCOMPARE(files.diff(request(revision, QStringLiteral("config/.env")))
                 .value(QStringLiteral("error_code"))
                 .toString(),
             QStringLiteral("permission_denied"));
    for (const QString& path : {QStringLiteral("config"), QStringLiteral("config/*"),
                                QStringLiteral("conf*"), QStringLiteral("config/.en?")}) {
        const QJsonObject result = files.diff(request(revision, path));
        QVERIFY2(!result.value(QStringLiteral("ok")).toBool(), qPrintable(path));
        QVERIFY2(!QJsonDocument(result).toJson().contains("new-secret"), qPrintable(path));
    }

    // A directory that exists only in HEAD is still a directory.
    QVERIFY(QDir(root.filePath(QStringLiteral("config"))).removeRecursively());
    git(root.path(), {QStringLiteral("rm"), QStringLiteral("-rq"), QStringLiteral("--cached"),
                      QStringLiteral("config")});
    const QString removed = files.revision();
    const QJsonObject result = files.diff(request(removed, QStringLiteral("config")));
    QVERIFY(!result.value(QStringLiteral("ok")).toBool());
    QVERIFY(!QJsonDocument(result).toJson().contains("TOKEN"));
}

void DaemonWorkspaceFilesTest::diffFollowsTheAttributesInTheCheckout_data() {
    QTest::addColumn<QString>("attributes");
    QTest::addColumn<QByteArray>("committed");
    QTest::addColumn<QByteArray>("current");
    QTest::addColumn<bool>("binary");
    const QByteArray rule = QByteArrayLiteral("guide.txt -diff\n");
    QTest::newRow("new at the top") << ".gitattributes" << QByteArray{} << rule << true;
    QTest::newRow("new beside the file") << "docs/.gitattributes" << QByteArray{} << rule << true;
    QTest::newRow("lifted in the checkout") << ".gitattributes" << rule << QByteArray{} << false;
}

// The attributes in force are the checkout's, committed or not.
void DaemonWorkspaceFilesTest::diffFollowsTheAttributesInTheCheckout() {
    QFETCH(QString, attributes);
    QFETCH(QByteArray, committed);
    QFETCH(QByteArray, current);
    QFETCH(bool, binary);
    QTemporaryDir root;
    QVERIFY(root.isValid());
    initRepository(root.path());
    QVERIFY(QDir(root.path()).mkpath(QStringLiteral("docs")));
    writeFile(root.filePath(QStringLiteral("docs/guide.txt")), "first\n");
    if (!committed.isEmpty())
        writeFile(root.filePath(attributes), committed);
    git(root.path(), {QStringLiteral("add"), QStringLiteral(".")});
    git(root.path(), {QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("guide")});
    writeFile(root.filePath(attributes), current);
    writeFile(root.filePath(QStringLiteral("docs/guide.txt")), "changed\n");

    const ReadOnlyWorkspaceFiles files(scopeFor(root.path()),
                                       ReadOnlyWorkspaceFiles::RevisionFence::Published);
    const QString patch =
        files.diff(request(QStringLiteral("published-revision"), QStringLiteral("docs/guide.txt")))
            .value(QStringLiteral("content"))
            .toString();
    QVERIFY2(patch.startsWith(QStringLiteral("diff --git a/docs/guide.txt")), qPrintable(patch));
    QCOMPARE(patch.contains(QStringLiteral("Binary files")), binary);
    QCOMPARE(patch.contains(QStringLiteral("+changed")), !binary);
}

void DaemonWorkspaceFilesTest::diffCoversDeletedExecutableAndLargeFiles_data() {
    QTest::addColumn<QString>("folder");
    QTest::newRow("top") << QString{};
    QTest::newRow("below the top") << QStringLiteral("sub/");
}

void DaemonWorkspaceFilesTest::diffCoversDeletedExecutableAndLargeFiles() {
    QFETCH(QString, folder);
    QTemporaryDir root;
    QVERIFY(root.isValid());
    initRepository(root.path());
    QVERIFY(QDir(root.path()).mkpath(folder + QStringLiteral("deep")));
    const auto at = [&](const QString& name) { return root.filePath(folder + name); };
    const QByteArray large = QByteArray(80, 'x').append('\n').repeated(20'000);
    writeFile(at(QStringLiteral("deep/gone.txt")), "one\n");
    writeFile(at(QStringLiteral("tool.sh")), "echo\n");
    writeFile(at(QStringLiteral("large.txt")), large);
    writeFile(at(QStringLiteral("huge.bin")), "seed\n");
    git(root.path(), {QStringLiteral("add"), QStringLiteral(".")});
    git(root.path(), {QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("files")});
    QVERIFY(QDir(at(QStringLiteral("deep"))).removeRecursively());
    writeFile(at(QStringLiteral("large.txt")), large + "tail\n");
    QVERIFY(QFile(at(QStringLiteral("huge.bin")))
                .resize(ReadOnlyWorkspaceFiles::maximumDiffSourceBytes + 1));

    const ReadOnlyWorkspaceFiles files(scopeFor(root.filePath(folder.isEmpty() ? "." : folder)),
                                       ReadOnlyWorkspaceFiles::RevisionFence::Published);
    const auto diff = [&](const QString& path) {
        return files.diff(request(QStringLiteral("published-revision"), path));
    };
    const auto content = [&](const QString& path) {
        return diff(path).value(QStringLiteral("content")).toString();
    };
    const QJsonObject unchanged = diff(QStringLiteral("tool.sh"));
    QVERIFY(unchanged.value(QStringLiteral("ok")).toBool());
    QCOMPARE(unchanged.value(QStringLiteral("content")).toString(), QString{});
    // Below the top, Git names a changed path from the top, which diff() already refuses.
    if (!folder.isEmpty())
        return;
    const QString gone = content(QStringLiteral("deep/gone.txt"));
    QVERIFY2(gone.startsWith("diff --git a/deep/gone.txt"), qPrintable(gone));
    QVERIFY2(gone.contains(QStringLiteral("deleted file mode 100644")), qPrintable(gone));
    QVERIFY2(gone.contains(QStringLiteral("-one")), qPrintable(gone));
    // A small change in a file larger than the patch limit.
    const QString tail = content(QStringLiteral("large.txt"));
    QVERIFY2(tail.contains(QStringLiteral("+tail")), qPrintable(tail.left(400)));
    QCOMPARE(diff(QStringLiteral("huge.bin")).value(QStringLiteral("error_code")).toString(),
             QStringLiteral("oversized"));
#if !defined(Q_OS_WIN)
    QVERIFY(QFile::setPermissions(at(QStringLiteral("tool.sh")),
                                  QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    const QString mode = content(QStringLiteral("tool.sh"));
    QVERIFY2(mode.contains(QStringLiteral("new mode 100755")), qPrintable(mode));
#endif
}

void DaemonWorkspaceFilesTest::trackedDiffStopsReadingAtTheOutputLimit() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    initRepository(root.path());
    const QString path = QStringLiteral("README.md");
    const QByteArray line = QByteArray(80, 'x') + '\n';
    writeFile(root.filePath(path),
              line.repeated(ReadOnlyWorkspaceFiles::maximumDiffBytes / line.size() + 1));
    const ReadOnlyWorkspaceFiles files(scopeFor(root.path()),
                                       ReadOnlyWorkspaceFiles::RevisionFence::Published);
    const QJsonObject query = request(QStringLiteral("published-revision"), path);
    const auto verifyOversized = [&] {
        const QJsonObject result = files.diff(query);
        QCOMPARE(result.value(QStringLiteral("error_code")).toString(),
                 QStringLiteral("oversized"));
        QVERIFY(!result.contains(QStringLiteral("content")));
    };
    verifyOversized();

#if defined(Q_OS_UNIX)
    if (QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty())
        QSKIP("The early process-stop fixture requires Python 3.");
    const QString realGit = QStandardPaths::findExecutable(QStringLiteral("git"));
    QVERIFY(!realGit.isEmpty());
    QTemporaryDir commands;
    QVERIFY(commands.isValid());
    const QString fakeGit = commands.filePath(QStringLiteral("git"));
    const QString marker = commands.filePath(QStringLiteral("producer-finished"));
    const QByteArray producer = R"PY(#!/usr/bin/env python3
import os
import sys
import time
if "diff-index" not in sys.argv or "-p" not in sys.argv:
    os.execv(os.environ["FAIFOCODE_TEST_REAL_GIT"], sys.argv)
sys.stdout.buffer.write(b"x" * (512 * 1024 + 1))
sys.stdout.buffer.flush()
time.sleep(2)
with open(os.environ["FAIFOCODE_TEST_GIT_FINISHED"], "wb"):
    pass
sys.stdout.buffer.write(b"remaining output\n")
)PY";
    writeFile(fakeGit, producer);
    QVERIFY(QFile::setPermissions(fakeGit, QFileDevice::ReadOwner | QFileDevice::ExeOwner));
    const QByteArray previousPath = qgetenv("PATH");
    const auto restoreEnvironment = qScopeGuard([&] {
        qputenv("PATH", previousPath);
        qunsetenv("FAIFOCODE_TEST_REAL_GIT");
        qunsetenv("FAIFOCODE_TEST_GIT_FINISHED");
    });
    qputenv("FAIFOCODE_TEST_REAL_GIT", QFile::encodeName(realGit));
    qputenv("FAIFOCODE_TEST_GIT_FINISHED", QFile::encodeName(marker));
    qputenv("PATH", QFile::encodeName(commands.path()) + ':' + previousPath);
    verifyOversized();
    QVERIFY(!QFileInfo::exists(marker));
#endif
}

void DaemonWorkspaceFilesTest::unresolvedRenameConsumesItsSourceRecord() {
#if !defined(Q_OS_UNIX)
    QSKIP("The fixture requires symlinks and a filename with question marks.");
#else
    QTemporaryDir root;
    QVERIFY(root.isValid());
    initRepository(root.path());
    git(root.path(), {"config", "status.renames", "true"});
    const QString source = QStringLiteral("?? unrelated.txt");
    const QString destination = QStringLiteral("renamed-link");
    QVERIFY(QFile::link(root.filePath(QStringLiteral("README.md")), root.filePath(source)));
    writeFile(root.filePath(QStringLiteral("unrelated.txt")), "Tracked fixture text\n");
    git(root.path(), {"add", "--", source, "unrelated.txt"});
    git(root.path(), {"commit", "-qm", "Track the link and the unrelated file"});
    git(root.path(), {"mv", "--", source, destination});
    writeFile(root.filePath(QStringLiteral("README.md")), "Changed fixture text\n");

    const ReadOnlyWorkspaceFiles files(scopeFor(root.path()),
                                       ReadOnlyWorkspaceFiles::RevisionFence::Published);
    QJsonObject query = request(QStringLiteral("published-revision"));
    query.insert(QStringLiteral("modified_only"), true);
    const QJsonObject result = files.tree(query);
    QVERIFY(result.value(QStringLiteral("ok")).toBool());
    const QJsonArray entries = result.value(QStringLiteral("entries")).toArray();
    QCOMPARE(entries.size(), 1);
    QCOMPARE(entries.at(0).toObject().value(QStringLiteral("path")).toString(),
             QStringLiteral("README.md"));
#endif
}

void DaemonWorkspaceFilesTest::failingIgnorePolicySharesNothing() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    initRepository(root.path());
    writeFile(root.filePath(QStringLiteral(".gitignore")), "local/\n");
    QVERIFY(QDir(root.path()).mkpath(QStringLiteral("local")));
    writeFile(root.filePath(QStringLiteral("local/config.txt")), "private-value\n");
    const QString published = ReadOnlyWorkspaceFiles(scopeFor(root.path())).revision();
    QVERIFY(!published.isEmpty());
    writeFile(root.filePath(QStringLiteral(".git/index")), "corrupt");

    // Published fencing skips the live revision, so only the policy check stands in the way.
    const ReadOnlyWorkspaceFiles files(scopeFor(root.path()),
                                       ReadOnlyWorkspaceFiles::RevisionFence::Published);
    for (const QString& path : {QStringLiteral("local/config.txt"), QStringLiteral("README.md")}) {
        const QJsonObject result = files.file(request(published, path));
        QVERIFY2(!result.value(QStringLiteral("ok")).toBool(), qPrintable(path));
        QCOMPARE(result.value(QStringLiteral("error_code")).toString(),
                 QStringLiteral("unavailable"));
    }
    QVERIFY(!files.tree(request(published)).value(QStringLiteral("ok")).toBool());
    QByteArray image;
    QCOMPARE(files.readImage(QStringLiteral("local/config.txt"), &image),
             QStringLiteral("unavailable"));
    QJsonObject searchRequest = request(published);
    searchRequest.insert(QStringLiteral("query"), QStringLiteral("private-value"));
    const QJsonObject search = files.search(searchRequest);
    QVERIFY(!search.value(QStringLiteral("ok")).toBool());
    QVERIFY(!QJsonDocument(search).toJson().contains("private-value\""));

    // A plain folder has no ignore policy and is still searchable.
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    writeFile(folder.filePath(QStringLiteral("notes.txt")), "plain-needle\n");
    const ReadOnlyWorkspaceFiles plain(scopeFor(folder.path()),
                                       ReadOnlyWorkspaceFiles::RevisionFence::Published);
    QJsonObject plainSearch = request(QStringLiteral("published"));
    plainSearch.insert(QStringLiteral("query"), QStringLiteral("plain-needle"));
    QCOMPARE(plain.search(plainSearch).value(QStringLiteral("matches")).toArray().size(), 1);
    QVERIFY(plain.file(request(QStringLiteral("published"), QStringLiteral("notes.txt")))
                .value(QStringLiteral("ok"))
                .toBool());
}

void DaemonWorkspaceFilesTest::revisionAsyncDeliversOnContextThread() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    initRepository(root.path());
    const QString expected = ReadOnlyWorkspaceFiles(scopeFor(root.path())).revision();
    QVERIFY(!expected.isEmpty());
    QObject context;
    bool delivered = false;
    ReadOnlyWorkspaceFiles::revisionAsync(scopeFor(root.path()), &context,
                                          [&](const QString& revision, const QString& error) {
                                              QCOMPARE(QThread::currentThread(), context.thread());
                                              QVERIFY(error.isEmpty());
                                              QCOMPARE(revision, expected);
                                              delivered = true;
                                          });
    QVERIFY(!delivered);
    QTRY_VERIFY_WITH_TIMEOUT(delivered, 10'000);

    // A destroyed context drops the callback instead of invoking it on a dangling object.
    bool dropped = true;
    {
        QObject shortLived;
        ReadOnlyWorkspaceFiles::revisionAsync(
            scopeFor(root.path()), &shortLived,
            [&](const QString&, const QString&) { dropped = false; });
    }
    QTest::qWait(500);
    QThreadPool::globalInstance()->waitForDone(10'000);
    QCoreApplication::processEvents();
    QVERIFY(dropped);
}

void DaemonWorkspaceFilesTest::readOnlyOperationsAreRevisionFencedAndBounded() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    git(root.path(), {QStringLiteral("init"), QStringLiteral("-q")});
    git(root.path(), {QStringLiteral("config"), QStringLiteral("user.email"),
                      QStringLiteral("fixture@example.invalid")});
    git(root.path(),
        {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Fixture")});
    QVERIFY(QDir(root.path()).mkpath(QStringLiteral("Sources")));
    writeFile(root.filePath(QStringLiteral("Sources/App.swift")), "let value = 1\nneedle\n");
    writeFile(root.filePath(QStringLiteral("README.md")), "Fixture\n");
    git(root.path(), {QStringLiteral("add"), QStringLiteral(".")});
    git(root.path(), {QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("fixture")});
    writeFile(root.filePath(QStringLiteral("Sources/App.swift")), "let value = 2\nneedle\n");
    QVERIFY(QFile::remove(root.filePath(QStringLiteral("README.md"))));

    ReadOnlyWorkspaceFiles files({QStringLiteral("owner-1"), QStringLiteral("workspace-1"),
                                  QStringLiteral("machine-1"), QStringLiteral("repository-1"),
                                  QStringLiteral("worktree-1"), root.path()});
    const QString revision = files.revision();
    QVERIFY(!revision.isEmpty());

    QJsonObject treeRequest = request(revision);
    treeRequest.insert(QStringLiteral("path"), QStringLiteral("Sources"));
    treeRequest.insert(QStringLiteral("limit"), 1);
    const QJsonObject tree = files.tree(treeRequest);
    QVERIFY(tree.value(QStringLiteral("ok")).toBool());
    QCOMPARE(tree.value(QStringLiteral("entries")).toArray().size(), 1);

    const QJsonObject file = files.file(request(revision, QStringLiteral("Sources/App.swift")));
    QVERIFY(file.value(QStringLiteral("ok")).toBool());
    QCOMPARE(file.value(QStringLiteral("content")).toString(),
             QStringLiteral("let value = 2\nneedle\n"));
    QVERIFY(!file.contains(QStringLiteral("root_path")));

    QJsonObject searchRequest = request(revision);
    searchRequest.insert(QStringLiteral("query"), QStringLiteral("needle"));
    searchRequest.insert(QStringLiteral("limit"), 1);
    const QJsonObject search = files.search(searchRequest);
    QVERIFY(search.value(QStringLiteral("ok")).toBool());
    QCOMPARE(search.value(QStringLiteral("matches")).toArray().size(), 1);

    const QJsonObject diff = files.diff(request(revision, QStringLiteral("Sources/App.swift")));
    QVERIFY(diff.value(QStringLiteral("ok")).toBool());
    QVERIFY(diff.value(QStringLiteral("content")).toString().contains(QStringLiteral("value = 2")));

    QJsonObject modifiedRequest = request(revision);
    modifiedRequest.insert(QStringLiteral("path"), QStringLiteral("."));
    modifiedRequest.insert(QStringLiteral("modified_only"), true);
    const QJsonArray modified =
        files.tree(modifiedRequest).value(QStringLiteral("entries")).toArray();
    QHash<QString, QString> changeKinds;
    for (const QJsonValue& value : modified) {
        const QJsonObject entry = value.toObject();
        changeKinds.insert(entry.value(QStringLiteral("path")).toString(),
                           entry.value(QStringLiteral("change_kind")).toString());
    }
    QCOMPARE(changeKinds.value(QStringLiteral("Sources/App.swift")), QStringLiteral("modified"));
    QCOMPARE(changeKinds.value(QStringLiteral("README.md")), QStringLiteral("deleted"));

    writeFile(root.filePath(QStringLiteral("Sources/Untracked.swift")), "let fresh = true\n");
    const QString untrackedRevision = files.revision();
    modifiedRequest.insert(QStringLiteral("revision"), untrackedRevision);
    const QJsonArray withUntracked =
        files.tree(modifiedRequest).value(QStringLiteral("entries")).toArray();
    const auto untrackedEntry =
        std::find_if(withUntracked.cbegin(), withUntracked.cend(), [](const QJsonValue& value) {
            return value.toObject().value(QStringLiteral("path")).toString() ==
                   QStringLiteral("Sources/Untracked.swift");
        });
    QVERIFY(untrackedEntry != withUntracked.cend());
    QCOMPARE(untrackedEntry->toObject().value(QStringLiteral("change_kind")).toString(),
             QStringLiteral("added"));
    const QJsonObject untrackedDiff =
        files.diff(request(untrackedRevision, QStringLiteral("Sources/Untracked.swift")));
    QVERIFY(untrackedDiff.value(QStringLiteral("ok")).toBool());
    QVERIFY(untrackedDiff.value(QStringLiteral("content"))
                .toString()
                .contains(QStringLiteral("new file mode")));
}

void DaemonWorkspaceFilesTest::treeBoundsEnumerationAndKeepsPageOrder() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    QVERIFY(QDir(root.path()).mkdir(QStringLiteral("z-folder")));
    const QString unicodeName = QStringLiteral("tệp-雪.txt");
    writeFile(root.filePath(unicodeName), "hello");
    const ReadOnlyWorkspaceFiles files(scopeFor(root.path()),
                                       ReadOnlyWorkspaceFiles::RevisionFence::Published);
    QJsonObject query = request(QStringLiteral("published-revision"));
    query.insert(QStringLiteral("limit"), 1);
    const QJsonObject first = files.tree(query);
    QVERIFY(first.value(QStringLiteral("ok")).toBool());
    QCOMPARE(first.value(QStringLiteral("entries")).toArray().at(0).toObject().value("name"),
             QJsonValue(QStringLiteral("z-folder")));
    QCOMPARE(first.value(QStringLiteral("next_offset")).toInt(), 1);
    query.insert(QStringLiteral("offset"), 1);
    const QJsonObject second = files.tree(query);
    QCOMPARE(second.value(QStringLiteral("entries")).toArray().at(0).toObject().value("name"),
             QJsonValue(unicodeName));
    QCOMPARE(second.value(QStringLiteral("next_offset")).toInt(), -1);
    QCOMPARE(
        files.file(request(QStringLiteral("published-revision"), unicodeName)).value("content"),
        QJsonValue(QStringLiteral("hello")));

    for (int index = 0; index < ReadOnlyWorkspaceFiles::maximumTreeCandidates - 2; ++index) {
        QFile candidate(root.filePath(QStringLiteral("entry-%1").arg(index)));
        QVERIFY(candidate.open(QIODevice::WriteOnly));
    }
    query.remove(QStringLiteral("offset"));
    query.insert(QStringLiteral("limit"), 100'000);
    const QJsonObject atLimit = files.tree(query);
    QCOMPARE(atLimit.value(QStringLiteral("entries")).toArray().size(),
             ReadOnlyWorkspaceFiles::maximumTreeEntries);

    writeFile(root.filePath(QStringLiteral("overflow.txt")), {});
    query.insert(QStringLiteral("limit"), 1);
    const QJsonObject oversized = files.tree(query);
    QCOMPARE(oversized.value(QStringLiteral("error_code")).toString(), QStringLiteral("oversized"));
    QVERIFY(!oversized.contains(QStringLiteral("entries")));
}

void DaemonWorkspaceFilesTest::searchHasBoundedDeadlineAndHonestTruncation() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    git(root.path(), {QStringLiteral("init"), QStringLiteral("-q")});
    git(root.path(), {QStringLiteral("config"), QStringLiteral("user.email"),
                      QStringLiteral("fixture@example.invalid")});
    git(root.path(),
        {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Fixture")});
    QVERIFY(QDir(root.path()).mkpath(QStringLiteral("many")));
    for (int index = 0; index < 5'010; ++index) {
        writeFile(root.filePath(QStringLiteral("many/%1.txt").arg(index)), "safe fixture\n");
    }
    git(root.path(), {QStringLiteral("add"), QStringLiteral("many")});
    git(root.path(), {QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("fixture")});
    ReadOnlyWorkspaceFiles files({QStringLiteral("owner-1"), QStringLiteral("workspace-1"),
                                  QStringLiteral("machine-1"), QStringLiteral("repository-1"),
                                  QStringLiteral("worktree-1"), root.path()});
    QJsonObject searchRequest = request(files.revision());
    searchRequest.insert(QStringLiteral("query"), QStringLiteral("never-present"));
    QElapsedTimer timer;
    timer.start();
    const QJsonObject result = files.search(searchRequest);
    QVERIFY(result.value(QStringLiteral("ok")).toBool());
    QVERIFY(result.value(QStringLiteral("truncated")).toBool());
    QVERIFY2(timer.elapsed() < 3'000, "Search exceeded its total deadline envelope");
}

void DaemonWorkspaceFilesTest::rejectsScopeTraversalSymlinkBinaryOversizedAndStale() {
    QTemporaryDir root;
    QTemporaryDir outside;
    QVERIFY(root.isValid() && outside.isValid());
    git(root.path(), {QStringLiteral("init"), QStringLiteral("-q")});
    git(root.path(), {QStringLiteral("config"), QStringLiteral("user.email"),
                      QStringLiteral("fixture@example.invalid")});
    git(root.path(),
        {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Fixture")});
    writeFile(root.filePath(QStringLiteral("safe.txt")), "safe\n");
    git(root.path(), {QStringLiteral("add"), QStringLiteral(".")});
    git(root.path(), {QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("fixture")});
    writeFile(root.filePath(QStringLiteral("binary.bin")), QByteArray("a\0b", 3));
    writeFile(root.filePath(QStringLiteral("large.txt")),
              QByteArray(ReadOnlyWorkspaceFiles::maximumFileBytes + 1, 'x'));
    writeFile(outside.filePath(QStringLiteral("secret.txt")), "secret\n");
#if !defined(Q_OS_WIN) // QFile::link makes a .lnk shortcut here, not a symlink.
    QVERIFY(QFile::link(outside.filePath(QStringLiteral("secret.txt")),
                        root.filePath(QStringLiteral("link.txt"))));
#endif

    ReadOnlyWorkspaceFiles files({QStringLiteral("owner-1"), QStringLiteral("workspace-1"),
                                  QStringLiteral("machine-1"), QStringLiteral("repository-1"),
                                  QStringLiteral("worktree-1"), root.path()});
    const QString revision = files.revision();
    QJsonObject wrong = request(revision, QStringLiteral("safe.txt"));
    wrong.insert(QStringLiteral("machine_id"), QStringLiteral("other"));
    QCOMPARE(files.file(wrong).value(QStringLiteral("error_code")).toString(),
             QStringLiteral("scope_forbidden"));
    for (const auto& key : {QStringLiteral("repository_id"), QStringLiteral("worktree_id")}) {
        QJsonObject unknown = request(revision, QStringLiteral("safe.txt"));
        unknown.insert(key, QStringLiteral("unregistered"));
        QCOMPARE(files.file(unknown).value(QStringLiteral("error_code")).toString(),
                 QStringLiteral("scope_forbidden"));
    }
    QCOMPARE(files.file(request(revision, root.filePath(QStringLiteral("safe.txt"))))
                 .value(QStringLiteral("error_code"))
                 .toString(),
             QStringLiteral("invalid_path"));
    QCOMPARE(files.file(request(revision, QStringLiteral("../secret.txt")))
                 .value(QStringLiteral("error_code"))
                 .toString(),
             QStringLiteral("invalid_path"));
    QCOMPARE(files.file(request(revision, QStringLiteral("nested/.git/config")))
                 .value(QStringLiteral("error_code"))
                 .toString(),
             QStringLiteral("invalid_path"));
#if !defined(Q_OS_WIN)
    QCOMPARE(files.file(request(revision, QStringLiteral("link.txt")))
                 .value(QStringLiteral("error_code"))
                 .toString(),
             QStringLiteral("symlink_unsupported"));
#endif
    // Case-insensitive file systems resolve these to the repository's .git directory.
    for (const QString& gitPath : {QStringLiteral(".GIT/config"), QStringLiteral(".Git/HEAD")}) {
        QCOMPARE(
            files.file(request(revision, gitPath)).value(QStringLiteral("error_code")).toString(),
            QStringLiteral("invalid_path"));
    }
#if !defined(Q_OS_WIN) // QFile::link makes a .lnk shortcut, not a symlink.
    // A linked directory in the middle of the path must not be followed out of the worktree.
    QVERIFY(QFile::link(outside.path(), root.filePath(QStringLiteral("linkdir"))));
    QCOMPARE(files.file(request(files.revision(), QStringLiteral("linkdir/secret.txt")))
                 .value(QStringLiteral("error_code"))
                 .toString(),
             QStringLiteral("symlink_unsupported"));
#endif
#if defined(Q_OS_UNIX)
    // Opening a FIFO must fail immediately instead of blocking the daemon thread.
    const QByteArray fifo = QFile::encodeName(root.filePath(QStringLiteral("pipe")));
    QCOMPARE(::mkfifo(fifo.constData(), 0600), 0);
    QElapsedTimer fifoTimer;
    fifoTimer.start();
    QCOMPARE(files.file(request(files.revision(), QStringLiteral("pipe")))
                 .value(QStringLiteral("error_code"))
                 .toString(),
             QStringLiteral("permission_denied"));
    QVERIFY(fifoTimer.elapsed() < 5'000);
    QVERIFY(QFile::remove(root.filePath(QStringLiteral("pipe"))));
#endif
#if !defined(Q_OS_WIN)
    QVERIFY(QFile::remove(root.filePath(QStringLiteral("linkdir"))));
#endif
    QCOMPARE(files.file(request(revision, QStringLiteral("binary.bin")))
                 .value(QStringLiteral("error_code"))
                 .toString(),
             QStringLiteral("binary"));
    QCOMPARE(files.file(request(revision, QStringLiteral("large.txt")))
                 .value(QStringLiteral("error_code"))
                 .toString(),
             QStringLiteral("oversized"));
    writeFile(root.filePath(QStringLiteral("safe.txt")), "evil\n");
    QCOMPARE(files.file(request(revision, QStringLiteral("safe.txt")))
                 .value(QStringLiteral("error_code"))
                 .toString(),
             QStringLiteral("stale_revision"));
}

void DaemonWorkspaceFilesTest::publishedFenceServesTheWorktreeAsItIsNow() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    initRepository(root.path());
    const QString published = ReadOnlyWorkspaceFiles(scopeFor(root.path())).revision();
    QVERIFY(!published.isEmpty());
    // An agent edits the file after the revision the phone saw was published.
    writeFile(root.filePath(QStringLiteral("README.md")), "Edited\n");

    const ReadOnlyWorkspaceFiles live(scopeFor(root.path()));
    QCOMPARE(live.file(request(published, QStringLiteral("README.md")))
                 .value(QStringLiteral("error_code"))
                 .toString(),
             QStringLiteral("stale_revision"));

    const ReadOnlyWorkspaceFiles fenced(scopeFor(root.path()),
                                        ReadOnlyWorkspaceFiles::RevisionFence::Published);
    const QJsonObject file = fenced.file(request(published, QStringLiteral("README.md")));
    QVERIFY(file.value(QStringLiteral("ok")).toBool());
    QCOMPARE(file.value(QStringLiteral("revision")).toString(), published);
    QVERIFY(file.value(QStringLiteral("content")).toString().contains(QStringLiteral("Edited")));
    const QJsonObject diff = fenced.diff(request(published, QStringLiteral("README.md")));
    QVERIFY(diff.value(QStringLiteral("ok")).toBool());
    QCOMPARE(diff.value(QStringLiteral("revision")).toString(), published);
    // A request still has to name a revision.
    QCOMPARE(fenced.file(request({}, QStringLiteral("README.md")))
                 .value(QStringLiteral("error_code"))
                 .toString(),
             QStringLiteral("stale_revision"));
}

// File-service checks need only QCoreApplication, even with transitive UI libraries.
QTEST_GUILESS_MAIN(DaemonWorkspaceFilesTest)
#include "DaemonWorkspaceFilesTest.moc"
