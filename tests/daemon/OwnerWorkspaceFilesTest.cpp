#include "workspace/OwnerWorkspaceFiles.h"
#include "protocol/DaemonProtocol.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"
#include "workspace/OwnerFileParts.h"
#include "workspace/OwnerWorkspaceGit.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QProcess>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

#if !defined(Q_OS_WIN)
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#endif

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
    void gitRunsOnlyApprovedFormsInTheRegisteredCheckout() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto root = QFileInfo(directory.path()).canonicalFilePath() + "/repo";
        QVERIFY(QDir().mkpath(root));
        const auto git = [&root](const QStringList& args) {
            return QProcess::execute("git", QStringList{"-C", root} + args);
        };
        QCOMPARE(git({"init", "-q"}), 0);
        QCOMPARE(git({"config", "user.name", "Test Author"}), 0);
        QCOMPARE(git({"config", "user.email", "test@example.invalid"}), 0);
        QCOMPARE(git({"config", "filter.test.clean", "touch filter-ran"}), 0);
        QCOMPARE(git({"config", "filter.test.required", "true"}), 0);
        QVERIFY(writeFile(root + "/.gitattributes", "*.bin filter=test\n"));
        QVERIFY(writeFile(root + "/-sample.bin", QByteArray("a\0b", 3)));
        const QStringList pin{"--git-dir", root + "/.git", "--work-tree", root};
        const auto payload = [](const QString& path, const QStringList& args) {
            return QJsonObject{{"path", path}, {"arguments", QJsonArray::fromStringList(args)}};
        };
        const auto call = [&](const QStringList& args) {
            return runOwnerWorkspaceGit({root}, payload(root, pin + args));
        };
        const auto bytes = [](const QJsonObject& reply) {
            return QByteArray::fromBase64(reply.value("stdout_base64").toString().toLatin1());
        };
        const auto exitCode = [](const QJsonObject& reply) {
            return reply.value("exit_code").toInt(-1);
        };
        QCOMPARE(runOwnerWorkspaceGit({root},
                                      payload(directory.path(), {"rev-parse", "--show-toplevel"}))
                     .value("error_code")
                     .toString(),
                 QString("invalid_worktree"));
        for (const auto& unsafe :
             QList<QStringList>{{"config", "--list"},
                                {"commit", "--amend", "-m", "change"},
                                {"restore", "--worktree", "--", ":(literal)-sample.bin"},
                                {"add", "--", ":(literal)../out"},
                                {"add", "--", ":(glob)*"},
                                {"diff", "--no-ext-diff", "--no-color", "--submodule=short",
                                 "--no-index", "--", "/dev/null", directory.filePath("out")}})
            QCOMPARE(call(unsafe).value("error_code").toString(), QString("invalid_git_arguments"));
        auto badPin = pin;
        badPin[1] = directory.filePath("out");
        QCOMPARE(
            runOwnerWorkspaceGit({root}, payload(root, badPin + QStringList{"commit", "-m", "x"}))
                .value("error_code")
                .toString(),
            QString("invalid_git_arguments"));

        const auto status =
            call({"status", "--porcelain=v2", "-z", "--branch", "--untracked-files=all"});
        QCOMPARE(exitCode(status), 0);
        QVERIFY(bytes(status).split('\0').contains("? -sample.bin"));
        QCOMPARE(exitCode(call({"add", "--", ":(literal).gitattributes"})), 0);
        const auto readIndex = [&root] {
            QFile index(root + "/.git/index");
            return index.open(QIODevice::ReadOnly) ? index.readAll() : QByteArray{};
        };
        const QByteArray indexBefore = readIndex();
        QVERIFY(!indexBefore.isEmpty());
        QVERIFY(writeFile(root + "/a-plain.txt", "unfiltered\n"));
        QVERIFY(writeFile(root + "/z-required.bin", "filtered\n"));
        const auto rejected =
            call({"add", "--", ":(literal)a-plain.txt", ":(literal)z-required.bin"});
        QVERIFY(exitCode(rejected) > 0);
        QVERIFY(QByteArray::fromBase64(rejected.value("stderr_base64").toString().toLatin1())
                    .contains("clean filter 'test' failed"));
        QCOMPARE(readIndex(), indexBefore);
        QVERIFY(!QFileInfo::exists(root + "/filter-ran"));
        QCOMPARE(git({"config", "filter.test.required", "false"}), 0);
        QCOMPARE(exitCode(call({"add", "--", ":(literal)-sample.bin"})), 0);
        QCOMPARE(bytes(call({"show", ":-sample.bin"})), QByteArray("a\0b", 3));
        QVERIFY(!QFileInfo::exists(root + "/filter-ran"));
        QCOMPARE(
            exitCode(call({"rm", "--cached", "--ignore-unmatch", "--", ":(literal)-sample.bin"})),
            0);
        QCOMPARE(exitCode(call({"add", "--", ":(literal)-sample.bin"})), 0);
        QCOMPARE(exitCode(call({"commit", "-m", "Record staged bytes"})), 0);
        QCOMPARE(exitCode(call({"worktree", "list", "--porcelain", "-z"})), 0);
        const auto linked = QFileInfo(directory.path()).canonicalFilePath() + "/linked";
        QCOMPARE(git({"worktree", "add", "-qb", "linked", linked}), 0);
        QCOMPARE(exitCode(runOwnerWorkspaceGit(
                     {root, linked},
                     payload(linked, {"rev-parse", "--show-toplevel", "--absolute-git-dir"}))),
                 0);
        QCOMPARE(runOwnerWorkspaceGit({root}, payload(linked, {"rev-parse", "--show-toplevel"}))
                     .value("error_code")
                     .toString(),
                 QString("invalid_worktree"));
        QVERIFY(protocol::features(protocol::currentMinor).contains(QStringLiteral("git/1")));

        LocalJournal journal(directory.filePath("journal.db"));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        QCOMPARE(host.handleCommand(
                         request("git.run", payload(root, pin + QStringList{"commit", "-m", "x"})),
                         "cloud-control-v2")
                     .value("error_code")
                     .toString(),
                 QString("forbidden"));
    }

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
                          QByteArray(OwnerWorkspaceFiles::maximumPartBytes + 1, 'x')));
        QCOMPARE(code("fs.read", {{"path", root + "/large.bin"}}), QString("too_large"));
    }

    void aLargeFileIsReadAndSavedInParts() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-fs-XXXXXX");
        const QString root = directory.filePath("repo");
        QVERIFY(QDir().mkpath(root));
        const OwnerWorkspaceFiles files({root});
        OwnerFileParts parts;
        const auto call = [&](const QString& type, const QJsonObject& payload,
                              const QString& client = QStringLiteral("admin")) {
            return parts.handle(files, type, payload, client);
        };
        const auto code = [](const QJsonObject& reply) {
            return reply.value("error_code").toString();
        };
        const auto encoded = [](const QByteArray& bytes) {
            return QString::fromLatin1(bytes.toBase64());
        };
        constexpr qsizetype part = OwnerWorkspaceFiles::maximumPartBytes;
        const QString file = root + "/large.txt";
        const QByteArray before = QByteArray(part, 'a') + QByteArray(part, 'b') + "end";
        QVERIFY(writeFile(file, before));

        QByteArray received;
        QString revision;
        for (bool last = false; !last;) {
            const auto reply =
                call("fs.read_part",
                     {{"path", file}, {"offset", received.size()}, {"revision", revision}});
            QVERIFY2(reply.value("ok").toBool(),
                     qPrintable(reply.value("error_message").toString()));
            const auto bytes =
                QByteArray::fromBase64(reply.value("content_base64").toString().toLatin1());
            QVERIFY(!bytes.isEmpty() && bytes.size() <= part);
            received += bytes;
            revision = reply.value("revision").toString();
            last = reply.value("eof").toBool();
        }
        QCOMPARE(received, before);
        QCOMPARE(files.handle("fs.stat", {{"path", file}}).value("sha256").toString(),
                 sha256(before));

        // A save replaces nothing before its commit, and an abandoned one leaves nothing.
        const QByteArray after = QByteArray(part, 'c') + "changed";
        const auto begin = [&](const QByteArray& bytes, const QString& expected) {
            return call("fs.write_begin", {{"path", file},
                                           {"size", bytes.size()},
                                           {"sha256", sha256(bytes)},
                                           {"expected_sha256", expected}})
                .value("upload_id")
                .toString();
        };
        const auto send = [&](const QString& id, const QByteArray& bytes, qsizetype offset) {
            return call("fs.write_part", {{"path", file},
                                          {"upload_id", id},
                                          {"offset", offset},
                                          {"content_base64", encoded(bytes.mid(offset, part))}});
        };
        const auto finish = [&](const QString& id, const QString& client = "admin") {
            return call("fs.write_commit", {{"path", file}, {"upload_id", id}}, client);
        };
        const QString interrupted = begin(after, sha256(before));
        QVERIFY(send(interrupted, after, 0).value("ok").toBool());
        QCOMPARE(contents(file), before);
        QCOMPARE(QDir(root).entryList(QDir::Files | QDir::Hidden), QStringList{"large.txt"});
        QCOMPARE(code(finish(interrupted, "another")), QString("upload_expired"));
        QCOMPARE(code(finish(interrupted)), QString("incomplete"));
        QCOMPARE(contents(file), before);
        QCOMPARE(parts.uploads(), 0);

        const QString reordered = begin(after, sha256(before));
        QCOMPARE(code(send(reordered, after, part)), QString("invalid_range"));
        QCOMPARE(parts.uploads(), 0);

        const QString whole = begin(after, sha256(before));
        QVERIFY(send(whole, after, 0).value("ok").toBool());
        QVERIFY(send(whole, after, part).value("ok").toBool());
        const auto saved = finish(whole);
        QVERIFY2(saved.value("ok").toBool(), qPrintable(saved.value("error_message").toString()));
        QCOMPARE(saved.value("sha256").toString(), sha256(after));
        QCOMPARE(contents(file), after);

        // The revision read earlier is gone, for the rest of a read and for a save.
        QCOMPARE(
            code(call("fs.read_part", {{"path", file}, {"offset", part}, {"revision", revision}})),
            QString("changed"));
        const QString stale = begin(before, sha256(before));
        for (qsizetype offset = 0; offset < before.size(); offset += part)
            QVERIFY(send(stale, before, offset).value("ok").toBool());
        QCOMPARE(code(finish(stale)), QString("conflict"));
        QCOMPARE(contents(file), after);

        // Totals, folders, other paths and the number of uploads are bounded.
        QFile huge(root + "/huge.bin");
        QVERIFY(huge.open(QIODevice::WriteOnly));
        QVERIFY(huge.resize(OwnerWorkspaceFiles::maximumFileBytes + 1));
        huge.close();
        QCOMPARE(code(call("fs.read_part", {{"path", huge.fileName()}})), QString("too_large"));
        QCOMPARE(code(call("fs.write_begin", {{"path", file},
                                              {"size", OwnerWorkspaceFiles::maximumFileBytes + 1},
                                              {"sha256", sha256({})}})),
                 QString("too_large"));
        QCOMPARE(code(call("fs.read_part", {{"path", root}})), QString("is_directory"));
        QCOMPARE(code(call("fs.read_part", {{"path", directory.filePath("other")}})),
                 QString("outside_workspace"));
        QString first;
        for (int index = 0; index < OwnerFileParts::maximumUploads; ++index) {
            const QString id = begin(after, {});
            QVERIFY(!id.isEmpty());
            if (first.isEmpty())
                first = id;
        }
        QVERIFY(begin(after, {}).isEmpty());
        QVERIFY(
            call("fs.write_abort", {{"path", file}, {"upload_id", first}}).value("ok").toBool());
        QVERIFY(!begin(after, {}).isEmpty());
    }

#if !defined(Q_OS_WIN)
    // #637: opening a pipe waits for its other end, which would stop the whole daemon.
    void aPipeOrSocketInPlaceOfAFileNeverBlocks() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-fs-XXXXXX");
        const QString root = QFileInfo(directory.path()).canonicalFilePath();
        const QString file = root + "/notes.txt";
        const QByteArray before = "before\n";
        const QByteArray after = "after\n";
        QVERIFY(writeFile(file, before));
        QCOMPARE(QProcess::execute("git", {"-C", root, "init", "-q"}), 0);
        // Through the daemon's own dispatcher, which answers one command after the other.
        QTemporaryDir state(QDir::tempPath() + "/kp-fs-XXXXXX");
        LocalJournal journal(state.filePath("journal.db"));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        const auto call = [&](const QString& type, const QJsonObject& payload) {
            return host.handleCommand(request(type, payload), "admin");
        };
        const auto registered = call("workspace.register", {{"path", root}});
        QVERIFY2(registered.value("ok").toBool(),
                 qPrintable(registered.value("error_message").toString()));
        const auto base64 = [](const QByteArray& bytes) {
            return QString::fromLatin1(bytes.toBase64());
        };
        const QString upload = call("fs.write_begin", {{"path", file},
                                                       {"size", after.size()},
                                                       {"sha256", sha256(after)},
                                                       {"expected_sha256", sha256(before)}})
                                   .value("upload_id")
                                   .toString();
        QVERIFY(!upload.isEmpty());
        QVERIFY(call("fs.write_part", {{"path", file},
                                       {"upload_id", upload},
                                       {"offset", 0},
                                       {"content_base64", base64(after)}})
                    .value("ok")
                    .toBool());

        QVERIFY(QFile::remove(file));
        QCOMPARE(::mkfifo(QFile::encodeName(file).constData(), 0600), 0);
        // A regression ends the run here, rather than leaving it waiting without end.
        ::alarm(20);
        const auto committed = call("fs.write_commit", {{"path", file}, {"upload_id", upload}});
        QCOMPARE(committed.value("error_code").toString(), QString("not_a_file"));
        for (const char* type : {"fs.read", "fs.read_part"})
            QVERIFY2(!call(type, {{"path", file}}).value("ok").toBool(), type);
        QVERIFY(call("fs.stat", {{"path", file}}).value("sha256").toString().isEmpty());
        const auto written = call("fs.write", {{"path", file},
                                               {"content_base64", base64(after)},
                                               {"expected_sha256", sha256(before)}});
        QCOMPARE(written.value("error_code").toString(), QString("not_a_file"));
        // A socket is refused the same way.
        const QString socketPath = root + "/s";
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        const QByteArray socketName = QFile::encodeName(socketPath);
        QVERIFY(size_t(socketName.size()) < sizeof(address.sun_path));
        std::copy(socketName.cbegin(), socketName.cend(), address.sun_path);
        const int listener = ::socket(AF_UNIX, SOCK_STREAM, 0);
        const auto closed = qScopeGuard([listener] { ::close(listener); });
        QCOMPARE(::bind(listener, reinterpret_cast<const sockaddr*>(&address), sizeof(address)), 0);
        for (const char* type : {"fs.read", "fs.read_part"})
            QVERIFY2(!call(type, {{"path", socketPath}}).value("ok").toBool(), type);
        QCOMPARE(call("fs.write", {{"path", socketPath}, {"content_base64", base64(after)}})
                     .value("error_code")
                     .toString(),
                 QString("not_a_file"));
        // Judged on the open file, so what takes a file's place after every check of the path
        // is refused too.
        for (const QString& special : {file, socketPath, QStringLiteral("/dev/zero")}) {
            QFile opened;
            QVERIFY2(!OwnerWorkspaceFiles::openRegular(special, &opened), qPrintable(special));
        }
        ::alarm(0);

        // It still answers, and the pipe was left as it was.
        const QString other = root + "/other.txt";
        QVERIFY(writeFile(other, before));
        QCOMPARE(call("fs.stat", {{"path", other}}).value("sha256").toString(), sha256(before));
        QVERIFY(QFileInfo::exists(file) && !QFileInfo(file).isFile());
        QCOMPARE(QDir(root).entryList(QDir::Files | QDir::Hidden), QStringList{"other.txt"});
    }
#endif

    void onlyTheLocalSocketReachesThem() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-fs-XXXXXX");
        LocalJournal journal(directory.filePath("journal.db"));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        const auto reply = host.handleCommand(
            request("fs.read", {{"path", directory.filePath("journal.db")}}), "cloud-control-v2");
        QCOMPARE(reply.value("error_code").toString(), QString("forbidden"));
        for (const auto* type : {"fs.read_part", "fs.write_begin", "fs.write_part",
                                 "fs.write_commit", "fs.write_abort"})
            QCOMPARE(host.handleCommand(request(type, {{"path", directory.filePath("journal.db")}}),
                                        "cloud-control-v2")
                         .value("error_code")
                         .toString(),
                     QString("forbidden"));
        // No checkout is registered, so nothing on the disk is reachable even locally.
        QCOMPARE(host.handleCommand(
                         request("fs.read", {{"path", directory.filePath("journal.db")}}), "admin")
                     .value("error_code")
                     .toString(),
                 QString("outside_workspace"));
        QVERIFY(protocol::features(protocol::currentMinor).contains(QStringLiteral("fs/1")));
        QVERIFY(protocol::features(protocol::currentMinor).contains(QStringLiteral("fs.parts/1")));
    }
};

QTEST_GUILESS_MAIN(OwnerWorkspaceFilesTest)
#include "OwnerWorkspaceFilesTest.moc"
