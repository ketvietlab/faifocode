#include "workspace/OwnerWorkspaceFiles.h"
#include "protocol/DaemonProtocol.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QProcess>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

using namespace faifocode::daemon;

namespace {

QJsonObject request(const QString& type, const QJsonObject& payload) {
    return {{"protocol_version", protocol::currentVersion},
            {"message_id", QUuid::createUuid().toString()},
            {"message_type", type},
            {"payload", payload}};
}

QString sha256(const QByteArray& bytes) {
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QByteArray contents(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

bool writeFile(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

} // namespace

// ADR 0144 phase 3: the fs.* operations behind a machine window's Explorer and editor.
class OwnerWorkspaceFilesTest final : public QObject {
    Q_OBJECT

  private slots:
    void theOwnerListsReadsAndWritesARegisteredCheckout() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-fs-XXXXXX");
        const QString root = QFileInfo(directory.filePath("repo")).absoluteFilePath();
        QVERIFY(QDir().mkpath(root + "/src"));
        QCOMPARE(QProcess::execute("git", {"-C", root, "init", "-q"}), 0);
        QVERIFY(writeFile(root + "/src/main.cpp", "int main() {}\n"));
        QVERIFY(writeFile(root + "/.env", "SECRET=1\n"));
        LocalJournal journal(directory.filePath("journal.db"));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        QVERIFY(host.handleCommand(request("workspace.register", {{"path", root}}), "admin")
                    .value("ok")
                    .toBool());
        const auto call = [&host](const QString& type, const QJsonObject& payload) {
            return host.handleCommand(request(type, payload), "admin");
        };

        // The owner sees what a shell sees, hidden and ignored files included.
        const auto listing = call("fs.list", {{"path", root}});
        QVERIFY2(listing.value("ok").toBool(),
                 qPrintable(listing.value("error_message").toString()));
        QStringList names;
        for (const auto& value : listing.value("entries").toArray())
            names.append(value.toObject().value("name").toString());
        QVERIFY(names.contains("src"));
        QVERIFY(names.contains(".env"));
        QVERIFY(names.contains(".git"));

        const QString file = root + "/src/main.cpp";
        const auto read = call("fs.read", {{"path", file}});
        QVERIFY(read.value("ok").toBool());
        QCOMPARE(QByteArray::fromBase64(read.value("content_base64").toString().toLatin1()),
                 QByteArray("int main() {}\n"));
        const QString revision = read.value("sha256").toString();
        QCOMPARE(revision, sha256("int main() {}\n"));
        QCOMPARE(call("fs.stat", {{"path", file}}).value("sha256").toString(), revision);

        // A save names the content it replaces, so a change made on the machine meanwhile wins.
        const auto saved =
            call("fs.write", {{"path", file},
                              {"content_base64", QString::fromLatin1(QByteArray("int main() { "
                                                                                "return 0; }\n")
                                                                         .toBase64())},
                              {"expected_sha256", revision}});
        QVERIFY(saved.value("ok").toBool());
        QCOMPARE(contents(file), QByteArray("int main() { return 0; }\n"));
        const auto stale = call(
            "fs.write", {{"path", file},
                         {"content_base64", QString::fromLatin1(QByteArray("lost").toBase64())},
                         {"expected_sha256", revision}});
        QCOMPARE(stale.value("error_code").toString(), QString("conflict"));
        QCOMPARE(contents(file), QByteArray("int main() { return 0; }\n"));

        // New File and New Folder never replace what is there.
        const auto created = call(
            "fs.write",
            {{"path", root + "/src/new.h"}, {"content_base64", QString()}, {"create_only", true}});
        QVERIFY(created.value("ok").toBool());
        QVERIFY(QFileInfo(root + "/src/new.h").isFile());
        QCOMPARE(
            call("fs.write", {{"path", file}, {"content_base64", QString()}, {"create_only", true}})
                .value("error_code")
                .toString(),
            QString("exists"));
        QVERIFY(call("fs.mkdir", {{"path", root + "/docs"}}).value("ok").toBool());
        QVERIFY(QFileInfo(root + "/docs").isDir());
        QCOMPARE(call("fs.mkdir", {{"path", root + "/docs"}}).value("error_code").toString(),
                 QString("exists"));

        QVERIFY(call("fs.rename", {{"path", root + "/src/new.h"}, {"to", root + "/docs/new.h"}})
                    .value("ok")
                    .toBool());
        QVERIFY(QFileInfo(root + "/docs/new.h").isFile());
        QCOMPARE(call("fs.rename", {{"path", file}, {"to", root + "/docs/new.h"}})
                     .value("error_code")
                     .toString(),
                 QString("exists"));
        QCOMPARE(call("fs.rename", {{"path", root}, {"to", root + "-renamed"}})
                     .value("error_code")
                     .toString(),
                 QString("outside_workspace"));
        QCOMPARE(call("fs.remove", {{"path", root}}).value("error_code").toString(),
                 QString("forbidden"));
        QCOMPARE(call("fs.remove", {{"path", root + "/missing"}}).value("error_code").toString(),
                 QString("not_found"));
        QCOMPARE(call("fs.stat", {{"path", root + "/missing"}}).value("exists").toBool(true),
                 false);
    }

    void pathsOutsideTheCheckoutsAreRefused() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-fs-XXXXXX");
        const QString root = directory.filePath("repo");
        QVERIFY(QDir().mkpath(root));
        QVERIFY(writeFile(directory.filePath("outside.txt"), "private"));
        const OwnerWorkspaceFiles files({root});
        const auto code = [&files](const QString& type, const QJsonObject& payload) {
            return files.handle(type, payload).value("error_code").toString();
        };
        QCOMPARE(code("fs.read", {{"path", directory.filePath("outside.txt")}}),
                 QString("outside_workspace"));
        QCOMPARE(code("fs.read", {{"path", root + "/../outside.txt"}}),
                 QString("outside_workspace"));
        QCOMPARE(code("fs.read", {{"path", "repo/file"}}), QString("invalid_path"));
        QCOMPARE(code("fs.write", {{"path", root + "-sibling/file"}, {"content_base64", ""}}),
                 QString("outside_workspace"));
        QCOMPARE(code("fs.rename", {{"path", root + "/a"}, {"to", directory.filePath("b")}}),
                 QString("outside_workspace"));
#if !defined(Q_OS_WIN)
        // A link inside the checkout that leads out of it is refused too.
        QVERIFY(QFile::link(directory.filePath("outside.txt"), root + "/link.txt"));
        QCOMPARE(code("fs.read", {{"path", root + "/link.txt"}}), QString("outside_workspace"));
#endif
        // Larger files than one frame carries are refused with the reason.
        QVERIFY(writeFile(root + "/large.bin",
                          QByteArray(OwnerWorkspaceFiles::maximumFileBytes + 1, 'x')));
        QCOMPARE(code("fs.read", {{"path", root + "/large.bin"}}), QString("too_large"));
    }

    void onlyTheLocalSocketReachesThem() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-fs-XXXXXX");
        LocalJournal journal(directory.filePath("journal.db"));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        const auto reply = host.handleCommand(
            request("fs.read", {{"path", directory.filePath("journal.db")}}), "cloud-control-v2");
        QCOMPARE(reply.value("error_code").toString(), QString("forbidden"));
        // No checkout is registered, so nothing on the disk is reachable even locally.
        QCOMPARE(host.handleCommand(
                         request("fs.read", {{"path", directory.filePath("journal.db")}}), "admin")
                     .value("error_code")
                     .toString(),
                 QString("outside_workspace"));
        QVERIFY(protocol::features(protocol::currentMinor).contains(QStringLiteral("fs/1")));
    }
};

QTEST_GUILESS_MAIN(OwnerWorkspaceFilesTest)
#include "OwnerWorkspaceFilesTest.moc"
