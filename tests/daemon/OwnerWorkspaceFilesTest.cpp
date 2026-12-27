#include "workspace/OwnerWorkspaceFiles.h"
#include "TestSymlink.h"
#include "core/PathLinks.h"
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
        // Resolved, as registration stores it: the temporary folder is behind a link on macOS.
        const QString root = QFileInfo(directory.path()).canonicalFilePath() + "/repo";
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
        const QString root = QFileInfo(directory.path()).canonicalFilePath() + "/repo";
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

    void onlyALateChangeWhoseClientSaysHowLongItListensIsRefused() {
        const auto late = [](const QString& type, const QJsonObject& payload, const int ageMs) {
            return OwnerWorkspaceFiles::tooLate(
                type, payload, std::chrono::steady_clock::now() - std::chrono::milliseconds(ageMs));
        };
        const QJsonObject listens{{"timeout_ms", 20'000}};
        for (const auto* type : {"fs.write", "fs.write_begin", "fs.write_part", "fs.write_commit",
                                 "fs.mkdir", "fs.rename", "fs.remove"}) {
            QVERIFY(!late(type, listens, 0));
            QVERIFY(!late(type, listens, 15'000));
            QVERIFY(late(type, listens, 19'000)); // A second is left for the answer.
            QVERIFY(late(type, {{"timeout_ms", 0}}, 0));
            // An app from before fs.sent_clock/1.
            QVERIFY(!late(type, {}, 3'600'000));
        }
        for (const auto* type : {"fs.list", "fs.stat", "fs.read", "fs.read_part", "fs.write_abort"})
            QVERIFY(!late(type, listens, 3'600'000));
    }

    void aLateStepDropsOnlyItsOwnUpload() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-fs-XXXXXX");
        const QString root = QFileInfo(directory.path()).canonicalFilePath() + "/repo";
        QVERIFY(QDir().mkpath(root));
        const OwnerWorkspaceFiles files({root});
        OwnerFileParts parts;
        const QString file = root + "/large.txt";
        const QByteArray bytes("content");
        const auto code = [](const QJsonObject& reply) {
            return reply.value("error_code").toString();
        };
        const QJsonObject start{{"path", file}, {"size", bytes.size()}, {"sha256", sha256(bytes)}};
        for (int index = 0; index < OwnerFileParts::maximumUploads; ++index)
            QCOMPARE(code(parts.handle(files, "fs.write_begin", start, "admin", true)),
                     QString("fs_expired"));
        QCOMPARE(parts.uploads(), 0);

        for (const QString type : {"fs.write_part", "fs.write_commit"}) {
            const QString id =
                parts.handle(files, "fs.write_begin", start, "admin").value("upload_id").toString();
            const QJsonObject step{{"path", file},
                                   {"upload_id", id},
                                   {"offset", 0},
                                   {"content_base64", QString::fromLatin1(bytes.toBase64())}};
            QCOMPARE(code(parts.handle(files, type, step, "another", true)),
                     QString("upload_expired"));
            QJsonObject elsewhere = step;
            elsewhere.insert("path", root + "/other.txt");
            QCOMPARE(code(parts.handle(files, type, elsewhere, "admin", true)),
                     QString("upload_expired"));
            QCOMPARE(parts.uploads(), 1);
            QCOMPARE(code(parts.handle(files, type, step, "admin", true)), QString("fs_expired"));
            QCOMPARE(parts.uploads(), 0);
        }
        QVERIFY(QDir(root).isEmpty());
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
        const auto registered = call("workspace.register", {{ "path", root }});
        QVERIFY2(registered.value("ok").toBool(),
                 qPrintable(registered.value("error_message").toString()));
        const auto base64 = [](const QByteArray& bytes) {
            return QString::fromLatin1(bytes.toBase64());
        };
        const QString upload = call("fs.write_begin", {{"path", file},
                                                       {"size", after.size()},
                                                       {"sha256", sha256(after)},
                                                       { "expected_sha256",
                                                         sha256(before) }})
                                   .value("upload_id")
                                   .toString();
        QVERIFY(!upload.isEmpty());
        QVERIFY(call("fs.write_part", {{"path", file},
                                       {"upload_id", upload},
                                       {"offset", 0},
                                       { "content_base64",
                                         base64(after) }})
                    .value("ok")
                    .toBool());

        QVERIFY(QFile::remove(file));
        QCOMPARE(::mkfifo(QFile::encodeName(file).constData(), 0600), 0);
        // A regression ends the run here, rather than leaving it waiting without end.
        ::alarm(20);
        const auto committed = call("fs.write_commit", {{"path", file}, { "upload_id", upload }});
        QCOMPARE(committed.value("error_code").toString(), QString("not_a_file"));
        for (const char* type : {"fs.read", "fs.read_part"})
            QVERIFY2(!call(type, {{ "path", file }}).value("ok").toBool(), type);
        QVERIFY(call("fs.stat", {{ "path", file }}).value("sha256").toString().isEmpty());
        const auto written = call("fs.write", {{"path", file},
                                               {"content_base64", base64(after)},
                                               { "expected_sha256",
                                                 sha256(before) }});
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
            QVERIFY2(!call(type, {{ "path", socketPath }}).value("ok").toBool(), type);
        QCOMPARE(call("fs.write", {{"path", socketPath},
                                   { "content_base64",
                                     base64(after) }})
                     .value("error_code")
                     .toString(),
                 QString("not_a_file"));
        // Judged on the open file, so what takes a file's place after every check of the path
        // is refused too.
        const OwnerWorkspaceFiles files({root});
        for (const QString& special : {file, socketPath}) {
            QFile opened;
            QVERIFY2(!files.openRegular(special, &opened), qPrintable(special));
        }
        ::alarm(0);

        // It still answers, and the pipe was left as it was.
        const QString other = root + "/other.txt";
        QVERIFY(writeFile(other, before));
        QCOMPARE(call("fs.stat", {{ "path", other }}).value("sha256").toString(), sha256(before));
        QVERIFY(QFileInfo::exists(file) && !QFileInfo(file).isFile());
        QCOMPARE(QDir(root).entryList(QDir::Files | QDir::Hidden), QStringList{"other.txt"});
    }
#endif

    // A junction on Windows, a symlink elsewhere: whatever it leads to is judged, not its name.
    void folderLinksThatLeadOutOfTheCheckoutAreRefused() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-fs-XXXXXX");
        const QString base = QFileInfo(directory.path()).canonicalFilePath();
        const QString root = base + "/repo";
        const QString outside = base + "/outside";
        QVERIFY(QDir().mkpath(root + "/sub"));
        QVERIFY(QDir().mkpath(outside + "/inner"));
        QVERIFY(QDir().mkpath(base + "/gone"));
        QVERIFY(writeFile(root + "/sub/file.txt", "inside"));
        QVERIFY(writeFile(outside + "/keep.txt", "private"));
        using faifocode::test::createFolderLink;
        QCOMPARE(createFolderLink(outside, root + "/out"), QString());
        QCOMPARE(createFolderLink(root + "/sub", root + "/in"), QString());
        QCOMPARE(createFolderLink(base + "/gone", root + "/broken"), QString());
        QVERIFY(QDir().rmdir(base + "/gone"));

        const OwnerWorkspaceFiles files({root});
        const auto code = [&files](const QString& type, const QJsonObject& payload) {
            const QJsonObject reply = files.handle(type, payload);
            return reply.value("ok").toBool() ? QString("ok")
                                              : reply.value("error_code").toString();
        };
        const QString refused("outside_workspace");
        const QString bytes("eA==");
        QCOMPARE(code("fs.list", {{"path", root + "/out"}}), refused);
        QCOMPARE(code("fs.stat", {{"path", root + "/out/keep.txt"}}), refused);
        QCOMPARE(code("fs.read", {{"path", root + "/out/keep.txt"}}), refused);
#ifdef Q_OS_WIN
        // Win32 drops the trailing dot, so this names the junction too.
        QCOMPARE(code("fs.read", {{"path", root + "/out./keep.txt"}}), refused);
#endif
        QCOMPARE(code("fs.write", {{"path", root + "/out/keep.txt"}, {"content_base64", bytes}}),
                 refused);
        QCOMPARE(code("fs.write", {{"path", root + "/out/new.txt"},
                                   {"content_base64", bytes},
                                   {"create_only", true}}),
                 refused);
        QCOMPARE(code("fs.mkdir", {{"path", root + "/out/new"}}), refused);
        QCOMPARE(code("fs.rename", {{"path", root + "/out/keep.txt"}, {"to", root + "/taken"}}),
                 refused);
        QCOMPARE(code("fs.rename", {{"path", root + "/sub/file.txt"}, {"to", root + "/out/moved"}}),
                 refused);
        QCOMPARE(code("fs.remove", {{"path", root + "/out/keep.txt"}}), refused);
        QCOMPARE(code("fs.remove", {{"path", root + "/out"}}), refused);
        QCOMPARE(code("fs.write", {{"path", root + "/broken/new.txt"}, {"content_base64", bytes}}),
                 refused);
        QCOMPARE(code("fs.mkdir", {{"path", root + "/broken/new"}}), refused);

        // Git walks into a junction, so it is given neither one nor anything beyond it.
        QCOMPARE(QProcess::execute("git", {"-C", root, "init", "-q"}), 0);
        QList<QStringList> gitCommands{{"diff", "--no-ext-diff", "--no-color", "--submodule=short",
                                        "--no-index", "--", "/dev/null", root + "/out/keep.txt"},
                                       {"add", "--", ":(literal)out/keep.txt"}};
#ifdef Q_OS_WIN
        // A symlink is added as a link; a junction would be added as the files behind it.
        gitCommands.append(QStringList{"add", "--", ":(literal)out"});
#endif
        const QStringList pin{"--git-dir", root + "/.git", "--work-tree", root};
        for (const auto& command : std::as_const(gitCommands)) {
            const QJsonObject reply = runOwnerWorkspaceGit(
                {root}, {{"path", root}, {"arguments", QJsonArray::fromStringList(pin + command)}});
            QCOMPARE(reply.value("error_code").toString(), QString("invalid_git_arguments"));
        }

        QCOMPARE(contents(outside + "/keep.txt"), QByteArray("private"));
        QCOMPARE(QDir(outside).entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name),
                 (QStringList{"inner", "keep.txt"}));
        QCOMPARE(contents(root + "/sub/file.txt"), QByteArray("inside"));

        // A link that stays inside the checkout is used as before.
        QCOMPARE(code("fs.read", {{"path", root + "/in/file.txt"}}), QString("ok"));
        QCOMPARE(code("fs.write", {{"path", root + "/in/more.txt"}, {"content_base64", bytes}}),
                 QString("ok"));
        QCOMPARE(contents(root + "/sub/more.txt"), QByteArray("x"));
        const QString removed = code("fs.remove", {{"path", root + "/in"}});
        if (removed == "ok")
            QVERIFY(!faifocode::path_links::isLink(root + "/in"));
        QCOMPARE(contents(root + "/sub/file.txt"), QByteArray("inside"));
        QVERIFY(faifocode::path_links::removeRecursively(root));
    }

    // Removing or renaming acts on the entry where its folder really is, even when the entry
    // itself leads back into the checkout.
    void anEntryOutsideTheCheckoutIsNotRemovedOrRenamed() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-fs-XXXXXX");
        const QString base = QFileInfo(directory.path()).canonicalFilePath();
        const QString root = base + "/repo";
        const QString outside = base + "/outside";
        QVERIFY(QDir().mkpath(root + "/sub"));
        QVERIFY(QDir().mkpath(outside));
        QCOMPARE(faifocode::test::createFolderLink(outside, root + "/out"), QString());
        QCOMPARE(faifocode::test::createFolderLink(root + "/sub", outside + "/back"), QString());

        const OwnerWorkspaceFiles files({root});
        const auto code = [&files](const QString& type, const QJsonObject& payload) {
            const QJsonObject reply = files.handle(type, payload);
            return reply.value("ok").toBool() ? QString("ok")
                                              : reply.value("error_code").toString();
        };
        const QString refused("outside_workspace");
        QCOMPARE(code("fs.rename", {{"path", root + "/out/back"}, {"to", root + "/taken"}}),
                 refused);
        QCOMPARE(code("fs.remove", {{"path", root + "/out/back"}}), refused);
        QVERIFY(faifocode::path_links::isLink(outside + "/back"));
        QVERIFY(!faifocode::path_links::isLink(root + "/taken"));

        // What lies beyond both links is in the checkout, and is used as before.
        QCOMPARE(
            code("fs.write", {{"path", root + "/out/back/new.txt"}, {"content_base64", "eA=="}}),
            QString("ok"));
        QCOMPARE(
            code("fs.rename", {{"path", root + "/out/back/new.txt"}, {"to", root + "/moved.txt"}}),
            QString("ok"));
        QCOMPARE(contents(root + "/moved.txt"), QByteArray("x"));
        QVERIFY(faifocode::path_links::removeRecursively(base + "/repo"));
        QVERIFY(faifocode::path_links::removeRecursively(outside));
    }

#ifdef Q_OS_WIN
    // Qt takes a shortcut for a symlink and would save over the file it names.
    void aShortcutOutOfTheCheckoutIsNotWrittenThrough() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-fs-XXXXXX");
        const QString base = QFileInfo(directory.path()).canonicalFilePath();
        QVERIFY(QDir().mkpath(base + "/repo"));
        QVERIFY(QDir().mkpath(base + "/outside"));
        QVERIFY(writeFile(base + "/outside/keep.txt", "private"));
        QVERIFY(QFile::link(base + "/outside/keep.txt", base + "/repo/note.lnk"));
        const OwnerWorkspaceFiles files({base + "/repo"});
        const QJsonObject reply = files.handle(
            "fs.write", {{"path", base + "/repo/note.lnk"}, {"content_base64", "eA=="}});
        QCOMPARE(reply.value("error_code").toString(), QString("unwritable"));
        // What a save in parts ends with.
        QCOMPARE(files.replace(base + "/repo/note.lnk", "x", {}).value("error_code").toString(),
                 QString("unwritable"));
        QCOMPARE(contents(base + "/outside/keep.txt"), QByteArray("private"));
    }

    // Git walks into a junction as into a folder, so a folder above one is neither staged nor
    // compared.
    void gitIsNotLedOutOfTheCheckoutByAJunctionBelowAFolder() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-fs-XXXXXX");
        const QString base = QFileInfo(directory.path()).canonicalFilePath();
        const QString root = base + "/repo";
        const QString outside = base + "/outside";
        QVERIFY(QDir().mkpath(root + "/src"));
        QVERIFY(QDir().mkpath(root + "/lib/tracked"));
        QVERIFY(QDir().mkpath(root + "/app/node_modules"));
        QVERIFY(QDir().mkpath(outside));
        QVERIFY(writeFile(root + "/src/own.txt", "own"));
        QVERIFY(writeFile(root + "/lib/tracked/fixture.txt", "inside"));
        QVERIFY(writeFile(root + "/app/main.txt", "main"));
        QVERIFY(writeFile(root + "/.gitignore", "node_modules/\n"));
        QVERIFY(writeFile(outside + "/fixture.txt", "private content"));
        QCOMPARE(QProcess::execute("git", {"-C", root, "init", "-q"}), 0);
        QCOMPARE(QProcess::execute("git", {"-C", root, "add", "lib"}), 0);
        QVERIFY(faifocode::path_links::removeRecursively(root + "/lib/tracked"));
        using faifocode::test::createFolderLink;
        QCOMPARE(createFolderLink(outside, root + "/lib/tracked"), QString());
        QCOMPARE(createFolderLink(outside, root + "/src/linked"), QString());
        QCOMPARE(createFolderLink(outside, root + "/app/node_modules/package"), QString());

        const QStringList pin{"--git-dir", root + "/.git", "--work-tree", root};
        const auto run = [&](const QStringList& command) {
            return runOwnerWorkspaceGit({root}, {{"path", root},
                                                 { "arguments",
                                                   QJsonArray::fromStringList(pin + command) }});
        };
        const QStringList diff{"diff", "--no-ext-diff", "--no-color", "--submodule=short",
                               "--find-renames"};
        const QList<QStringList> refused{
            {"add", "--", ":(literal)src"},
            {"add", "--", ":(literal)lib"},
            diff + QStringList{"--", ":(literal)lib"},
            diff + QStringList{"HEAD", "--", ":(literal)lib"},
        };
        for (const auto& command : refused)
            QCOMPARE(run(command).value("error_code").toString(), QString("outside_workspace"));
        QProcess index;
        index.start("git", {"-C", root, "ls-files"});
        QVERIFY(index.waitForFinished(10'000));
        QCOMPARE(index.readAllStandardOutput().trimmed(), QByteArray("lib/tracked/fixture.txt"));
        // A comparison reads no new file, so a new junction does not stop it.
        QVERIFY(run(diff + QStringList{"--", ":(literal)src"}).value("ok").toBool());

        // Junctions below folders Git ignores, as pnpm makes them, do not stand in the way.
        QVERIFY(run({"add", "--", ":(literal)app"}).value("changed").toBool());
        QVERIFY(run(diff + QStringList{"--cached", "--", ":(literal)lib"}).value("ok").toBool());
        QCOMPARE(contents(outside + "/fixture.txt"), QByteArray("private content"));
        QVERIFY(faifocode::path_links::removeRecursively(root));
    }

    // The files a folder would stage are listed to look for junctions. Their number must not
    // stop the staging: this listing is longer than any reply may be.
    void gitStagesAFolderOfManyNewFiles() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-fs-XXXXXX");
        const QString root = QFileInfo(directory.path()).canonicalFilePath() + "/repo";
        QVERIFY(QDir().mkpath(root + "/src"));
        const QString name(150, u'a');
        for (int index = 0; index < 3600; ++index)
            QVERIFY(writeFile(root + "/src/" + name + QString::number(index), "x"));
        QCOMPARE(QProcess::execute("git", {"-C", root, "init", "-q"}), 0);

        const QStringList command{"--git-dir", root + "/.git", "--work-tree",  root,
                                  "add",       "--",           ":(literal)src"};
        const auto reply = runOwnerWorkspaceGit({root}, {{"path", root},
                                                         { "arguments",
                                                           QJsonArray::fromStringList(command) }});
        QVERIFY2(reply.value("changed").toBool(), qPrintable(reply.value("error_code").toString()));
    }
#endif

    // Roots are registered resolved, so one that passes through a link was replaced since.
    void aCheckoutRegisteredThroughAFolderLink() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-fs-XXXXXX");
        const QString base = QFileInfo(directory.path()).canonicalFilePath();
        const QString real = base + "/real/repo";
        const QString alias = base + "/alias/repo";
        QVERIFY(QDir().mkpath(real));
        QVERIFY(QDir().mkpath(base + "/outside"));
        QVERIFY(writeFile(real + "/kept.txt", "kept"));
        QCOMPARE(faifocode::test::createFolderLink(base + "/real", base + "/alias"), QString());
#ifdef Q_OS_WIN
        // Qt does not resolve a junction above the checkout, so it is registered by this path.
        const QString registered = alias;
#else
        const QString registered = real;
        const OwnerWorkspaceFiles throughLink({alias});
        for (const auto& path : {alias, real}) {
            QCOMPARE(throughLink.handle("fs.read", {{"path", path + "/kept.txt"}})
                         .value("error_code")
                         .toString(),
                     QString("outside_workspace"));
            QCOMPARE(
                throughLink
                    .handle("fs.write", {{"path", path + "/kept.txt"}, {"content_base64", "eA=="}})
                    .value("error_code")
                    .toString(),
                QString("outside_workspace"));
        }
        QCOMPARE(contents(real + "/kept.txt"), QByteArray("kept"));
#endif
        const OwnerWorkspaceFiles files({registered});
        const auto ok = [&files](const QString& type, const QJsonObject& payload) {
            return files.handle(type, payload).value("ok").toBool();
        };
        // The path in a request may still pass through a link that leads into the checkout.
        QVERIFY(ok("fs.mkdir", {{"path", alias + "/notes"}}));
        QVERIFY(ok("fs.write", {{"path", alias + "/notes/a.txt"}, {"content_base64", "eA=="}}));
        QVERIFY(ok("fs.read", {{"path", alias + "/notes/a.txt"}}));
        QVERIFY(ok("fs.read", {{"path", real + "/notes/a.txt"}}));
        QVERIFY(
            ok("fs.rename", {{"path", alias + "/notes/a.txt"}, {"to", alias + "/notes/b.txt"}}));
        QVERIFY(ok("fs.list", {{"path", alias}}));
        QCOMPARE(contents(real + "/notes/b.txt"), QByteArray("x"));
        QCOMPARE(files.handle("fs.remove", {{"path", alias}}).value("error_code").toString(),
                 QString("forbidden"));
        QCOMPARE(
            files.handle("fs.list", {{"path", base + "/outside"}}).value("error_code").toString(),
            QString("outside_workspace"));
        QVERIFY(faifocode::path_links::removeRecursively(base + "/alias"));
    }

    // A junction on Windows, a symlink elsewhere.
    void aCheckoutReplacedByAFolderLinkIsRefused() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-fs-XXXXXX");
        const QString base = QFileInfo(directory.path()).canonicalFilePath();
        const QString root = base + "/repo";
        const QString outside = base + "/outside";
        QVERIFY(QDir().mkpath(root));
        QVERIFY(QDir().mkpath(outside));
        QVERIFY(writeFile(root + "/keep.txt", "inside"));
        QVERIFY(writeFile(outside + "/keep.txt", "private"));
        QVERIFY(OwnerWorkspaceFiles({root})
                    .handle("fs.read", {{"path", root + "/keep.txt"}})
                    .value("ok")
                    .toBool());

        QVERIFY(QDir().rename(root, base + "/replaced"));
        QCOMPARE(faifocode::test::createFolderLink(outside, root), QString());
        const OwnerWorkspaceFiles files({root});
        const QList<std::pair<QString, QJsonObject>> requests{
            {"fs.list", {{"path", root}}},
            {"fs.stat", {{"path", root + "/keep.txt"}}},
            {"fs.read", {{"path", root + "/keep.txt"}}},
            {"fs.read", {{"path", outside + "/keep.txt"}}},
            {"fs.write", {{"path", root + "/keep.txt"}, {"content_base64", "eA=="}}},
            {"fs.write", {{"path", root + "/new.txt"}, {"content_base64", "eA=="}}},
            {"fs.mkdir", {{"path", root + "/made"}}},
            {"fs.rename", {{"path", root + "/keep.txt"}, {"to", root + "/moved.txt"}}},
            {"fs.remove", {{"path", root + "/keep.txt"}}}};
        for (const auto& [type, payload] : requests)
            QCOMPARE(files.handle(type, payload).value("error_code").toString(),
                     QString("outside_workspace"));
        QJsonObject failure;
        QVERIFY(files.directory(root, &failure).isEmpty()); // Where a terminal would start.
        QCOMPARE(failure.value("error_code").toString(), QString("outside_workspace"));
        QCOMPARE(contents(outside + "/keep.txt"), QByteArray("private"));
        QCOMPARE(QDir(outside).entryList(QDir::AllEntries | QDir::NoDotAndDotDot),
                 QStringList{"keep.txt"});
        QVERIFY(faifocode::path_links::removeRecursively(root));
    }

    // On the disk this looks like a checkout somebody replaced, so it has to be added again.
    void aCheckoutThatMovedWorksOnceItIsAddedAgain() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-fs-XXXXXX");
        const QString base = QFileInfo(directory.path()).canonicalFilePath();
        const QString before = base + "/before";
        const QString after = base + "/after";
        QVERIFY(QDir().mkpath(before));
        QCOMPARE(QProcess::execute("git", {"-C", before, "init", "-q"}), 0);
        QVERIFY(writeFile(before + "/note.txt", "text"));
        LocalJournal journal(directory.filePath("journal.db"));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        const auto call = [&host](const QString& type, const QString& path) {
            return host.handleCommand(request(type, {{"path", path}}), "admin");
        };
        QVERIFY(call("workspace.register", before).value("ok").toBool());
        QVERIFY(call("fs.read", before + "/note.txt").value("ok").toBool());

        QVERIFY(QDir().rename(before, after));
        QCOMPARE(faifocode::test::createFolderLink(after, before), QString());
        for (const auto& path : {before, after}) {
            const auto reply = call("fs.read", path + "/note.txt");
            QCOMPARE(reply.value("error_code").toString(), QString("outside_workspace"));
            // The window shows this text as it is.
            QCOMPARE(reply.value("error_message").toString(),
                     QString("The path is not in a repository added on this machine."));
        }

        QVERIFY(call("workspace.register", after).value("ok").toBool());
        // The old path leads into the checkout that is registered now.
        for (const auto& path : {after, before})
            QVERIFY(call("fs.read", path + "/note.txt").value("ok").toBool());
        QVERIFY(faifocode::path_links::removeRecursively(before));
    }

    // Writing follows a symlink, so one whose target does not exist yet must not be a way out.
    void aDanglingSymlinkIsNotWrittenThrough() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-fs-XXXXXX");
        const QString base = QFileInfo(directory.path()).canonicalFilePath();
        QVERIFY(QDir().mkpath(base + "/repo"));
        QVERIFY(QDir().mkpath(base + "/outside"));
        const QString error =
            faifocode::test::createSymlink(base + "/outside/new.txt", base + "/repo/dangling");
        if (!error.isEmpty())
            QSKIP(qPrintable("This account cannot create symbolic links: " + error));
        const OwnerWorkspaceFiles files({base + "/repo"});
        QCOMPARE(
            files
                .handle("fs.write", {{"path", base + "/repo/dangling"}, {"content_base64", "eA=="}})
                .value("error_code")
                .toString(),
            QString("outside_workspace"));
        QVERIFY(!QFileInfo::exists(base + "/outside/new.txt"));
    }

    // A link can change at any moment, also between the look at a path and opening it.
    void aFolderSwappedForALinkBeforeOpeningIsNotFollowed() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-fs-XXXXXX");
        const QString base = QFileInfo(directory.path()).canonicalFilePath();
        const QString root = base + "/repo";
        QVERIFY(QDir().mkpath(root + "/nested/sub"));
        QVERIFY(QDir().mkpath(base + "/outside"));
        QVERIFY(writeFile(root + "/nested/sub/file.txt", "inside"));
        QVERIFY(writeFile(base + "/outside/file.txt", "private"));
        using faifocode::test::createFolderLink;
        QCOMPARE(createFolderLink(root + "/nested/sub", root + "/link"), QString());

        // A worktree inside another checkout is a root of its own.
        const OwnerWorkspaceFiles files({root + "/nested/sub", root});
        const QString target = files.resolvedInside(root + "/link/file.txt");
        QCOMPARE(target, root + "/nested/sub/file.txt");
        {
            QFile opened;
            QVERIFY(files.openRegular(target, &opened));
            QCOMPARE(opened.readAll(), QByteArray("inside"));
        }
        for (const char* type : {"fs.read", "fs.stat"})
            QCOMPARE(
                files.handle(type, {{"path", root + "/link/file.txt"}}).value("sha256").toString(),
                sha256("inside"));

        QVERIFY(QDir().rename(root + "/nested/sub", root + "/nested/moved"));
        QCOMPARE(createFolderLink(base + "/outside", root + "/nested/sub"), QString());
        QFile opened;
        QVERIFY(!files.openRegular(target, &opened));
        QVERIFY(faifocode::path_links::removeRecursively(root));
        QCOMPARE(contents(base + "/outside/file.txt"), QByteArray("private"));
    }

    void aLinkChangedBetweenPartsMixesNoFiles() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-fs-XXXXXX");
        const QString base = QFileInfo(directory.path()).canonicalFilePath();
        const QString root = base + "/repo";
        constexpr qsizetype part = OwnerWorkspaceFiles::maximumPartBytes;
        const QDateTime sameTime = QDateTime::currentDateTime().addDays(-1);
        const QList<QPair<QString, QByteArray>> folders{{root + "/one", QByteArray(part + 9, 'a')},
                                                        {root + "/two", QByteArray(part + 9, 'b')},
                                                        {base + "/outside", "private"}};
        // The two inside have the same size and modification time.
        for (const auto& [folder, bytes] : folders) {
            QVERIFY(QDir().mkpath(folder));
            QVERIFY(writeFile(folder + "/file.txt", bytes));
            QFile file(folder + "/file.txt");
            QVERIFY(file.open(QIODevice::ReadWrite));
            QVERIFY(file.setFileTime(sameTime, QFileDevice::FileModificationTime));
        }
        const QString path = root + "/link/file.txt";
        const auto lead = [&](const QString& folder) {
            return faifocode::path_links::removeRecursively(root + "/link") &&
                   faifocode::test::createFolderLink(folder, root + "/link").isEmpty();
        };
        const OwnerWorkspaceFiles files({root});
        OwnerFileParts parts;
        const auto call = [&](const QString& type, QJsonObject payload) {
            payload.insert("path", path);
            return parts.handle(files, type, payload, "admin");
        };
        const auto code = [](const QJsonObject& reply) {
            return reply.value("ok").toBool() ? QString("ok")
                                              : reply.value("error_code").toString();
        };
        QVERIFY(lead(root + "/one"));
        const auto first = call("fs.read_part", {{"offset", 0}});
        QCOMPARE(code(first), QString("ok"));
        const QJsonObject rest{{"offset", part}, {"revision", first.value("revision")}};
        QCOMPARE(code(call("fs.read_part", rest)), QString("ok"));
        QVERIFY(lead(root + "/two"));
        QCOMPARE(code(call("fs.read_part", rest)), QString("changed"));
        QVERIFY(lead(base + "/outside"));
        QCOMPARE(code(call("fs.read_part", rest)), QString("outside_workspace"));

        // A save goes to the file it began with or nowhere.
        const QByteArray saved = "saved";
        const auto upload = [&] {
            const auto begun =
                call("fs.write_begin", {{"size", saved.size()}, {"sha256", sha256(saved)}});
            const QJsonObject id{{"upload_id", begun.value("upload_id")}};
            QJsonObject sent = id;
            sent.insert("offset", 0);
            sent.insert("content_base64", QString::fromLatin1(saved.toBase64()));
            return code(call("fs.write_part", sent)) == "ok" ? id : QJsonObject{};
        };
        for (const auto& [folder, expected] :
             {std::pair{root + "/two", QString("conflict")},
              std::pair{base + "/outside", QString("outside_workspace")},
              std::pair{root + "/one", QString("ok")}}) {
            QVERIFY(lead(root + "/one"));
            const QJsonObject id = upload();
            QVERIFY(!id.isEmpty());
            QVERIFY(lead(folder));
            QCOMPARE(code(call("fs.write_commit", id)), expected);
        }
        QCOMPARE(contents(root + "/one/file.txt"), saved);
        QCOMPARE(contents(root + "/two/file.txt"), folders.at(1).second);
        QCOMPARE(contents(base + "/outside/file.txt"), QByteArray("private"));
        QVERIFY(faifocode::path_links::removeRecursively(root));
    }

    // As aDanglingSymlinkIsNotWrittenThrough, for a file saved in parts.
    void aDanglingSymlinkIsNotSavedThroughInParts() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-fs-XXXXXX");
        const QString base = QFileInfo(directory.path()).canonicalFilePath();
        const QString path = base + "/repo/notes.txt";
        const QString outside = base + "/outside/new.txt";
        QVERIFY(QDir().mkpath(base + "/repo"));
        QVERIFY(QDir().mkpath(base + "/outside"));
        const OwnerWorkspaceFiles files({base + "/repo"});
        OwnerFileParts parts;
        const auto call = [&](const QString& type, QJsonObject payload) {
            payload.insert("path", path);
            return parts.handle(files, type, payload, "admin");
        };
        const QJsonObject begin{{"size", 1}, {"sha256", sha256("x")}};
        const QString id = call("fs.write_begin", begin).value("upload_id").toString();
        QVERIFY(
            call("fs.write_part", {{"upload_id", id}, {"offset", 0}, {"content_base64", "eA=="}})
                .value("ok")
                .toBool());
        const QString error = faifocode::test::createSymlink(outside, path);
        if (!error.isEmpty())
            QSKIP(qPrintable("This account cannot create symbolic links: " + error));
        for (const auto& reply :
             {call("fs.write_commit", {{"upload_id", id}}), call("fs.write_begin", begin)})
            QCOMPARE(reply.value("error_code").toString(), QString("outside_workspace"));
        // The last step refuses it on its own too, should the link appear after every check.
        QCOMPARE(files.replace(path, "x", {}).value("error_code").toString(),
                 QString("outside_workspace"));
        QVERIFY(!QFileInfo::exists(outside));
    }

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
        QVERIFY(
            protocol::features(protocol::currentMinor).contains(QStringLiteral("fs.sent_clock/1")));
    }
};

QTEST_GUILESS_MAIN(OwnerWorkspaceFilesTest)
#include "OwnerWorkspaceFilesTest.moc"
