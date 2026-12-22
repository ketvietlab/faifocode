// A file system may accept several spellings for one stored name. What a paired device may read
// is decided by the stored name, whichever spelling the request used.
#include "TestSymlink.h"
#include "workspace/ReadOnlyWorkspaceFiles.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

using faifocode::daemon::ReadOnlyWorkspaceFiles;
using faifocode::daemon::WorkspaceFileScope;

namespace {

const QByteArray marker = QByteArrayLiteral("private-marker");

QString composed(const QString& text) { return text.normalized(QString::NormalizationForm_C); }
QString decomposed(const QString& text) { return text.normalized(QString::NormalizationForm_D); }

// Creates `relative` below `root` with exactly these bytes as names. Qt's file classes
// decompose names on macOS, so they cannot make a composed one.
void writeFile(const QString& root, const QString& relative, const QByteArray& content) {
    const QStringList segments = relative.split(u'/', Qt::SkipEmptyParts);
    QByteArray path = root.toUtf8();
    for (qsizetype index = 0; index < segments.size(); ++index) {
        path += '/' + segments.at(index).toUtf8();
        if (index + 1 < segments.size())
            (void)::mkdir(path.constData(), 0700);
    }
    const int descriptor = ::open(path.constData(), O_WRONLY | O_CREAT | O_APPEND, 0600);
    QVERIFY(descriptor >= 0);
    QCOMPARE(::write(descriptor, content.constData(), size_t(content.size())),
             ssize_t(content.size()));
    ::close(descriptor);
}

QByteArray git(const QString& root, const QStringList& arguments) {
    QProcess process;
    process.setProgram(QStringLiteral("git"));
    process.setArguments(QStringList{QStringLiteral("-C"), root} + arguments);
    process.start();
    if (!process.waitForFinished() || process.exitCode() != 0)
        qWarning() << "git failed:" << arguments << process.readAllStandardError();
    return process.readAllStandardOutput().trimmed();
}

void initRepository(const QString& root) {
    git(root, {QStringLiteral("init"), QStringLiteral("-q")});
    git(root, {QStringLiteral("config"), QStringLiteral("user.email"),
               QStringLiteral("fixture@example.invalid")});
    git(root, {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Fixture")});
    writeFile(root, QStringLiteral("README.md"), "Fixture\n");
    git(root, {QStringLiteral("add"), QStringLiteral(".")});
    git(root, {QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("fixture")});
}

WorkspaceFileScope scopeFor(const QString& root) {
    return {QStringLiteral("owner-1"),    QStringLiteral("workspace-1"),
            QStringLiteral("machine-1"),  QStringLiteral("repository-1"),
            QStringLiteral("worktree-1"), root};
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

bool carriesMarker(const QJsonObject& reply) {
    return QJsonDocument(reply).toJson().contains(marker);
}

QString folderOf(const QString& path) {
    return path.left(std::max(path.lastIndexOf(u'/'), qsizetype{0}));
}

// The values of `key` in a listing or search reply, composed so that spellings compare.
QStringList values(const QJsonObject& reply, const QString& list, const QString& key) {
    QStringList found;
    for (const QJsonValue& entry : reply.value(list).toArray())
        found << composed(entry.toObject().value(key).toString());
    return found;
}

QJsonObject searchReply(const ReadOnlyWorkspaceFiles& files, const QString& revision) {
    QJsonObject search = request(revision);
    search.insert(QStringLiteral("query"), QString::fromUtf8(marker));
    return files.search(search);
}

QJsonObject modifiedTree(const ReadOnlyWorkspaceFiles& files, const QString& revision) {
    QJsonObject tree = request(revision);
    tree.insert(QStringLiteral("modified_only"), true);
    return files.tree(tree);
}

// Which device reads hand out `stored`, or its content, when asked for it as `asked`.
QStringList readsThatShare(const ReadOnlyWorkspaceFiles& files, const QString& stored,
                           const QString& asked) {
    const QString revision = files.revision();
    QStringList shared;
    if (carriesMarker(files.file(request(revision, asked))))
        shared << QStringLiteral("file");
    if (carriesMarker(files.diff(request(revision, asked))))
        shared << QStringLiteral("diff");
    QByteArray bytes;
    (void)files.readImage(asked, &bytes);
    if (bytes.contains(marker))
        shared << QStringLiteral("image");
    const QJsonObject listing = files.tree(request(revision, folderOf(asked)));
    const QString name = composed(stored.mid(stored.lastIndexOf(u'/') + 1));
    // Inside .git even the list of names stays private.
    if (stored.startsWith(QStringLiteral(".git/"))
            ? !listing.value(QStringLiteral("entries")).toArray().isEmpty()
            : values(listing, QStringLiteral("entries"), QStringLiteral("name")).contains(name))
        shared << QStringLiteral("tree");
    for (const QString& path :
         values(modifiedTree(files, revision), QStringLiteral("entries"), QStringLiteral("name"))) {
        if (path == name)
            shared << QStringLiteral("modified tree");
    }
    if (!searchReply(files, revision).value(QStringLiteral("matches")).toArray().isEmpty())
        shared << QStringLiteral("search");
    return shared;
}

} // namespace

class DaemonWorkspaceFileNamesTest final : public QObject {
    Q_OBJECT

  private slots:
    void withheldFilesStayWithheldUnderOtherSpellings_data();
    void withheldFilesStayWithheldUnderOtherSpellings();
    void trackedNamesNeverShowAnotherStoredFile();
    void ordinaryFilesKeepReading_data();
    void ordinaryFilesKeepReading();
    void recordedFilesFollowTheStoredName();
    void checkoutsOpenedByAnotherNameKeepReading_data();
    void checkoutsOpenedByAnotherNameKeepReading();
};

void DaemonWorkspaceFileNamesTest::withheldFilesStayWithheldUnderOtherSpellings_data() {
    QTest::addColumn<QString>("ignore");
    QTest::addColumn<QString>("stored");
    QTest::addColumn<QString>("asked");
    const auto row = [](const char* label, const QString& ignore, const QString& stored,
                        const QString& asked) {
        QTest::newRow(label) << ignore << stored << asked;
    };
    const QString word = composed(QString::fromUtf8("ri\xc3\xaang"));
    const QString apart = decomposed(word);
    const QString txt = QStringLiteral(".txt");
    const QString longS = QString(QChar(0x017F));

    row("secret-as-stored", {}, "id_rsa", "id_rsa");
    row("secret-upper-case", {}, "id_rsa", "ID_RSA");
    row("secret-long-s", {}, "id_rsa", "id_r" + longS + "a");
    row("secret-long-s-json", {}, "credentials.json", "credential" + longS + ".json");
    row("secret-sharp-s", {}, ".pgpass", QString::fromUtf8(".pgpa\xc3\x9f"));
    row("secret-ligature", {}, "app.keystore", QString::fromUtf8("app.key\xef\xac\x86ore"));
    row("secret-kelvin", {}, "app.key",
        QString::fromUtf8("app.\xe2\x84\xaa"
                          "ey"));
    row("secret-folder", {}, "vault.keystore/notes.txt",
        QString::fromUtf8("vault.key\xef\xac\x86ore/notes.txt"));
    row("git-upper-case", {}, ".git/config", ".GIT/config");
    row("ignored-as-stored", "local.txt\n", "local.txt", "local.txt");
    row("ignored-upper-case", "local.txt\n", "local.txt", "LOCAL.TXT");
    row("ignored-long-s", "notes-secret.txt\n", "notes-secret.txt", "note" + longS + "-secret.txt");
    row("ignored-accent-upper-case", word + txt + "\n", word + txt, (word + txt).toUpper());
    row("ignored-accent-asked-decomposed", word + txt + "\n", word + txt, apart + txt);
    row("ignored-folder-upper-case", "private/\n", "private/notes.txt", "PRIVATE/notes.txt");
    row("ignored-folder-accent", word + "/\n", word + "/notes.txt", word.toUpper() + "/notes.txt");
    // The pattern and the stored name in the same decomposed form.
    row("ignored-both-decomposed", apart + txt + "\n", apart + txt, apart + txt);
    row("ignored-folder-both-decomposed", apart + "/\n", apart + "/notes.txt",
        apart + "/notes.txt");
#ifdef Q_OS_MACOS
    row("ignored-both-decomposed-asked-composed", apart + txt + "\n", apart + txt, word + txt);
    row("ignored-folder-both-decomposed-asked-composed", apart + "/\n", apart + "/notes.txt",
        word + "/notes.txt");
    // Git on macOS compares names composed, however the file system stores them.
    row("ignored-stored-decomposed", word + txt + "\n", apart + txt, apart + txt);
    row("ignored-stored-decomposed-asked-composed", word + txt + "\n", apart + txt, word + txt);
    row("ignored-folder-stored-decomposed", word + "/\n", apart + "/notes.txt",
        word + "/notes.txt");
#endif
}

void DaemonWorkspaceFileNamesTest::withheldFilesStayWithheldUnderOtherSpellings() {
    QFETCH(QString, ignore);
    QFETCH(QString, stored);
    QFETCH(QString, asked);
    QTemporaryDir root;
    QVERIFY(root.isValid());
    initRepository(root.path());
    if (!ignore.isEmpty())
        writeFile(root.path(), QStringLiteral(".gitignore"), ignore.toUtf8());
    writeFile(root.path(), stored, "# " + marker + "\n");

    const ReadOnlyWorkspaceFiles files(scopeFor(root.path()));
    QCOMPARE(readsThatShare(files, stored, asked), QStringList{});
}

// The index holds one spelling and the disk another that the file system takes for the same.
void DaemonWorkspaceFileNamesTest::trackedNamesNeverShowAnotherStoredFile() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    initRepository(root.path());
    const QString tracked = "id_r" + QString(QChar(0x017F)) + "a";
    const QByteArray blob = git(root.path(), {QStringLiteral("hash-object"), QStringLiteral("-w"),
                                              QStringLiteral("README.md")});
    git(root.path(),
        {QStringLiteral("update-index"), QStringLiteral("--add"), QStringLiteral("--cacheinfo"),
         "100644," + QString::fromLatin1(blob) + "," + tracked});
    git(root.path(), {QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("entry")});
    writeFile(root.path(), QStringLiteral("id_rsa"), marker + "\n");

    const ReadOnlyWorkspaceFiles files(scopeFor(root.path()));
    QCOMPARE(readsThatShare(files, QStringLiteral("id_rsa"), tracked), QStringList{});
}

void DaemonWorkspaceFileNamesTest::ordinaryFilesKeepReading_data() {
    QTest::addColumn<QString>("stored");
    QTest::addColumn<QString>("asked");
    const auto row = [](const char* label, const QString& stored, const QString& asked) {
        QTest::newRow(label) << stored << asked;
    };
    const QString accent = composed(QString::fromUtf8("th\xc6\xb0 m\xe1\xbb\xa5"
                                                      "c/t\xe1\xbb\x87p m\xe1\xba\xabu.txt"));
    row("plain", "docs/guide.txt", "docs/guide.txt");
    row("accents-composed", accent, accent);
    row("accents-decomposed", decomposed(accent), decomposed(accent));
#ifdef Q_OS_MACOS
    row("accents-composed-asked-decomposed", accent, decomposed(accent));
    row("accents-decomposed-asked-composed", decomposed(accent), accent);
    row("other-case", "Docs/Guide.txt", "docs/guide.txt");
#endif
}

void DaemonWorkspaceFileNamesTest::ordinaryFilesKeepReading() {
    QFETCH(QString, stored);
    QFETCH(QString, asked);
    QTemporaryDir root;
    QVERIFY(root.isValid());
    initRepository(root.path());
    writeFile(root.path(), QStringLiteral(".gitignore"), "*.log\n");
    writeFile(root.path(), stored, marker + "\n");

    const ReadOnlyWorkspaceFiles files(scopeFor(root.path()));
    const QString revision = files.revision();
    const QJsonObject reply = files.file(request(revision, asked));
    QVERIFY2(carriesMarker(reply), QJsonDocument(reply).toJson().constData());
    QCOMPARE(reply.value(QStringLiteral("path")).toString(), asked);
    const QJsonObject difference = files.diff(request(revision, asked));
    QVERIFY2(carriesMarker(difference), QJsonDocument(difference).toJson().constData());
    QCOMPARE(difference.value(QStringLiteral("path")).toString(), asked);
    QByteArray bytes;
    QCOMPARE(files.readImage(asked, &bytes), QString{});
    QVERIFY(bytes.contains(marker));
    // A listing names the entry below the folder that was asked for; search uses Git's name.
    const QString listed =
        composed(folderOf(asked) + u'/' + stored.mid(stored.lastIndexOf(u'/') + 1));
    QCOMPARE(values(files.tree(request(revision, folderOf(asked))), QStringLiteral("entries"),
                    QStringLiteral("path")),
             QStringList{listed});
    QVERIFY(values(modifiedTree(files, revision), QStringLiteral("entries"), QStringLiteral("path"))
                .contains(composed(stored)));
    QCOMPARE(
        values(searchReply(files, revision), QStringLiteral("matches"), QStringLiteral("path")),
        QStringList{composed(stored)});
}

void DaemonWorkspaceFileNamesTest::recordedFilesFollowTheStoredName() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    initRepository(root.path());
    const QString word = composed(QString::fromUtf8("ri\xc3\xaang"));
    const QString first = word + QStringLiteral("-1.txt");
    const QString second = word + QStringLiteral("-2.txt");
    const QString open = word + QStringLiteral("-3.txt");
    writeFile(root.path(), QStringLiteral(".gitignore"),
              (first + "\n" + decomposed(second) + "\n").toUtf8());
    writeFile(root.path(), decomposed(first), marker + "\n");
    writeFile(root.path(), decomposed(second), marker + "\n");
    writeFile(root.path(), decomposed(open), marker + "\n");

    const QString canonical = QFileInfo(root.path()).canonicalFilePath() + u'/';
    for (const QString& name : {first, second, first.toUpper()})
        QVERIFY2(!carriesMarker(ReadOnlyWorkspaceFiles::readRecordedFile(canonical + name)),
                 qPrintable(name));
#ifdef Q_OS_MACOS
    const QJsonObject reply = ReadOnlyWorkspaceFiles::readRecordedFile(canonical + open);
    QVERIFY2(carriesMarker(reply), QJsonDocument(reply).toJson().constData());
#endif
}

void DaemonWorkspaceFileNamesTest::checkoutsOpenedByAnotherNameKeepReading_data() {
    QTest::addColumn<QString>("folder");
    const QString project = composed(QString::fromUtf8("d\xe1\xbb\xb1 \xc3\xa1n"));
    QTest::newRow("plain") << QStringLiteral("a-checkout");
    QTest::newRow("composed") << project;
    QTest::newRow("decomposed") << decomposed(project);
}

void DaemonWorkspaceFileNamesTest::checkoutsOpenedByAnotherNameKeepReading() {
    QFETCH(QString, folder);
    QTemporaryDir parent;
    QVERIFY(parent.isValid());
    const QString checkout = parent.filePath(folder);
    QCOMPARE(::mkdir(checkout.toUtf8().constData(), 0700), 0);
    initRepository(checkout);
    writeFile(checkout, QStringLiteral("docs/guide.txt"), marker + "\n");
    const QString linked = parent.filePath(QStringLiteral("linked"));
    QCOMPARE(faifocode::test::createSymlink(checkout, linked, true), QString());

    for (const QString& root : {checkout, linked}) {
        const ReadOnlyWorkspaceFiles files(scopeFor(root));
        const QString revision = files.revision();
        const QString path = QStringLiteral("docs/guide.txt");
        QVERIFY2(carriesMarker(files.file(request(revision, path))), qPrintable(root));
        QCOMPARE(values(files.tree(request(revision, QStringLiteral("docs"))),
                        QStringLiteral("entries"), QStringLiteral("path")),
                 QStringList{path});
        QCOMPARE(
            values(searchReply(files, revision), QStringLiteral("matches"), QStringLiteral("path")),
            QStringList{path});
    }
}

QTEST_GUILESS_MAIN(DaemonWorkspaceFileNamesTest)
#include "DaemonWorkspaceFileNamesTest.moc"
