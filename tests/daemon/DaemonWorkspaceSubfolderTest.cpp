// A workspace may be a folder below the top of its repository. A paired device then reads that
// folder alone, with every path relative to it, although Git names some paths from the top.
#include "workspace/ReadOnlyWorkspaceFiles.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using faifocode::daemon::ReadOnlyWorkspaceFiles;
using faifocode::daemon::WorkspaceFileScope;

namespace {

void writeFile(const QString& path, const QByteArray& content) {
    QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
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

QByteArray json(const QJsonObject& value) { return QJsonDocument(value).toJson(); }

QString errorOf(const QJsonObject& value) {
    return value.value(QStringLiteral("error_code")).toString();
}

// A repository with changes of every kind below `folder` and beside it.
struct Repository {
    QTemporaryDir top;
    QString folder;

    explicit Repository(QString below) : folder(std::move(below)) {
        const auto at = [this](const QString& name) { return top.filePath(folder + name); };
        git(top.path(), {QStringLiteral("init"), QStringLiteral("-q")});
        git(top.path(), {QStringLiteral("config"), QStringLiteral("user.email"),
                         QStringLiteral("fixture@example.invalid")});
        git(top.path(),
            {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Fixture")});
        git(top.path(),
            {QStringLiteral("config"), QStringLiteral("core.autocrlf"), QStringLiteral("false")});
        // The ignore rule lives above the opened folder.
        writeFile(top.filePath(QStringLiteral(".gitignore")), "*.log\n");
        writeFile(at(QStringLiteral("edited.txt")), "needle one\n");
        writeFile(at(QStringLiteral("staged.txt")), "one\n");
        writeFile(at(QStringLiteral("gone.txt")), "one\n");
        writeFile(at(QStringLiteral(".env")), "TOKEN=old\n");
        writeFile(top.filePath(QStringLiteral("outside/other.txt")), "needle outside\n");
        writeFile(top.filePath(QStringLiteral("outside/moved.txt")), "moved from beside\n");
        git(top.path(), {QStringLiteral("add"), QStringLiteral(".")});
        git(top.path(), {QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("files")});

        writeFile(at(QStringLiteral("edited.txt")), "needle two\n");
        writeFile(at(QStringLiteral("staged.txt")), "two\n");
        git(top.path(), {QStringLiteral("add"), folder + QStringLiteral("staged.txt")});
        QVERIFY(QFile::remove(at(QStringLiteral("gone.txt"))));
        writeFile(at(QStringLiteral("new.txt")), "needle new\n");
        writeFile(at(QStringLiteral("build.log")), "needle ignored-secret\n");
        writeFile(at(QStringLiteral(".env")), "TOKEN=needle-new-secret\n");
        writeFile(top.filePath(QStringLiteral("outside/other.txt")), "needle outside-secret\n");
        writeFile(top.filePath(QStringLiteral("outside/private-name.txt")), "needle outside\n");
        git(top.path(), {QStringLiteral("mv"), QStringLiteral("outside/moved.txt"),
                         folder + QStringLiteral("moved.txt")});
    }

    QString root() const { return QDir::cleanPath(top.filePath(folder)); }

    std::unique_ptr<ReadOnlyWorkspaceFiles> files() const {
        return std::make_unique<ReadOnlyWorkspaceFiles>(WorkspaceFileScope{
            QStringLiteral("owner-1"), QStringLiteral("workspace-1"), QStringLiteral("machine-1"),
            QStringLiteral("repository-1"), QStringLiteral("worktree-1"), root()});
    }
};

void folders() {
    QTest::addColumn<QString>("folder");
    QTest::newRow("child") << QStringLiteral("app/");
    QTest::newRow("deeper, spaced and accented") << QStringLiteral("nested/ứng dụng/");
}

} // namespace

class DaemonWorkspaceSubfolderTest final : public QObject {
    Q_OBJECT

  private slots:
    void diffShowsChangedFiles_data() { folders(); }
    void diffShowsChangedFiles();
    void diffStillRefusesWhatIsWithheld_data() { folders(); }
    void diffStillRefusesWhatIsWithheld();
    void modifiedListStaysBelowTheOpenedFolder_data() { folders(); }
    void modifiedListStaysBelowTheOpenedFolder();
    void revisionMovesWhenADirtyFileChangesAgain_data() { folders(); }
    void revisionMovesWhenADirtyFileChangesAgain();
    void searchAndTreeStayBelowTheOpenedFolder_data() { folders(); }
    void searchAndTreeStayBelowTheOpenedFolder();
};

void DaemonWorkspaceSubfolderTest::diffShowsChangedFiles() {
    QFETCH(QString, folder);
    const Repository repository(folder);
    const auto files = repository.files();
    const QString revision = files->revision();
    QVERIFY(!revision.isEmpty());

    const QList<std::pair<QString, QString>> expected{
        {QStringLiteral("edited.txt"), QStringLiteral("+needle two")},
        {QStringLiteral("staged.txt"), QStringLiteral("+two")},
        {QStringLiteral("gone.txt"), QStringLiteral("deleted file mode 100644")},
        {QStringLiteral("new.txt"), QStringLiteral("+needle new")},
        {QStringLiteral("moved.txt"), QStringLiteral("+moved from beside")}};
    for (const auto& [path, line] : expected) {
        const QJsonObject result = files->diff(request(revision, path));
        QVERIFY2(result.value(QStringLiteral("ok")).toBool(), json(result).constData());
        QCOMPARE(result.value(QStringLiteral("path")).toString(), path);
        const QString content = result.value(QStringLiteral("content")).toString();
        // The patch names the file as the request did, without the folders above the root.
        QVERIFY2(content.startsWith(QStringLiteral("diff --git a/%1 b/%1\n").arg(path)),
                 qPrintable(content));
        QVERIFY2(content.contains(line), qPrintable(content));
    }
}

void DaemonWorkspaceSubfolderTest::diffStillRefusesWhatIsWithheld() {
    QFETCH(QString, folder);
    const Repository repository(folder);
    const auto files = repository.files();
    const QString revision = files->revision();
    const QString up = QStringLiteral("../").repeated(folder.count(u'/'));

    const QList<std::pair<QString, QString>> refused{
        {up + QStringLiteral("outside/other.txt"), QStringLiteral("invalid_path")},
        {repository.top.filePath(QStringLiteral("outside/other.txt")),
         QStringLiteral("invalid_path")},
        // A path named from the top is only ever looked up below the root.
        {QStringLiteral("outside/other.txt"), QStringLiteral("missing")},
        {QStringLiteral(".env"), QStringLiteral("permission_denied")},
        {QStringLiteral("build.log"), QStringLiteral("permission_denied")}};
    for (const auto& [path, code] : refused) {
        const QJsonObject result = files->diff(request(revision, path));
        QVERIFY2(!result.value(QStringLiteral("ok")).toBool(), qPrintable(path));
        QCOMPARE(errorOf(result), code);
        QVERIFY2(!json(result).contains("secret"), qPrintable(path));
    }

    // A deleted secret stays withheld: the patch would carry what it held.
    QVERIFY(QFile::remove(QDir(repository.root()).filePath(QStringLiteral(".env"))));
    const QJsonObject result = files->diff(request(files->revision(), QStringLiteral(".env")));
    QCOMPARE(errorOf(result), QStringLiteral("permission_denied"));
}

void DaemonWorkspaceSubfolderTest::modifiedListStaysBelowTheOpenedFolder() {
    QFETCH(QString, folder);
    const Repository repository(folder);
    const auto files = repository.files();
    QJsonObject query = request(files->revision(), QStringLiteral("."));
    query.insert(QStringLiteral("modified_only"), true);

    const QJsonObject result = files->tree(query);
    QVERIFY2(result.value(QStringLiteral("ok")).toBool(), json(result).constData());
    QStringList listed;
    for (const QJsonValue& entry : result.value(QStringLiteral("entries")).toArray()) {
        const QJsonObject object = entry.toObject();
        listed.append(object.value(QStringLiteral("path")).toString() + u' ' +
                      object.value(QStringLiteral("change_kind")).toString());
    }
    listed.sort();
    QCOMPARE(listed,
             QStringList({QStringLiteral("edited.txt modified"), QStringLiteral("gone.txt deleted"),
                          QStringLiteral("moved.txt added"), QStringLiteral("new.txt added"),
                          QStringLiteral("staged.txt modified")}));
}

void DaemonWorkspaceSubfolderTest::revisionMovesWhenADirtyFileChangesAgain() {
    QFETCH(QString, folder);
    const Repository repository(folder);
    const auto files = repository.files();
    const QString first = files->revision();
    QVERIFY(!first.isEmpty());
    QCOMPARE(files->revision(), first);
    // Same status records and same size: only the content tells the two apart.
    writeFile(QDir(repository.root()).filePath(QStringLiteral("edited.txt")), "needle six\n");
    QVERIFY(files->revision() != first);
    QCOMPARE(errorOf(files->diff(request(first, QStringLiteral("edited.txt")))),
             QStringLiteral("stale_revision"));
}

void DaemonWorkspaceSubfolderTest::searchAndTreeStayBelowTheOpenedFolder() {
    QFETCH(QString, folder);
    const Repository repository(folder);
    const auto files = repository.files();
    const QString revision = files->revision();

    QJsonObject query = request(revision);
    query.insert(QStringLiteral("query"), QStringLiteral("needle"));
    const QJsonObject found = files->search(query);
    QVERIFY2(found.value(QStringLiteral("ok")).toBool(), json(found).constData());
    QStringList matches;
    for (const QJsonValue& match : found.value(QStringLiteral("matches")).toArray())
        matches.append(match.toObject().value(QStringLiteral("path")).toString());
    matches.sort();
    QCOMPARE(matches, QStringList({QStringLiteral("edited.txt"), QStringLiteral("new.txt")}));

    const QJsonObject tree = files->tree(request(revision, QStringLiteral(".")));
    QVERIFY2(tree.value(QStringLiteral("ok")).toBool(), json(tree).constData());
    QStringList names;
    for (const QJsonValue& entry : tree.value(QStringLiteral("entries")).toArray())
        names.append(entry.toObject().value(QStringLiteral("path")).toString());
    names.sort();
    QCOMPARE(names, QStringList({QStringLiteral("edited.txt"), QStringLiteral("moved.txt"),
                                 QStringLiteral("new.txt"), QStringLiteral("staged.txt")}));
}

QTEST_GUILESS_MAIN(DaemonWorkspaceSubfolderTest)
#include "DaemonWorkspaceSubfolderTest.moc"
