#include "DaemonClient.h"
#include "DaemonPaths.h"
#include "FakeCodex.h"
#include "LocalOwnerRequest.h"
#include "SidebarRepository.h"
#include "TestPaths.h"
#include "protocol/DaemonProtocol.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "service/DaemonService.h"
#include "storage/BackgroundTaskLedger.h"
#include "storage/LocalJournal.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMap>
#include <QProcess>
#include <QScopeGuard>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUuid>
#if defined(Q_OS_WIN)
#include <qt_windows.h>
#endif
#include <QtTest>

#include <memory>

#ifdef Q_OS_UNIX
#include <sys/stat.h>
#endif

using namespace faifocode::daemon;
namespace {
QJsonObject command(const QString& type, const QString& path = {}) {
    return {{"protocol_version", protocol::currentVersion},
            {"message_id", QUuid::createUuid().toString()},
            {"message_type", type},
            {"sent_at", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
            {"payload", QJsonObject{{"path", path}}}};
}
bool initializeGit(const QString& path) {
    return QProcess::execute("git", {"-C", path, "init", "-q"}) == 0;
}

bool git(const QString& path, const QStringList& args) {
    return QProcess::execute("git", QStringList{"-C", path, "-c", "user.name=Fixture", "-c",
                                                "user.email=fixture@example.invalid", "-c",
                                                "commit.gpgsign=false"} +
                                        args) == 0;
}

QJsonObject removal(const QString& path, const QJsonObject& preview) {
    auto request = command("workspace.repository.remove");
    request.insert("payload", QJsonObject{{"path", path}, {"plan", preview.value("plan")}});
    return request;
}

QJsonObject repositoryCommand(SessionHost& host, const QJsonObject& request,
                              const QString& client = "admin") {
    const auto result = std::make_shared<QJsonObject>();
    host.handleCommandDeferred(request, client, [result](const auto& reply) { *result = reply; });
    if (result->isEmpty())
        QTest::qWaitFor([&] { return !result->isEmpty(); }, 15000);
    return *result;
}

void credentialCases() {
    QTest::addColumn<QString>("kind");
    QTest::addColumn<bool>("valid");
    for (const auto& kind : {"generated", "legacy32", "limit", "padded-limit"})
        QTest::newRow(kind) << QString(kind) << true;
    for (const auto& kind : {"oversized", "oversized-trimmed", "short", "empty", "directory"})
        QTest::newRow(kind) << QString(kind) << false;
#ifdef Q_OS_UNIX
    for (const auto& kind : {"group-readable", "symlink", "dangling-symlink", "fifo"})
        QTest::newRow(kind) << QString(kind) << false;
#endif
}
QByteArray credentialBytes(const QString& kind) {
    if (kind == "legacy32")
        return QByteArray(32, 't');
    if (kind == "limit")
        return QByteArray(4096, 't');
    if (kind == "padded-limit")
        return QByteArray(4051, ' ') + QByteArray(43, 't') + "\r\n";
    if (kind == "oversized")
        return QByteArray(4097, 't');
    if (kind == "oversized-trimmed")
        return QByteArray(4052, ' ') + QByteArray(43, 't') + "\r\n";
    if (kind == "short")
        return QByteArray(31, 't');
    if (kind == "empty")
        return QByteArray(4096, ' ');
    return QByteArray(43, 't');
}
bool writeCredential(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) &&
           file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) &&
           file.write(bytes) == bytes.size();
}
bool prepareCredential(const QString& path, const QString& kind) {
#ifdef Q_OS_UNIX
    if (kind == "fifo")
        return ::mkfifo(QFile::encodeName(path).constData(), 0600) == 0;
#endif
    if (kind == "directory")
        return QDir().mkdir(path);
    if (kind == "symlink" || kind == "dangling-symlink") {
        const auto target = path + ".target";
        if (kind == "symlink" && !writeCredential(target, credentialBytes(kind)))
            return false;
        return QFile::link(target, path);
    }
    if (!writeCredential(path, credentialBytes(kind)))
        return false;
    return kind != "group-readable" ||
           QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                           QFileDevice::ReadGroup);
}
// The daemon writes local.token before it opens its endpoint, so only a connection shows that
// faifoctl can be answered.
bool acceptsConnections(const QString& endpoint) {
    QLocalSocket socket;
    socket.connectToServer(endpoint);
    return socket.waitForConnected(100);
}
// One faifoctl run. context names the command, how it ended and its stderr; every check on the
// run prints it.
struct CtlRun {
    bool finished = false;
    int exitCode = -1;
    QByteArray output;
    QByteArray errors;
    QByteArray context;
};
CtlRun runCtl(const QProcessEnvironment& environment, const QStringList& arguments, int timeoutMs) {
    QProcess cli;
    cli.setProcessEnvironment(environment);
    cli.start(FAIFOCODE_TEST_CTL, arguments);
    CtlRun run;
    run.finished = cli.waitForFinished(timeoutMs);
    QByteArray ending;
    if (run.finished) {
        run.exitCode = cli.exitCode();
        ending = "exit " + QByteArray::number(run.exitCode);
    } else {
        ending = "not finished in " + QByteArray::number(timeoutMs) +
                 " ms: " + cli.errorString().toUtf8();
        cli.kill();
        cli.waitForFinished();
    }
    run.output = cli.readAllStandardOutput();
    run.errors = cli.readAllStandardError();
    run.context = "faifoctl " + arguments.join(' ').toUtf8() + ": " + ending + ", " +
                  QByteArray::number(run.output.size()) + " bytes of stdout, stderr: " + run.errors;
    return run;
}
} // namespace
class HeadlessDaemonTest final : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }
    void serviceCredentialAdmission_data() { credentialCases(); }
    void serviceCredentialAdmission() {
        QFETCH(QString, kind);
        QFETCH(bool, valid);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath("local.token");
        QVERIFY(prepareCredential(path, kind));
        const QFileInfo before(path);
        const bool wasLink = before.isSymLink(), wasDirectory = before.isDir();
        const qint64 sizeBefore = before.size();
        const auto targetBefore = wasLink ? before.symLinkTarget() : QString{};
        const auto permissionsBefore = before.permissions();
        const DaemonConfiguration config{directory.filePath("journal.sqlite3"),
                                         path,
                                         directory.filePath("daemon.sock"),
                                         "/nonexistent/codex",
                                         "/nonexistent/claude",
                                         "/nonexistent/cursor"};
        {
            DaemonService service(config);
            QCOMPARE(service.start(), valid);
            if (!valid) {
                QVERIFY(!service.errorString().isEmpty());
                QVERIFY(!QFileInfo::exists(config.statePath));
                const QFileInfo after(path);
                QCOMPARE(after.isSymLink(), wasLink);
                QCOMPARE(after.isDir(), wasDirectory);
                QCOMPARE(after.size(), sizeBefore);
                QCOMPARE(after.permissions(), permissionsBefore);
                if (wasLink)
                    QCOMPARE(after.symLinkTarget(), targetBefore);
            }
        }
        if (!valid) {
            if (kind == "directory")
                QVERIFY(QDir().rmdir(path));
            else
                QVERIFY(QFile::remove(path));
            QVERIFY(writeCredential(path, QByteArray(43, 'r')));
            DaemonService repaired(config);
            QVERIFY2(repaired.start(), qPrintable(repaired.errorString()));
        }
    }

    void clientCredentialAdmission_data() { credentialCases(); }
    void clientCredentialAdmission() {
        QFETCH(QString, kind);
        QFETCH(bool, valid);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath("local.token");
        QVERIFY(prepareCredential(path, kind));
        const auto endpoint = directory.filePath("fake.sock");
        QMap<QByteArray, QByteArray> saved;
        for (const auto& key : {"FAIFOCODE_DAEMON_TOKEN_FILE", "FAIFOCODE_DAEMON_SOCKET",
                                "FAIFOCODE_DISABLE_DAEMON_AUTOSTART"})
            saved.insert(key, qgetenv(key));
        const auto restore = qScopeGuard([&] {
            for (auto it = saved.cbegin(); it != saved.cend(); ++it)
                it.value().isNull() ? qunsetenv(it.key().constData())
                                    : qputenv(it.key().constData(), it.value());
        });
        qputenv("FAIFOCODE_DAEMON_TOKEN_FILE", path.toUtf8());
        qputenv("FAIFOCODE_DAEMON_SOCKET", endpoint.toUtf8());
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
        QList<QJsonObject> received;
        int closed = 0;
        QLocalServer server;
        QVERIFY(server.listen(endpoint));
        connect(&server, &QLocalServer::newConnection, &server, [&] {
            while (auto* socket = server.nextPendingConnection()) {
                const auto buffer = std::make_shared<QByteArray>();
                connect(socket, &QLocalSocket::disconnected, &server, [&, socket] {
                    ++closed;
                    socket->deleteLater();
                });
                connect(socket, &QLocalSocket::readyRead, &server, [&, socket, buffer] {
                    buffer->append(socket->readAll());
                    if (buffer->size() < 4)
                        return;
                    quint32 size = 0;
                    for (int i = 0; i < 4; ++i)
                        size = (size << 8U) | static_cast<uchar>(buffer->at(i));
                    if (buffer->size() < 4 + qsizetype(size))
                        return;
                    received.append(QJsonDocument::fromJson(buffer->mid(4, size)).object());
                    buffer->remove(0, 4 + size);
                });
            }
        });
        faifocode::remote::DaemonClient client;
        client.call("session.list", {}, {}, -1, [](const QJsonObject&, const QString&) {});
        QTRY_VERIFY_WITH_TIMEOUT(closed > 0 || !received.isEmpty(), 3000);
        if (!valid) {
            QVERIFY(received.isEmpty());
            QVERIFY(closed > 0);
            if (kind == "directory")
                QVERIFY(QDir().rmdir(path));
            else
                QVERIFY(QFile::remove(path));
            QVERIFY(writeCredential(path, QByteArray(43, 'r')));
            QTRY_VERIFY_WITH_TIMEOUT(!received.isEmpty(), 3000);
        }
        const auto hello = received.first();
        QCOMPARE(hello.value("message_type").toString(), QString("daemon.hello"));
        const auto expected = valid ? credentialBytes(kind).trimmed() : QByteArray(43, 'r');
        // Do not put credential bytes into assertion diagnostics, even in fixtures.
        QVERIFY(hello.value("payload").toObject().value("token").toString().toUtf8() == expected);
    }

    void workspaceCatalogExistsBeforeAnyConversationAndSurvivesRestart() {
        QTemporaryDir directory;
        QVERIFY(initializeGit(directory.path()));
        const auto path = QFileInfo(directory.path()).canonicalFilePath();
        const auto database = directory.filePath("journal.db");
        {
            LocalJournal journal(database);
            CodexAdapter adapter("/nonexistent/faifocode-test-codex");
            SessionHost host(&journal, &adapter);
            QVERIFY(journal.sessions().isEmpty());
            QVERIFY(host.handleCommand(command("workspace.register", path), "admin")
                        .value("ok")
                        .toBool());
            QVERIFY(host.handleCommand(command("workspace.register", path), "admin")
                        .value("ok")
                        .toBool());
            QCOMPARE(journal.worktreePaths(), QStringList{path});
        }
        LocalJournal journal(database);
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        const auto entries =
            host.handleCommand(command("workspace.list"), "admin").value("workspaces").toArray();
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries.first().toObject().value("path").toString(), path);
        QVERIFY(host.handleCommand(command("workspace.unregister", path), "admin")
                    .value("ok")
                    .toBool());
        QVERIFY(journal.worktreePaths().isEmpty());
    }
    void workspaceListNamesTheRepositoryOfALinkedWorktree() {
        // ADR 0119 "Repository grain": a linked worktree names its main checkout, read from its
        // `.git` file and the gitdir's `commondir`, so Desktop groups both under one repository.
        QTemporaryDir directory;
        QVERIFY(QDir(directory.path()).mkpath("app/.git/worktrees/fix"));
        QVERIFY(QDir(directory.path()).mkpath("app-fix"));
        QVERIFY(QDir(directory.path()).mkpath("broken"));
        const auto write = [&](const QString& relative, const QByteArray& content) {
            QFile file(directory.filePath(relative));
            return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
        };
        const auto main = QFileInfo(directory.filePath("app")).canonicalFilePath();
        QVERIFY(write("app-fix/.git", "gitdir: " + main.toUtf8() + "/.git/worktrees/fix\n"));
        QVERIFY(write("app/.git/worktrees/fix/commondir", "../..\n"));
        QVERIFY(write("broken/.git", "not a gitdir line\n"));
        const auto linked = QFileInfo(directory.filePath("app-fix")).canonicalFilePath();
        const auto broken = QFileInfo(directory.filePath("broken")).canonicalFilePath();
        LocalJournal journal(directory.filePath("journal.db"));
        QVERIFY(journal.rememberWorktree(main));
        QVERIFY(journal.rememberWorktree(linked));
        QVERIFY(journal.rememberWorktree(broken));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        QHash<QString, QString> repositoryOf;
        for (const auto& value :
             host.handleCommand(command("workspace.list"), "admin").value("workspaces").toArray())
            repositoryOf.insert(value.toObject().value("path").toString(),
                                value.toObject().value("repository_path").toString());
        QCOMPARE(repositoryOf.value(main), main);
        QCOMPARE(repositoryOf.value(linked), main);
        QCOMPARE(repositoryOf.value(broken), broken);

#if !defined(Q_OS_WIN)
        // A main checkout remembered through a symlink names its canonical repository too.
        // (Skipped on Windows: QFile::link makes a .lnk shortcut, not a symbolic link.)
        QVERIFY(QFile::link(main, directory.filePath("app-link")));
        const auto linkPath = QDir(directory.path()).filePath("app-link");
        QVERIFY(journal.rememberWorktree(linkPath));
        for (const auto& value :
             host.handleCommand(command("workspace.list"), "admin").value("workspaces").toArray())
            if (value.toObject().value("path").toString() == linkPath)
                QCOMPARE(value.toObject().value("repository_path").toString(), main);
#endif
    }
    void workspaceEnrollmentRequiresALocalAdministratorAndARealCheckout() {
        QTemporaryDir directory;
        LocalJournal journal(directory.filePath("journal.db"));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        QVERIFY(!host.handleCommand(command("workspace.register", directory.path()), "admin")
                     .value("ok")
                     .toBool());
        QVERIFY(initializeGit(directory.path()));
        QVERIFY(
            !host.handleCommand(command("workspace.register", "."), "admin").value("ok").toBool());
        QVERIFY(
            !host.handleCommand(command("workspace.register", directory.path()), "cloud-control-v2")
                 .value("ok")
                 .toBool());
        QVERIFY(journal.worktreePaths().isEmpty());
        StoredSession session;
        session.id = "retained-session";
        session.worktreePath = QFileInfo(directory.path()).canonicalFilePath();
        session.adapter = "codex";
        session.state = "ready";
        QVERIFY(journal.upsertSession(session));
        const auto refused =
            host.handleCommand(command("workspace.unregister", directory.path()), "admin");
        QCOMPARE(refused.value("error_code").toString(), "workspace_in_use");
    }

    // A machine window removes a repository from the machine's list only (ADR 0144).
    void repositoryRemovalCanKeepEveryWorktree() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto main = directory.filePath("repo");
        const auto remote = directory.filePath("remote.git");
        const auto clean = directory.filePath("clean");
        QVERIFY(QDir().mkpath(main));
        QVERIFY(git(main, {"init", "-q", "-b", "main"}));
        QVERIFY(git(main, {"commit", "--allow-empty", "-qm", "Initial"}));
        QVERIFY(git(main, {"init", "-q", "--bare", remote}));
        QVERIFY(git(main, {"remote", "add", "origin", remote}));
        QVERIFY(git(main, {"push", "-q", "origin", "main"}));
        QVERIFY(git(main, {"worktree", "add", "-q", "-b", "clean", clean}));
        const auto repository = QFileInfo(main).canonicalFilePath();
        const auto linked = QFileInfo(clean).canonicalFilePath();
        LocalJournal journal(directory.filePath("journal.db"));
        QVERIFY(journal.rememberWorktree(repository));
        QVERIFY(journal.rememberWorktree(linked));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);

        auto previewRequest = command("workspace.repository.preview", repository);
        const auto deleting = repositoryCommand(host, previewRequest);
        QCOMPARE(deleting.value("remove_worktrees").toArray(), QJsonArray{linked});
        previewRequest.insert("payload",
                              QJsonObject{{"path", repository}, {"keep_worktrees", true}});
        const auto preview = repositoryCommand(host, previewRequest);
        QVERIFY2(preview.value("ok").toBool(),
                 qPrintable(preview.value("error_message").toString()));
        QVERIFY(preview.value("remove_worktrees").toArray().isEmpty());

        // The plan shown and the plan applied must agree on what happens to the worktrees.
        QCOMPARE(repositoryCommand(host, removal(repository, preview)).value("error_code"),
                 QJsonValue("repository_plan_changed"));
        QVERIFY(QFileInfo(clean).isDir());
        auto apply = removal(repository, preview);
        auto payload = apply.value("payload").toObject();
        payload.insert("keep_worktrees", true);
        apply.insert("payload", payload);
        const auto result = repositoryCommand(host, apply);
        QVERIFY2(result.value("ok").toBool(), qPrintable(result.value("error_message").toString()));
        QVERIFY(result.value("removed_worktrees").toArray().isEmpty());
        QVERIFY(QFileInfo(clean + "/.git").isFile());
        QVERIFY(git(clean, {"status", "--short"}));
        QVERIFY(QFileInfo(main + "/.git").isDir());

        const auto removed = [&] {
            return repositoryCommand(host, command("workspace.list"))
                .value("removed_repositories")
                .toArray()
                .contains(repository);
        };
        QVERIFY(removed());
        QVERIFY(repositoryCommand(host, command("workspace.register", repository))
                    .value("ok")
                    .toBool());
        QVERIFY(!removed());
    }

    void repositoryRemovalKeepsUserFilesAndPersistsAcrossRestart() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto main = directory.filePath("repo");
        const auto clean = directory.filePath("clean checkout");
        const auto dirty = directory.filePath("dirty");
        const auto local = directory.filePath("unpushed");
        const auto ignored = directory.filePath("ignored");
        const auto remote = directory.filePath("remote.git");
        const auto database = directory.filePath("journal.db");
        QVERIFY(QDir().mkpath(main));
        QVERIFY(git(main, {"init", "-q", "-b", "main"}));
        QFile ignore(main + "/.gitignore");
        QVERIFY(ignore.open(QIODevice::WriteOnly));
        QVERIFY(ignore.write("local.dat\n") > 0);
        ignore.close();
        QVERIFY(git(main, {"add", ".gitignore"}));
        QVERIFY(git(main, {"commit", "-qm", "Initial"}));
        QVERIFY(git(main, {"init", "--bare", remote}));
        QVERIFY(git(main, {"remote", "add", "origin", remote}));
        QVERIFY(git(main, {"push", "origin", "main"}));
        QVERIFY(git(main, {"worktree", "add", "-b", "clean", clean}));
        QVERIFY(git(main, {"worktree", "add", "-b", "dirty", dirty}));
        QVERIFY(git(main, {"worktree", "add", "-b", "local", local}));
        QVERIFY(git(main, {"worktree", "add", "-b", "ignored", ignored}));
        QVERIFY(git(local, {"commit", "--allow-empty", "-qm", "Local-only commit"}));
        QFile dirtyFile(dirty + "/draft.txt");
        QVERIFY(dirtyFile.open(QIODevice::WriteOnly));
        QVERIFY(dirtyFile.write("draft") > 0);
        dirtyFile.close();
        QFile ignoredFile(ignored + "/local.dat");
        QVERIFY(ignoredFile.open(QIODevice::WriteOnly));
        QVERIFY(ignoredFile.write("local") > 0);
        ignoredFile.close();
        const auto repository = QFileInfo(main).canonicalFilePath();
        const auto previewRequest = command("workspace.repository.preview", repository);
        const auto previewClean = QFileInfo(clean).canonicalFilePath();
        {
            LocalJournal journal(database);
            StoredSession session;
            session.id = "ready-conversation";
            session.worktreePath = previewClean;
            session.adapter = "codex";
            session.state = "ready";
            QVERIFY(journal.upsertSession(session));
            session.id = "early-conversation";
            QVERIFY(journal.upsertSession(session));
            QVERIFY(journal.rememberWorktree(repository));
            QVERIFY(journal.rememberWorktree(previewClean));
            teams::Team team;
            team.name = "Idle team";
            team.repository = repository;
            QVERIFY(journal.insertTeam(repository, teams::toJson(team), {}).has_value());
            CodexAdapter adapter("/nonexistent/faifocode-test-codex");
            SessionHost host(&journal, &adapter);

            // The desktop reaches removal through the owner socket, not by calling the host.
            const auto overSocket = agent_test::localOwnerRequest(&host, previewRequest);
            QVERIFY2(overSocket.value("ok").toBool(),
                     qPrintable(overSocket.value("error_message").toString()));
            QCOMPARE(overSocket.value("conversation_count").toInt(), 2);
            const auto preview = repositoryCommand(host, previewRequest);
            QVERIFY2(preview.value("ok").toBool(),
                     qPrintable(preview.value("error_message").toString()));
            QCOMPARE(preview.value("conversation_count").toInt(), 2);
            QCOMPARE(preview.value("team_count").toInt(), 1);
            QCOMPARE(preview.value("remove_worktrees").toArray(), QJsonArray{previewClean});
            QMap<QString, QString> kept;
            for (const auto entry : preview.value("keep_worktrees").toArray())
                kept.insert(entry.toObject().value("path").toString(),
                            entry.toObject().value("reason").toString());
            QVERIFY(kept.value(repository).contains("Main checkout"));
            QVERIFY(kept.value(QFileInfo(dirty).canonicalFilePath()).contains("untracked"));
            QVERIFY(kept.value(QFileInfo(local).canonicalFilePath()).contains("1 commit"));
            QVERIFY(kept.value(QFileInfo(ignored).canonicalFilePath()).contains("ignored"));
            const auto apply = removal(repository, preview);
            QVERIFY(!repositoryCommand(host, apply, "cloud-control-v2").value("ok").toBool());
            QCOMPARE(repositoryCommand(host, command("workspace.repository.remove", repository))
                         .value("error_code")
                         .toString(),
                     "repository_plan_changed");

            QFile lateFile(clean + "/late.txt");
            QVERIFY(lateFile.open(QIODevice::WriteOnly));
            lateFile.close();
            QCOMPARE(repositoryCommand(host, apply).value("error_code").toString(),
                     "repository_plan_changed");
            QVERIFY(lateFile.exists());
            QVERIFY(lateFile.remove());
            QCOMPARE(journal.sessions().size(), 2);
            QCOMPARE(journal.teamDocuments().size(), 1);
            QSqlDatabase connection;
            for (const auto& name : QSqlDatabase::connectionNames())
                if (QSqlDatabase::database(name).databaseName() == journal.databasePath())
                    connection = QSqlDatabase::database(name);
            QSqlQuery fault(connection);
            QVERIFY(fault.exec("CREATE TEMP TRIGGER block_delete BEFORE DELETE ON sessions "
                               "WHEN OLD.id = 'ready-conversation' "
                               "BEGIN SELECT RAISE(ABORT, 'fixture delete failure'); END"));
            const auto failed = repositoryCommand(host, apply);
            QVERIFY(!failed.value("ok").toBool());
            QVERIFY(
                failed.value("error_message")
                    .toString()
                    .contains("Removal stopped after deleting 0 team(s) and 1 conversation(s)."));
            QCOMPARE(journal.sessions().size(), 1);
            QCOMPARE(journal.teamDocuments().size(), 1);
            QVERIFY(QFileInfo(clean).isDir());
            QVERIFY(fault.exec("DROP TRIGGER block_delete"));
            const auto remaining = repositoryCommand(host, previewRequest);
            QCOMPARE(remaining.value("conversation_count").toInt(), 1);
            QCOMPARE(remaining.value("team_count").toInt(), 1);
            const auto result = repositoryCommand(host, removal(repository, remaining));
            QVERIFY2(result.value("ok").toBool(),
                     qPrintable(result.value("error_message").toString()));
            QCOMPARE(result.value("removed_worktrees").toArray(), QJsonArray{previewClean});
            QCOMPARE(result.value("keep_worktrees").toArray(),
                     preview.value("keep_worktrees").toArray());
            QVERIFY(journal.sessions().isEmpty());
            QVERIFY(journal.teamDocuments().isEmpty());
            QVERIFY(!QFileInfo::exists(clean));
            QVERIFY(QFileInfo::exists(main + "/.gitignore"));
            QVERIFY(dirtyFile.exists());
            QVERIFY(ignoredFile.exists());
            QVERIFY(QFileInfo(local).isDir());
        }
        LocalJournal journal(database);
        const auto provider = directory.filePath(fixtureName("fake-codex"));
        QVERIFY(writeFakeCodex(provider, directory.filePath("provider.log")));
        CodexAdapter adapter(provider);
        SessionHost host(&journal, &adapter);
        const auto list = command("workspace.list");
        const auto catalog = host.handleCommand(list, "admin");
        QCOMPARE(catalog.value("removed_repositories").toArray(), QJsonArray{repository});
        QVERIFY(catalog.value("workspaces").toArray().isEmpty());
        QVERIFY(journal.sessions().isEmpty());
        QVERIFY(journal.teamDocuments().isEmpty());
        QVERIFY(host.handleCommand(command("workspace.repository.restore", repository), "admin")
                    .value("ok")
                    .toBool());
        const auto restored = host.handleCommand(list, "admin");
        QVERIFY(restored.value("removed_repositories").toArray().isEmpty());
        QCOMPARE(restored.value("workspaces").toArray().first().toObject().value("path").toString(),
                 repository);

        const auto reopenedPreview = repositoryCommand(host, previewRequest);
        const auto removedAgain = repositoryCommand(host, removal(repository, reopenedPreview));
        QVERIFY2(removedAgain.value("ok").toBool(),
                 qPrintable(removedAgain.value("error_message").toString()));
        auto start = command("session.start_turn");
        start.insert("session_id", "new-conversation");
        start.insert("session_generation", 1);
        start.insert("payload", QJsonObject{{"worktree_path", repository}, {"prompt", "hang"}});
        const auto started = host.handleCommand(start, "cloud-control-v2");
        QVERIFY2(started.value("ok").toBool(),
                 qPrintable(started.value("error_message").toString()));
        const auto catalogAfterConversation = host.handleCommand(list, "admin");
        QVERIFY(catalogAfterConversation.value("removed_repositories").toArray().isEmpty());
        QCOMPARE(catalogAfterConversation.value("workspaces").toArray().size(), 1);
    }

    void aRepositoryWhoseFolderIsGoneCanBeRemoved_data() {
        QTest::addColumn<bool>("link");
        QTest::newRow("deleted folder") << false;
#ifdef Q_OS_UNIX
        QTest::newRow("link to a disk that is not connected") << true;
#endif
    }
    void aRepositoryWhoseFolderIsGoneCanBeRemoved() {
        QFETCH(bool, link);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto repository =
            QDir(QFileInfo(directory.path()).canonicalFilePath()).filePath("repo");
        if (link)
            QVERIFY(QFile::link(directory.filePath("disk/repo"), repository));
        LocalJournal journal(directory.filePath("journal.db"));
        StoredSession session;
        session.id = "stranded-conversation";
        session.worktreePath = repository;
        session.adapter = "codex";
        session.state = "ready";
        QVERIFY(journal.upsertSession(session));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        const auto previewRequest = command("workspace.repository.preview", repository);
        const auto stale = repositoryCommand(host, previewRequest);
        QVERIFY2(stale.value("ok").toBool(), qPrintable(stale.value("error_message").toString()));
        const auto kept = stale.value("keep_worktrees").toArray();
        QCOMPARE(kept.size(), 1);
        QCOMPARE(kept.first().toObject().value("path").toString(), repository);
        QVERIFY(kept.first().toObject().value("reason").toString().contains("not available"));

        // The folder came back after the review: what was confirmed no longer holds.
        const auto target = link ? directory.filePath("disk/repo") : repository;
        QVERIFY(QDir().mkpath(target));
        QVERIFY(initializeGit(target));
        QVERIFY(!repositoryCommand(host, removal(repository, stale)).value("ok").toBool());
        QCOMPARE(journal.sessions().size(), 1);
        QVERIFY(QDir(target).removeRecursively());

        const auto preview = repositoryCommand(host, previewRequest);
        const auto removed = repositoryCommand(host, removal(repository, preview));
        QVERIFY2(removed.value("ok").toBool(),
                 qPrintable(removed.value("error_message").toString()));
        QVERIFY(removed.value("removed_worktrees").toArray().isEmpty());
        QVERIFY(removed.value("warning").toString().isEmpty());
        QVERIFY(journal.sessions().isEmpty());
    }

    // The sidebar lists a folder outside Git for the team that works in it. Such a folder may
    // hold checkouts, which are repositories of their own and must be left alone.
    void removingAPlainFolderKeepsTheRepositoriesInIt() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QDir root(QFileInfo(directory.path()).canonicalFilePath());
        const auto folder = root.filePath("folder");
        const auto nested = root.filePath("folder/nested");
        const auto linked = root.filePath("folder/nested-linked");
        QVERIFY(QDir().mkpath(nested));
        QVERIFY(initializeGit(nested));
        QVERIFY(git(nested, {"commit", "-q", "--allow-empty", "-m", "fixture"}));
        QVERIFY(git(nested, {"worktree", "add", "-q", "-b", "linked", linked}));
        LocalJournal journal(directory.filePath("journal.db"));
        const auto add = [&](const QString& id, const QString& path,
                             const std::optional<QString>& placement) {
            StoredSession session;
            session.id = id;
            session.worktreePath = path;
            session.sidebarRepository = placement;
            session.adapter = "codex";
            session.state = "ready";
            return journal.upsertSession(session);
        };
        QVERIFY(add("member", linked, nested));
        // Recorded before placements were: the sidebar lists it under the folder it ran in.
        QVERIFY(add("unplaced", folder, std::nullopt));
        QVERIFY(add("other", folder, QStringLiteral("")));
        QVERIFY(add("nested", nested, nested));
        QVERIFY(add("nested-unplaced", linked, std::nullopt));
        teams::Team team;
        team.name = "Plain folder";
        team.repository = folder;
        team.sidebarRepository = folder;
        team.paused = true;
        team.members = {{.sessionId = "member", .role = teams::role::leader, .name = "Lead"}};
        QVERIFY(journal.insertTeam(folder, teams::toJson(team), team.memberSessions()));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);

        const auto preview =
            repositoryCommand(host, command("workspace.repository.preview", folder));
        QVERIFY2(preview.value("ok").toBool(),
                 qPrintable(preview.value("error_message").toString()));
        QCOMPARE(preview.value("team_count").toInt(), 1);
        QCOMPARE(preview.value("conversation_count").toInt(), 2);
        QVERIFY(preview.value("remove_worktrees").toArray().isEmpty());
        const auto kept = preview.value("keep_worktrees").toArray();
        QCOMPARE(kept.size(), 1);
        QCOMPARE(kept.first().toObject().value("path").toString(), folder);
        QVERIFY(
            kept.first().toObject().value("reason").toString().contains("not a Git repository"));

        const auto removed = repositoryCommand(host, removal(folder, preview));
        QVERIFY2(removed.value("ok").toBool(),
                 qPrintable(removed.value("error_message").toString()));
        QVERIFY(removed.value("removed_worktrees").toArray().isEmpty());
        QVERIFY(removed.value("warning").toString().isEmpty());
        QVERIFY(journal.teamDocuments().isEmpty());
        QStringList remaining;
        for (const auto& session : journal.sessions())
            remaining.append(session.id);
        remaining.sort();
        QCOMPARE(remaining, (QStringList{"nested", "nested-unplaced", "other"}));
        QVERIFY(QFileInfo(nested + "/.git").isDir());
        QVERIFY(QFileInfo(linked + "/.git").isFile());
    }

    // Git may only be unable to read it now, so its worktrees are unknown rather than none.
    void removingAFolderWithADamagedGitIsRefused() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QDir root(QFileInfo(directory.path()).canonicalFilePath());
        const auto damaged = root.filePath("damaged");
        QVERIFY(QDir().mkpath(damaged));
        QFile pointer(damaged + "/.git");
        QVERIFY(pointer.open(QIODevice::WriteOnly) && pointer.write("damaged") > 0);
        pointer.close();
        LocalJournal journal(directory.filePath("journal.db"));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        const auto preview =
            repositoryCommand(host, command("workspace.repository.preview", damaged));
        QCOMPARE(preview.value("error_code").toString(), QStringLiteral("invalid_repository"));
    }

    // The sidebar lists such a team in the repository it works in, so removing the missing
    // folder must leave the team and its members alone, and removing that repository takes them.
    void removingAMissingFolderKeepsTheTeamThatMovedOn() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QDir root(QFileInfo(directory.path()).canonicalFilePath());
        const auto gone = root.filePath("gone");
        const auto current = root.filePath("current");
        QVERIFY(QDir().mkpath(current));
        QVERIFY(initializeGit(current));
        LocalJournal journal(directory.filePath("journal.db"));
        StoredSession session;
        session.id = "member";
        session.worktreePath = current;
        session.sidebarRepository = gone;
        session.adapter = "codex";
        session.state = "ready";
        QVERIFY(journal.upsertSession(session));
        session.id = "stranded";
        session.worktreePath = gone;
        QVERIFY(journal.upsertSession(session));
        teams::Team team;
        team.name = "Moved checkout";
        team.repository = current;
        team.sidebarRepository = gone;
        team.members = {{.sessionId = "member", .role = teams::role::leader, .name = "Lead"}};
        QVERIFY(journal.insertTeam(current, teams::toJson(team), team.memberSessions()));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);

        const auto preview = repositoryCommand(host, command("workspace.repository.preview", gone));
        QVERIFY2(preview.value("ok").toBool(),
                 qPrintable(preview.value("error_message").toString()));
        QCOMPARE(preview.value("team_count").toInt(), 0);
        QCOMPARE(preview.value("conversation_count").toInt(), 1);
        const auto removed = repositoryCommand(host, removal(gone, preview));
        QVERIFY2(removed.value("ok").toBool(),
                 qPrintable(removed.value("error_message").toString()));
        QCOMPARE(journal.teamDocuments().size(), 1);
        QCOMPARE(journal.sessions().size(), 1);
        QCOMPARE(journal.sessions().first().id, QStringLiteral("member"));

        const auto own = repositoryCommand(host, command("workspace.repository.preview", current));
        QVERIFY2(own.value("ok").toBool(), qPrintable(own.value("error_message").toString()));
        QCOMPARE(own.value("team_count").toInt(), 1);
        QCOMPARE(own.value("conversation_count").toInt(), 1);
    }

    // A member added after its team moved to another repository is recorded there, while the
    // sidebar lists it under the team, in the repository the team was created in. Removing the
    // repository the team works in must leave every member, and the worktrees they use, alone.
    void removingTheRepositoryATeamWorksInKeepsItsMembers() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QDir root(QFileInfo(directory.path()).canonicalFilePath());
        const auto placed = root.filePath("placed");
        const auto current = root.filePath("current");
        const auto remote = root.filePath("remote.git");
        const auto used = root.filePath("used");
        const auto spare = root.filePath("spare");
        QVERIFY(QDir().mkpath(placed));
        QVERIFY(initializeGit(placed));
        QVERIFY(QDir().mkpath(current));
        QVERIFY(git(current, {"init", "-q", "-b", "main"}));
        QVERIFY(git(current, {"commit", "--allow-empty", "-qm", "Initial"}));
        QVERIFY(git(current, {"init", "-q", "--bare", remote}));
        QVERIFY(git(current, {"remote", "add", "origin", remote}));
        QVERIFY(git(current, {"push", "-q", "origin", "main"}));
        QVERIFY(git(current, {"worktree", "add", "-q", "-b", "used", used}));
        QVERIFY(git(current, {"worktree", "add", "-q", "-b", "spare", spare}));
        LocalJournal journal(directory.filePath("journal.db"));
        StoredSession session;
        session.adapter = "codex";
        session.state = "ready";
        session.id = "leader";
        session.worktreePath = current;
        session.sidebarRepository = placed;
        QVERIFY(journal.upsertSession(session));
        session.id = "in-a-worktree";
        session.worktreePath = used;
        session.sidebarRepository = current;
        QVERIFY(journal.upsertSession(session));
        session.id = "no-team";
        session.worktreePath = current;
        QVERIFY(journal.upsertSession(session));
        teams::Team team;
        team.name = "Moved team";
        team.repository = current;
        team.sidebarRepository = placed;
        team.members = {
            {.sessionId = "leader", .role = teams::role::leader, .name = "Lead"},
            {.sessionId = "in-a-worktree", .role = teams::role::developer, .name = "Developer"}};
        const auto teamId = journal.insertTeam(current, teams::toJson(team), team.memberSessions());
        QVERIFY(teamId);
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        const auto change = [&](const QString& type, QJsonObject payload) {
            payload.insert("team_id", QString::number(*teamId));
            auto request = command(type);
            request.insert("payload", payload);
            return repositoryCommand(host, request);
        };
        const auto added =
            change("team.member.add",
                   {{"role", "developer"}, {"name", "Developer 2"}, {"provider", "codex"}});
        QVERIFY2(added.value("ok").toBool(), qPrintable(added.value("error_message").toString()));
        const auto paused = change("team.update", {{"paused", true}});
        QVERIFY2(paused.value("ok").toBool(), qPrintable(paused.value("error_message").toString()));
        QStringList members;
        for (const auto member : paused.value("team").toObject().value("members").toArray())
            members.append(member.toObject().value("session_id").toString());
        QCOMPARE(members.size(), 3);
        const auto conversations = [&] {
            QStringList ids;
            for (const auto& stored : journal.sessions())
                ids.append(stored.id);
            ids.sort();
            return ids;
        };
        QCOMPARE(conversations().size(), 4);

        const auto preview =
            repositoryCommand(host, command("workspace.repository.preview", current));
        QVERIFY2(preview.value("ok").toBool(),
                 qPrintable(preview.value("error_message").toString()));
        QCOMPARE(preview.value("team_count").toInt(), 0);
        const int announced = preview.value("conversation_count").toInt();
        const auto removed = repositoryCommand(host, removal(current, preview));
        QVERIFY2(removed.value("ok").toBool(),
                 qPrintable(removed.value("error_message").toString()));
        members.sort();
        QCOMPARE(conversations(), members);
        QCOMPARE(announced, 1);
        QCOMPARE(journal.teamDocuments().size(), 1);
        QCOMPARE(removed.value("removed_worktrees").toArray(), QJsonArray{spare});
        QVERIFY(QFileInfo(used).isDir());
        QVERIFY(!QFileInfo::exists(spare));
    }

    // The folder a team was created in is now a linked worktree of another repository, so the
    // sidebar lists the team there. The engine must count it there too, or the two never agree
    // and the repository can never be removed.
    void aTeamPlacedInALinkedWorktreeBelongsToItsMainCheckout() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QDir root(QFileInfo(directory.path()).canonicalFilePath());
        const auto main = root.filePath("main");
        const auto placed = root.filePath("placed");
        const auto elsewhere = root.filePath("elsewhere");
        QVERIFY(QDir().mkpath(main));
        QVERIFY(initializeGit(main));
        QVERIFY(git(main, {"commit", "--allow-empty", "-qm", "Initial"}));
        QVERIFY(git(main, {"worktree", "add", "-q", "-b", "placed", placed}));
        QVERIFY(QDir().mkpath(elsewhere));
        QVERIFY(initializeGit(elsewhere));
        LocalJournal journal(directory.filePath("journal.db"));
        StoredSession session;
        session.id = "leader";
        session.worktreePath = placed;
        session.sidebarRepository = placed;
        session.adapter = "codex";
        session.state = "ready";
        QVERIFY(journal.upsertSession(session));
        teams::Team team;
        team.name = "Placed in a worktree";
        team.repository = placed;
        team.sidebarRepository = placed;
        team.members = {{.sessionId = "leader", .role = teams::role::leader, .name = "Lead"}};
        const auto id = journal.insertTeam(placed, teams::toJson(team), team.memberSessions());
        QVERIFY(id);
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);

        // A window of another machine cannot look at the folder: the team says where it is.
        const auto listed = repositoryCommand(host, command("team.list"))
                                .value("teams")
                                .toArray()
                                .first()
                                .toObject();
        QCOMPARE(listed.value("sidebar_repository_shown").toString(), main);
        QCOMPARE(listed.value("sidebar_repository_shown").toString(),
                 faifocode::sidebarRepositoryKey(faifocode::teamSidebarRepository(listed)));
        const auto other =
            repositoryCommand(host, command("workspace.repository.preview", elsewhere));
        QVERIFY(other.value("ok").toBool());
        QVERIFY(other.value("team_ids").toArray().isEmpty());

        const auto preview = repositoryCommand(host, command("workspace.repository.preview", main));
        QVERIFY2(preview.value("ok").toBool(),
                 qPrintable(preview.value("error_message").toString()));
        QCOMPARE(preview.value("team_ids").toArray(), QJsonArray{QString::number(*id)});
        QCOMPARE(preview.value("conversation_count").toInt(), 1);
        const auto removed = repositoryCommand(host, removal(main, preview));
        QVERIFY2(removed.value("ok").toBool(),
                 qPrintable(removed.value("error_message").toString()));
        QVERIFY(journal.teamDocuments().isEmpty());
        QVERIFY(journal.sessions().isEmpty());
    }

    // Which team a repository lists depends on folders that come and go. The preview names the
    // teams, and a plan confirmed for one team never deletes another, also when the request only
    // arrives after a reconnection.
    void aConfirmedRemovalNeverTakesAnotherTeam() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QDir root(QFileInfo(directory.path()).canonicalFilePath());
        const auto current = root.filePath("current");
        const auto first = root.filePath("first");
        const auto second = root.filePath("second");
        QVERIFY(QDir().mkpath(current));
        QVERIFY(initializeGit(current));
        QVERIFY(QDir().mkpath(second));
        LocalJournal journal(directory.filePath("journal.db"));
        QJsonArray ids;
        for (const auto& placement : {first, second}) {
            teams::Team team;
            team.name = QFileInfo(placement).fileName();
            team.repository = current;
            team.sidebarRepository = placement;
            const auto id = journal.insertTeam(current, teams::toJson(team), {});
            QVERIFY(id);
            ids.append(QString::number(*id));
        }
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        const auto previewRequest = command("workspace.repository.preview", current);
        // Over the owner socket, as the desktop asks.
        const auto confirmed = agent_test::localOwnerRequest(&host, previewRequest);
        QVERIFY2(confirmed.value("ok").toBool(),
                 qPrintable(confirmed.value("error_message").toString()));
        QCOMPARE(confirmed.value("team_count").toInt(), 1);
        QCOMPARE(confirmed.value("team_ids").toArray(), QJsonArray{ids.at(0)});

        QVERIFY(QDir().mkpath(first));
        QVERIFY(QDir().rename(second, root.filePath("renamed")));
        QCOMPARE(repositoryCommand(host, removal(current, confirmed)).value("error_code"),
                 QJsonValue("repository_plan_changed"));
        QCOMPARE(journal.teamDocuments().size(), 2);
        const auto changed = repositoryCommand(host, previewRequest);
        QCOMPARE(changed.value("team_count").toInt(), 1);
        QCOMPARE(changed.value("team_ids").toArray(), QJsonArray{ids.at(1)});
    }

    // A confirmed removal can wait for a reconnection and reach a daemon of another version, whose
    // rules delete other conversations. Without teams both would otherwise make the same plan.
    void aPlanFromOtherRemovalRulesIsRefused() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath("repo");
        QVERIFY(QDir().mkpath(path));
        QVERIFY(initializeGit(path));
        const auto repository = QFileInfo(path).canonicalFilePath();
        LocalJournal journal(directory.filePath("journal.db"));
        StoredSession session;
        session.id = "ready-conversation";
        session.worktreePath = repository;
        session.adapter = "codex";
        session.state = "ready";
        QVERIFY(journal.upsertSession(session));
        const auto stored = journal.sessions();
        QCOMPARE(stored.size(), 1);
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        const auto preview =
            repositoryCommand(host, command("workspace.repository.preview", repository));
        QVERIFY2(preview.value("ok").toBool(),
                 qPrintable(preview.value("error_message").toString()));
        QCOMPARE(preview.value("conversation_count").toInt(), 1);
        QVERIFY(preview.value("team_ids").toArray().isEmpty());
        QVERIFY(preview.value("remove_worktrees").toArray().isEmpty());

        // The plan as daemons made it before it carried the version of the rules.
        const QJsonArray conversation{stored.first().id, stored.first().generation};
        const QJsonArray unversioned{repository, QJsonArray{QJsonValue(conversation)}, QJsonArray{},
                                     QJsonArray{}, preview.value("keep_worktrees").toArray()};
        auto older = preview;
        older.insert("plan", QString::fromLatin1(
                                 QCryptographicHash::hash(
                                     QJsonDocument(unversioned).toJson(QJsonDocument::Compact),
                                     QCryptographicHash::Sha256)
                                     .toHex()));
        QCOMPARE(repositoryCommand(host, removal(repository, older)).value("error_code"),
                 QJsonValue("repository_plan_changed"));
        QCOMPARE(journal.sessions().size(), 1);

        const auto removed = repositoryCommand(host, removal(repository, preview));
        QVERIFY2(removed.value("ok").toBool(),
                 qPrintable(removed.value("error_message").toString()));
        QVERIFY(journal.sessions().isEmpty());
    }

    void repositoryRemovalRequiresStoppingTeamsTurnsAndManagedJobs() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath("repo");
        QVERIFY(QDir().mkpath(path));
        QVERIFY(initializeGit(path));
        const auto repository = QFileInfo(path).canonicalFilePath();
        LocalJournal journal(directory.filePath("journal.db"));
        StoredSession session;
        session.id = "ready-conversation";
        session.title = "Fixture conversation";
        session.worktreePath = repository;
        session.adapter = "codex";
        session.state = "ready";
        QVERIFY(journal.upsertSession(session));
        teams::Team team;
        team.name = "Running team";
        team.repository = repository;
        team.leaderStarted = true;
        const auto teamId = journal.insertTeam(repository, teams::toJson(team), {});
        QVERIFY(teamId);
        const auto provider = directory.filePath(fixtureName("fake-codex"));
        QVERIFY(writeFakeCodex(provider, directory.filePath("provider.log")));
        CodexAdapter adapter(provider);
        SessionHost host(&journal, &adapter);
        const auto previewRequest = command("workspace.repository.preview", repository);
        auto preview = repositoryCommand(host, previewRequest);
        QCOMPARE(preview.value("error_code").toString(), "repository_busy");
        QVERIFY(preview.value("error_message").toString().contains("Pause team"));
        auto pause = command("team.update");
        pause.insert("payload",
                     QJsonObject{{"team_id", QString::number(*teamId)}, {"paused", true}});
        const auto paused = host.handleCommand(pause, "admin");
        QVERIFY2(paused.value("ok").toBool(), qPrintable(paused.value("error_message").toString()));
        preview = repositoryCommand(host, previewRequest);
        QVERIFY2(preview.value("ok").toBool(),
                 qPrintable(preview.value("error_message").toString()));
        const auto apply = removal(repository, preview);

        auto ledger = journal.backgroundTasks();
        const auto job = ledger.create({.owner = {session.id, session.generation, {}},
                                        .clientRequestId = "fixture-job",
                                        .kind = "process",
                                        .title = "Fixture job",
                                        .specFingerprint = "fixture-job",
                                        .timeoutMs = 10000,
                                        .executionMetadata = {{"cwd", repository}}});
        QVERIFY2(job.value("ok").toBool(), qPrintable(job.value("error_message").toString()));
        const auto busy = repositoryCommand(host, apply);
        QCOMPARE(busy.value("error_code").toString(), "repository_busy");
        QVERIFY(busy.value("error_message").toString().contains("Fixture job"));
        const auto task = job.value("task").toObject();
        const auto taskId = task.value("task_id").toString();
        const auto stopping = ledger.change(
            taskId, task.value("revision").toInteger(),
            {.state = "stopping", .reason = "fixture", .terminalTarget = "cancelled"});
        QVERIFY2(stopping.value("ok").toBool(),
                 qPrintable(stopping.value("error_message").toString()));
        const auto cancelled =
            ledger.change(taskId, stopping.value("task").toObject().value("revision").toInteger(),
                          {.state = "cancelled", .reason = "fixture", .cleanupConfirmed = true});
        QVERIFY2(cancelled.value("ok").toBool(),
                 qPrintable(cancelled.value("error_message").toString()));

        auto start = command("session.start_turn");
        start.insert("session_id", session.id);
        start.insert("session_generation", session.generation);
        start.insert("payload", QJsonObject{{"prompt", "hang"}});
        const auto started = host.handleCommand(start, "admin");
        QVERIFY2(started.value("ok").toBool(),
                 qPrintable(started.value("error_message").toString()));
        QTRY_COMPARE(journal.sessions().first().state, QString("running"));
        const auto turn = repositoryCommand(host, removal(repository, preview));
        QCOMPARE(turn.value("error_code").toString(), "repository_busy");
        QVERIFY(turn.value("error_message").toString().contains("Fixture conversation"));
        QCOMPARE(journal.sessions().size(), 1);
        QCOMPARE(journal.teamDocuments().size(), 1);
    }

    void repositoryRemovalLeavesHostResponsiveAndReservesWorktrees() {
        FAIFOCODE_SKIP_ON_WINDOWS("The temporary Git wrapper uses a POSIX shell.");
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto main = directory.filePath("main");
        const auto linked = directory.filePath("linked");
        QVERIFY(QDir().mkpath(main));
        QVERIFY(initializeGit(main));
        QVERIFY(git(main, {"commit", "--allow-empty", "-qm", "Initial"}));
        QVERIFY(git(main, {"update-ref", "refs/remotes/origin/main", "HEAD"}));
        QVERIFY(git(main, {"worktree", "add", "-b", "linked", linked}));
        // Removed completely while Git is held in the first repository.
        const auto prepareOther = [&](const QString& name) {
            const auto path = directory.filePath(name);
            return QDir().mkpath(path) && initializeGit(path) &&
                   git(path, {"commit", "--allow-empty", "-qm", "Initial"}) &&
                   git(path, {"update-ref", "refs/remotes/origin/main", "HEAD"}) &&
                   git(path, {"worktree", "add", "-b", name + "-linked", path + "-linked"});
        };
        QVERIFY(prepareOther("second"));
        QVERIFY(prepareOther("third"));

        const auto bin = directory.filePath("bin");
        QVERIFY(QDir().mkpath(bin));
        QFile wrapper(bin + "/git");
        QVERIFY(wrapper.open(QIODevice::WriteOnly));
        const QByteArray script =
            "#!/bin/sh\n"
            "case \" $* \" in\n"
            "  *\" worktree $FAIFOCODE_TEST_PAUSE_REPOSITORY_GIT \"*)\n"
            "    [ \"$(pwd -P)\" = \"$FAIFOCODE_TEST_REPOSITORY_HELD\" ] || exec "
            "\"$FAIFOCODE_TEST_REPOSITORY_REAL_GIT\" \"$@\"\n"
            "    : > \"$FAIFOCODE_TEST_REPOSITORY_GIT_MARKER\"\n"
            "    while [ ! -f \"$FAIFOCODE_TEST_REPOSITORY_GIT_GATE\" ]; do sleep 0.02; done;;\n"
            "esac\n"
            "exec \"$FAIFOCODE_TEST_REPOSITORY_REAL_GIT\" \"$@\"\n";
        QCOMPARE(wrapper.write(script), script.size());
        wrapper.close();
        QVERIFY(wrapper.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const auto marker = directory.filePath("git-started");
        const auto gate = directory.filePath("git-may-run");
        const auto realGit = QStandardPaths::findExecutable("git");
        QVERIFY(!realGit.isEmpty());
        LocalJournal journal(directory.filePath("journal.db"));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        const auto originalPath = qgetenv("PATH");
        const auto releaseGit = [&] { return writeCredential(gate, {}); };
        const auto restore = qScopeGuard([&] {
            (void)releaseGit();
            qputenv("PATH", originalPath);
            qunsetenv("FAIFOCODE_TEST_PAUSE_REPOSITORY_GIT");
            qunsetenv("FAIFOCODE_TEST_REPOSITORY_GIT_MARKER");
            qunsetenv("FAIFOCODE_TEST_REPOSITORY_GIT_GATE");
            qunsetenv("FAIFOCODE_TEST_REPOSITORY_REAL_GIT");
            qunsetenv("FAIFOCODE_TEST_REPOSITORY_HELD");
        });
        qputenv("PATH", bin.toUtf8() + ':' + originalPath);
        qputenv("FAIFOCODE_TEST_REPOSITORY_GIT_MARKER", marker.toUtf8());
        qputenv("FAIFOCODE_TEST_REPOSITORY_GIT_GATE", gate.toUtf8());
        qputenv("FAIFOCODE_TEST_REPOSITORY_REAL_GIT", realGit.toUtf8());
        qputenv("FAIFOCODE_TEST_PAUSE_REPOSITORY_GIT", "list");
        QJsonObject preview;
        const auto repository = QFileInfo(main).canonicalFilePath();
        qputenv("FAIFOCODE_TEST_REPOSITORY_HELD", repository.toUtf8());
        const auto removesAnother = [&](const QString& name) {
            const auto path = QFileInfo(directory.filePath(name)).canonicalFilePath();
            const auto plan =
                repositoryCommand(host, command("workspace.repository.preview", path));
            const auto result = repositoryCommand(host, removal(path, plan));
            return result.value("removed_worktrees").toArray() == QJsonArray{path + "-linked"} &&
                   !QFileInfo::exists(path + "-linked") && QFileInfo::exists(path);
        };
        const auto canonicalLinked = QFileInfo(linked).canonicalFilePath();
        const auto list = command("workspace.list");
        host.handleCommandDeferred(command("workspace.repository.preview", repository), "admin",
                                   [&](const auto& result) { preview = result; });
        QTRY_VERIFY(QFileInfo::exists(marker));
        QVERIFY(preview.isEmpty());
        QVERIFY(host.handleCommand(list, "admin").value("ok").toBool());
        QVERIFY(removesAnother("second"));
        QVERIFY(preview.isEmpty());
        QVERIFY(releaseGit());
        QTRY_COMPARE(preview.value("remove_worktrees").toArray(), QJsonArray{canonicalLinked});
        QVERIFY(QFile::remove(marker));
        QVERIFY(QFile::remove(gate));

        qputenv("FAIFOCODE_TEST_PAUSE_REPOSITORY_GIT", "remove");
        QJsonObject applied;
        host.handleCommandDeferred(removal(repository, preview), "admin",
                                   [&](const auto& result) { applied = result; });
        QTRY_VERIFY(QFileInfo::exists(marker));
        QVERIFY(applied.isEmpty());
        QVERIFY(host.handleCommand(list, "admin")
                    .value("removed_repositories")
                    .toArray()
                    .contains(repository));
        QVERIFY(removesAnother("third"));
        QVERIFY(applied.isEmpty());
        auto start = command("session.start_turn");
        start.insert("payload", QJsonObject{{"prompt", "fixture"}, {"worktree_path", linked}});
        QCOMPARE(host.handleCommand(start, "admin").value("error_code").toString(),
                 "repository_busy");
        QVERIFY(journal.sessions().isEmpty());
        QVERIFY(releaseGit());
        QTRY_COMPARE(applied.value("removed_worktrees").toArray(), QJsonArray{canonicalLinked});
        QVERIFY(QFileInfo::exists(main));
        QVERIFY(!QFileInfo::exists(linked));
    }

    void clientAndServiceUseTheSameConfiguredPaths() {
        const auto previous = qgetenv("FAIFOCODE_DAEMON_DATA_DIR");
        const auto restore = qScopeGuard([&] {
            previous.isNull() ? qunsetenv("FAIFOCODE_DAEMON_DATA_DIR")
                              : qputenv("FAIFOCODE_DAEMON_DATA_DIR", previous);
        });
        QTemporaryDir directory;
        qputenv("FAIFOCODE_DAEMON_DATA_DIR", directory.path().toUtf8());
        const auto configuration = DaemonService::defaultConfiguration();
        QCOMPARE(configuration.socketName, faifocode::remote::DaemonPaths::socket());
        QCOMPARE(configuration.statePath, directory.filePath("daemon/journal.sqlite3"));
        QCOMPARE(configuration.tokenPath, directory.filePath("daemon/local.token"));
    }
    void helloNamesTheHostKeyWithoutSignInAndKeepsItAcrossRestarts() {
#if defined(Q_OS_UNIX)
        // ADR 0119 "Machine identity": an SSH client names a Linux machine by the fingerprint the
        // daemon reports at daemon.hello. A fresh, never signed-in host must have one, and the
        // same one after a restart, or every reconnect would look like a different machine.
        QTemporaryDir directory("/tmp/kp-identity-XXXXXX");
        QVERIFY(directory.isValid());
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("FAIFOCODE_DAEMON_DATA_DIR", directory.path());
        environment.insert("FAIFOCODE_DAEMON_SOCKET", directory.filePath("socket"));
        QMap<QByteArray, QByteArray> saved;
        for (const auto& key : {"FAIFOCODE_DAEMON_TOKEN_FILE", "FAIFOCODE_DAEMON_SOCKET",
                                "FAIFOCODE_DAEMON_DATA_DIR", "FAIFOCODE_DISABLE_DAEMON_AUTOSTART"})
            saved.insert(key, qgetenv(key));
        const auto restore = qScopeGuard([&] {
            for (auto it = saved.cbegin(); it != saved.cend(); ++it)
                it.value().isNull() ? qunsetenv(it.key().constData())
                                    : qputenv(it.key().constData(), it.value());
        });
        qputenv("FAIFOCODE_DAEMON_DATA_DIR", directory.path().toUtf8());
        qputenv("FAIFOCODE_DAEMON_SOCKET", directory.filePath("socket").toUtf8());
        qputenv("FAIFOCODE_DAEMON_TOKEN_FILE", directory.filePath("daemon/local.token").toUtf8());
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
        const auto fingerprintOfOneRun = [&]() -> QString {
            QProcess daemon;
            daemon.setProcessEnvironment(environment);
            daemon.start(FAIFOCODE_TEST_DAEMON,
                         {"--codex", "/nonexistent/codex", "--claude", "/nonexistent/claude",
                          "--cursor", "/nonexistent/agent"});
            if (!daemon.waitForStarted())
                return {};
            const auto stop = qScopeGuard([&] {
                daemon.terminate();
                if (!daemon.waitForFinished(5000)) {
                    daemon.kill();
                    daemon.waitForFinished();
                }
            });
            faifocode::remote::DaemonClient client;
            client.call("session.list", {}, {}, 0, [](const QJsonObject&, const QString&){});
            if (!QTest::qWaitFor([&] { return client.isReady(); }, 10000))
                return {};
            if (!client.hasFeature(QStringLiteral("daemon.host_identity/1")))
                return {};
            return client.hostKeyFingerprint();
        };
        const QString first = fingerprintOfOneRun();
        // base64url(SHA-256) of the host's key set, as a pairing QR code carries it.
        QCOMPARE(first.size(), 43);
        QCOMPARE(fingerprintOfOneRun(), first);
#endif
    }

    void windowsPipeServesOnlyACredentialedClientAndStopsOnCtrlBreak() {
#if defined(Q_OS_WIN)
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QProcess daemon;
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("FAIFOCODE_DAEMON_DATA_DIR", directory.path());
        // A named-pipe name, not a path; unique so a stray daemon cannot answer.
        environment.insert("FAIFOCODE_DAEMON_SOCKET",
                           "kp-test-" + QUuid::createUuid().toString(QUuid::Id128));
        daemon.setProcessEnvironment(environment);
        // Its own process group, so CTRL_BREAK reaches the daemon and not this test.
        daemon.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* arguments) {
            arguments->flags |= CREATE_NEW_PROCESS_GROUP;
        });
        daemon.start(FAIFOCODE_TEST_DAEMON,
                     {"--codex", "C:/nonexistent/codex", "--claude", "C:/nonexistent/claude",
                      "--cursor", "C:/nonexistent/agent"});
        QVERIFY(daemon.waitForStarted());
        const auto stop = qScopeGuard([&] {
            if (daemon.state() != QProcess::NotRunning) {
                daemon.kill();
                daemon.waitForFinished();
            }
        });
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(directory.filePath("daemon/local.token")),
                                 10000);
        QTRY_VERIFY_WITH_TIMEOUT(acceptsConnections(environment.value("FAIFOCODE_DAEMON_SOCKET")),
                                 10000);

        const auto sessions = runCtl(environment, {"--timeout", "15", "sessions"}, 20000);
        QVERIFY2(sessions.finished, sessions.context.constData());
        QVERIFY2(sessions.exitCode == 0, sessions.context.constData());
        QVERIFY2(QJsonDocument::fromJson(sessions.output).object().value("ok").toBool(),
                 sessions.context.constData());

        // The local credential is required even for a client that reaches the pipe.
        QFile wrong(directory.filePath("wrong.token"));
        QVERIFY(wrong.open(QIODevice::WriteOnly));
        wrong.write(QByteArray(64, 'x'));
        wrong.close();
        const auto denied =
            runCtl(environment,
                   {"--timeout", "2", "--token-file", wrong.fileName(), "workspace", "list"}, 8000);
        QVERIFY2(denied.finished, denied.context.constData());
        QVERIFY2(denied.exitCode != 0, denied.context.constData());

        // Clean stop: the console event ends the loop and the process exits normally.
        if (!::GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, static_cast<DWORD>(daemon.processId())) ||
            !daemon.waitForFinished(10000))
            QSKIP("No console is shared with FaifoEngine, so CTRL_BREAK cannot be delivered.");
        QCOMPARE(daemon.exitStatus(), QProcess::NormalExit);
        QCOMPARE(daemon.exitCode(), 0);
#else
        QSKIP("Windows named pipe only.");
#endif
    }

    void administratorCliAuthenticatesAndSigtermLeavesTheJournalUsable() {
#if defined(Q_OS_UNIX)
        QTemporaryDir directory("/tmp/kp-headless-XXXXXX");
        QVERIFY(directory.isValid());
        QVERIFY(initializeGit(directory.path()));
        QVERIFY(QDir().mkpath(directory.filePath("daemon")));
        {
            LocalJournal journal(directory.filePath("daemon/journal.sqlite3"));
            QVERIFY(journal.isOpen());
            QSqlDatabase db;
            for (const auto& name : QSqlDatabase::connectionNames())
                if (QSqlDatabase::database(name).databaseName() == journal.databasePath())
                    db = QSqlDatabase::database(name);
            QSqlQuery q(db);
            QVERIFY(q.exec("WITH RECURSIVE n(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM n "
                           "WHERE i<30000) INSERT INTO session_tombstones "
                           "SELECT 'deleted-'||i,1,1,'operation-'||i,datetime('now') FROM n"));
        }
        QProcess daemon;
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("FAIFOCODE_DAEMON_DATA_DIR", directory.path());
        environment.insert("FAIFOCODE_DAEMON_SOCKET", directory.filePath("socket"));
        daemon.setProcessEnvironment(environment);
        daemon.start(FAIFOCODE_TEST_DAEMON,
                     {"--codex", "/nonexistent/codex", "--claude", "/nonexistent/claude",
                      "--cursor", "/nonexistent/agent"});
        QVERIFY(daemon.waitForStarted());
        const auto stop = qScopeGuard([&] {
            if (daemon.state() != QProcess::NotRunning) {
                daemon.kill();
                daemon.waitForFinished();
            }
        });
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(directory.filePath("daemon/local.token")), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(acceptsConnections(environment.value("FAIFOCODE_DAEMON_SOCKET")),
                                 10000);
        const auto added =
            runCtl(environment, {"--timeout", "5", "workspace", "add", directory.path()}, 8000);
        QVERIFY2(added.finished, added.context.constData());
        QVERIFY2(added.exitCode == 0, added.context.constData());
        QVERIFY2(QJsonDocument::fromJson(added.output).object().value("ok").toBool(),
                 added.context.constData());
        const auto sessions = runCtl(environment, {"--timeout", "15", "sessions"}, 20000);
        QVERIFY2(sessions.finished, sessions.context.constData());
        QVERIFY2(sessions.exitCode == 0, sessions.context.constData());
        const auto catalog = QJsonDocument::fromJson(sessions.output).object();
        QVERIFY2(catalog.value("ok").toBool(), sessions.context.constData());
        QVERIFY2(catalog.value("sessions").isArray(), sessions.context.constData());
        const auto deleted = catalog.value("deleted_sessions").toArray();
        QVERIFY2(deleted.size() == 30000, (QByteArray::number(deleted.size()) +
                                           " deleted sessions, expected 30000; " + sessions.context)
                                              .constData());
        QSet<QString> identities;
        for (const auto& row : deleted)
            identities.insert(row.toObject().value("session_id").toString());
        QVERIFY2(identities.size() == 30000, (QByteArray::number(identities.size()) +
                                              " distinct ids, expected 30000; " + sessions.context)
                                                 .constData());
        // The local credential is mandatory even with access to the same socket.
        QFile wrong(directory.filePath("wrong.token"));
        QVERIFY(wrong.open(QIODevice::WriteOnly));
        wrong.write(QByteArray(64, 'x'));
        wrong.close();
        const auto denied =
            runCtl(environment,
                   {"--timeout", "1", "--token-file", wrong.fileName(), "workspace", "list"}, 4000);
        QVERIFY2(denied.finished, denied.context.constData());
        QVERIFY2(denied.exitCode != 0, denied.context.constData());
        daemon.terminate();
        QVERIFY(daemon.waitForFinished(5000));
        QCOMPARE(daemon.exitStatus(), QProcess::NormalExit);
        QCOMPARE(daemon.exitCode(), 0);
        LocalJournal journal(directory.filePath("daemon/journal.sqlite3"));
        QCOMPARE(journal.worktreePaths(),
                 QStringList{QFileInfo(directory.path()).canonicalFilePath()});
#endif
    }

    // faifoctl runner commands reach the daemon over its socket. This daemon is not
    // enrolled, so no Relay offers runners: each answers runner_unavailable and calls nothing.
    void runnerCommandsAnswerThroughTheSocket() {
#if defined(Q_OS_UNIX)
        QTemporaryDir directory("/tmp/kp-headless-XXXXXX");
        QVERIFY(directory.isValid());
        QProcess daemon;
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("FAIFOCODE_DAEMON_DATA_DIR", directory.path());
        environment.insert("FAIFOCODE_DAEMON_SOCKET", directory.filePath("socket"));
        daemon.setProcessEnvironment(environment);
        daemon.start(FAIFOCODE_TEST_DAEMON,
                     {"--codex", "/nonexistent/codex", "--claude", "/nonexistent/claude",
                      "--cursor", "/nonexistent/agent"});
        QVERIFY(daemon.waitForStarted());
        const auto stop = qScopeGuard([&] {
            if (daemon.state() != QProcess::NotRunning) {
                daemon.kill();
                daemon.waitForFinished();
            }
        });
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(directory.filePath("daemon/local.token")), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(acceptsConnections(environment.value("FAIFOCODE_DAEMON_SOCKET")),
                                 10000);
        const QList<QStringList> commands{{"runner", "pair", "create"},
                                          {"--runner", "runner-a", "runner", "pair", "create"},
                                          {"runner", "pair", "status", "ticket-a"},
                                          {"runner", "pair", "approve", "ticket-a", "AAAAA-AAAAA"},
                                          {"runner", "pair", "reject", "ticket-a"},
                                          {"runner", "list"},
                                          {"runner", "disable", "runner-a"},
                                          {"runner", "enable", "runner-a"},
                                          {"runner", "remove", "runner-a"},
                                          {"runner", "unpair", "runner-a"}};
        for (const QStringList& command : commands) {
            const auto run = runCtl(environment, QStringList{"--timeout", "5"} + command, 8000);
            QVERIFY2(run.finished, run.context.constData());
            QVERIFY2(run.exitCode == 1, run.context.constData());
            QVERIFY2(run.output.isEmpty(), run.context.constData());
            QVERIFY2(run.errors.startsWith("runner_unavailable: "), run.context.constData());
        }
        // Usage errors never reach the daemon; there is no approval without a code.
        for (const QStringList& command :
             QList<QStringList>{{"runner", "pair", "approve", "ticket-a"},
                                {"--runner", "runner-a", "runner", "list"},
                                {"runner", "list", "extra"},
                                {"runner", "pair", "create", "--yes"}}) {
            const auto run = runCtl(environment, QStringList{"--timeout", "5"} + command, 8000);
            QVERIFY2(run.finished, run.context.constData());
            QVERIFY2(run.exitCode != 0, run.context.constData());
            QVERIFY2(!run.errors.startsWith("runner_unavailable"), run.context.constData());
        }
#endif
    }
};
QTEST_GUILESS_MAIN(HeadlessDaemonTest)
#include "HeadlessDaemonTest.moc"
