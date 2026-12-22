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

#ifdef Q_OS_WIN
#include <windows.h>
#endif

using faifocode::daemon::ReadOnlyWorkspaceFiles;
using faifocode::daemon::WorkspaceFileScope;

namespace {

const QByteArray marker = QByteArrayLiteral("private-marker");

void writeFile(const QString& path, const QByteArray& content) {
    QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
    QFile file(path);
    QVERIFY2(file.open(QIODevice::WriteOnly | QIODevice::Append), qPrintable(file.errorString()));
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

void initRepository(const QString& root) {
    git(root, {QStringLiteral("init"), QStringLiteral("-q")});
    git(root, {QStringLiteral("config"), QStringLiteral("user.email"),
               QStringLiteral("fixture@example.invalid")});
    git(root, {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Fixture")});
    writeFile(QDir(root).filePath(QStringLiteral("README.md")), "Fixture\n");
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

// Which device reads hand out the content of `stored` when asked for it as `asked`.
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
    const qsizetype slash = asked.lastIndexOf(u'/');
    const QString folder = slash < 0 ? QString{} : asked.left(slash);
    const QString name = stored.mid(stored.lastIndexOf(u'/') + 1);
    const QJsonArray entries =
        files.tree(request(revision, folder)).value(QStringLiteral("entries")).toArray();
    for (const QJsonValue& entry : entries) {
        if (entry.toObject().value(QStringLiteral("name")).toString() == name &&
            !stored.startsWith(QStringLiteral(".git/")))
            shared << QStringLiteral("tree");
    }
    // Inside .git even the list of names stays private.
    if (stored.startsWith(QStringLiteral(".git/")) && !entries.isEmpty())
        shared << QStringLiteral("tree");
    QJsonObject search = request(revision);
    search.insert(QStringLiteral("query"), QString::fromUtf8(marker));
    if (!files.search(search).value(QStringLiteral("matches")).toArray().isEmpty())
        shared << QStringLiteral("search");
    return shared;
}

} // namespace

class DaemonWorkspaceFileNamesTest final : public QObject {
    Q_OBJECT

  private slots:
    void withheldFilesStayWithheldUnderOtherSpellings_data();
    void withheldFilesStayWithheldUnderOtherSpellings();
    void ordinaryFilesKeepReading_data();
    void ordinaryFilesKeepReading();
    void recordedFilesFollowTheStoredName();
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
    const QString rieng = QString::fromUtf8("ri\xc3\xaang");
    const QString decomposed = rieng.normalized(QString::NormalizationForm_D);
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
    row("ignored-accent-upper-case", rieng + txt + "\n", rieng + txt, (rieng + txt).toUpper());
    row("ignored-accent-decomposed", rieng + txt + "\n", rieng + txt, decomposed + txt);
    row("ignored-folder-upper-case", "private/\n", "private/notes.txt", "PRIVATE/notes.txt");
    row("ignored-folder-accent", rieng + "/\n", rieng + "/notes.txt",
        rieng.toUpper() + "/notes.txt");
#ifdef Q_OS_MACOS
    // Git on macOS compares names composed, however the file system stores them.
    row("ignored-stored-decomposed", rieng + txt + "\n", decomposed + txt, decomposed + txt);
    row("ignored-stored-decomposed-asked-composed", rieng + txt + "\n", decomposed + txt,
        rieng + txt);
#endif
#ifdef Q_OS_WIN
    row("secret-stream", {}, "id_rsa", "id_rsa::$DATA");
    row("secret-trailing-dot", {}, "id_rsa", "id_rsa.");
    row("secret-trailing-space", {}, "id_rsa", "id_rsa ");
    row("secret-short-name", {}, "credentials.json", "CREDEN~1.JSO");
    row("git-stream", {}, ".git/config", ".git::$INDEX_ALLOCATION/config");
    row("git-trailing-dot", {}, ".git/config", ".git./config");
    row("git-short-name", {}, ".git/config", "GIT~1/config");
    row("ignored-stream", "local-settings.txt\n", "local-settings.txt",
        "local-settings.txt::$DATA");
    row("ignored-trailing-dot", "local-settings.txt\n", "local-settings.txt",
        "local-settings.txt.");
    row("ignored-short-name", "local-settings.txt\n", "local-settings.txt", "LOCAL-~1.TXT");
    row("ignored-folder-short-name", "private-folder/\n", "private-folder/notes.txt",
        "PRIVAT~1/notes.txt");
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
        writeFile(root.filePath(QStringLiteral(".gitignore")), ignore.toUtf8());
    writeFile(root.filePath(stored), "# " + marker + "\n");
    // Short rows name a spelling the volume may not offer; the rest pass where it is another file.
    if (asked.contains(u'~') && !QFile::exists(root.filePath(asked)))
        QSKIP("this volume keeps no short names");
    qInfo() << "the file system opens this spelling:" << QFile::exists(root.filePath(asked));

    const ReadOnlyWorkspaceFiles files(scopeFor(root.path()));
    QCOMPARE(readsThatShare(files, stored, asked), QStringList{});
}

void DaemonWorkspaceFileNamesTest::ordinaryFilesKeepReading_data() {
    QTest::addColumn<QString>("stored");
    QTest::addColumn<QString>("asked");
    const auto row = [](const char* label, const QString& stored, const QString& asked) {
        QTest::newRow(label) << stored << asked;
    };
    const QString accent = QString::fromUtf8("th\xc6\xb0 m\xe1\xbb\xa5"
                                             "c/t\xe1\xbb\x87p m\xe1\xba\xabu.txt");
    row("accents-and-spaces", accent, accent);
    row("inner-dots", "a.b/c..d.v2.final.txt", "a.b/c..d.v2.final.txt");
    const QString deep = QString(QStringLiteral("a-rather-long-folder-name/")).repeated(9);
    row("long-path", deep + "notes.txt", deep + "notes.txt");
    row("long-name", "a-file-name-long-enough-to-get-a-short-one.txt",
        "a-file-name-long-enough-to-get-a-short-one.txt");
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    row("other-case", "Docs/Guide.txt", "docs/guide.txt");
#endif
#ifdef Q_OS_MACOS
    row("decomposed", accent.normalized(QString::NormalizationForm_D), accent);
#endif
}

void DaemonWorkspaceFileNamesTest::ordinaryFilesKeepReading() {
    QFETCH(QString, stored);
    QFETCH(QString, asked);
    QTemporaryDir root;
    QVERIFY(root.isValid());
    initRepository(root.path());
    writeFile(root.filePath(stored), marker + "\n");

    const ReadOnlyWorkspaceFiles files(scopeFor(root.path()));
    const QString revision = files.revision();
    const QJsonObject reply = files.file(request(revision, asked));
    QVERIFY2(carriesMarker(reply), QJsonDocument(reply).toJson().constData());
    QByteArray bytes;
    QCOMPARE(files.readImage(asked, &bytes), QString{});
    QVERIFY(bytes.contains(marker));
    const qsizetype slash = asked.lastIndexOf(u'/');
    const QJsonObject listing =
        files.tree(request(revision, asked.left(std::max(slash, qsizetype{0}))));
    QVERIFY(!listing.value(QStringLiteral("entries")).toArray().isEmpty());
}

void DaemonWorkspaceFileNamesTest::recordedFilesFollowTheStoredName() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    initRepository(root.path());
    const QString stored = QString::fromUtf8("ri\xc3\xaang.txt");
    writeFile(root.filePath(QStringLiteral(".gitignore")), (stored + "\n").toUtf8());
    writeFile(root.filePath(stored), marker + "\n");

    const QString canonical = QFileInfo(root.path()).canonicalFilePath();
    for (const QString& name : {stored, stored.toUpper()})
        QVERIFY2(!carriesMarker(ReadOnlyWorkspaceFiles::readRecordedFile(canonical + u'/' + name)),
                 qPrintable(name));
}

void DaemonWorkspaceFileNamesTest::checkoutsOpenedByAnotherNameKeepReading() {
    QTemporaryDir parent;
    QVERIFY(parent.isValid());
    const QString checkout = parent.filePath(QStringLiteral("a-checkout-with-a-long-folder-name"));
    QVERIFY(QDir().mkpath(checkout));
    initRepository(checkout);
    writeFile(checkout + QStringLiteral("/docs/guide.txt"), marker + "\n");

    const QString linked = parent.filePath(QStringLiteral("linked"));
    QCOMPARE(faifocode::test::createFolderLink(checkout, linked), QString());
    QStringList roots{linked};
#ifdef Q_OS_WIN
    wchar_t shortName[MAX_PATH] = {};
    const std::wstring longName = QDir::toNativeSeparators(checkout).toStdWString();
    if (GetShortPathNameW(longName.c_str(), shortName, MAX_PATH) > 0)
        roots << QDir::fromNativeSeparators(QString::fromWCharArray(shortName));
#endif
    for (const QString& root : std::as_const(roots)) {
        const ReadOnlyWorkspaceFiles files(scopeFor(root));
        const QString revision = files.revision();
        const QString path = QStringLiteral("docs/guide.txt");
        QVERIFY2(carriesMarker(files.file(request(revision, path))), qPrintable(root));
        QVERIFY2(!files.tree(request(revision, QStringLiteral("docs")))
                      .value(QStringLiteral("entries"))
                      .toArray()
                      .isEmpty(),
                 qPrintable(root));
    }
}

QTEST_GUILESS_MAIN(DaemonWorkspaceFileNamesTest)
#include "DaemonWorkspaceFileNamesTest.moc"
