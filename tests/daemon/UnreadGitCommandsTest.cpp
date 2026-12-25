// Git commands that lie unread because the window reads slower than the machine answers, or that
// are held up on their way to it. Their client counts that time, so once it has reported a command
// as failed, the command must not run.
// The real daemon, its socket, Git and DaemonClient, on every system.
#include "DaemonClient.h"
#include "ipc/LocalIpcServer.h"
#include "ipc/RequestArrivals.h"
#include "protocol/DaemonProtocol.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"
#include "workspace/OwnerWorkspaceGit.h"

#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPointer>
#include <QProcess>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QUuid>
#include <QtEndian>
#include <QtTest>

#include <memory>
#include <utility>

#ifndef Q_OS_WIN
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

using faifocode::remote::DaemonClient;
using namespace faifocode::daemon;
using namespace std::chrono_literals;

namespace {

const QByteArray token(43, 'k');

bool writeFile(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QString endpoint() {
    const QString name = "fc-" + QUuid::createUuid().toString(QUuid::Id128).left(12);
#ifdef Q_OS_WIN
    return name;
#else
    return QDir::temp().filePath(name);
#endif
}

// The way from the window to the machine, as an SSH connection is. It can keep the answers or the
// requests back while it stays open; they arrive when it moves again.
class Link final {
  public:
    bool open(const QString& daemon) {
        QObject::connect(&server_, &QLocalServer::newConnection, &server_, [this, daemon] {
            window_ = server_.nextPendingConnection();
            machine_ = new QLocalSocket(window_);
            for (QLocalSocket* end : {window_.data(), machine_.data()}) {
                end->setReadBufferSize(4096); // The rest stays with the sender.
                QObject::connect(end, &QLocalSocket::readyRead, &server_, [this] { move(); });
                QObject::connect(end, &QLocalSocket::bytesWritten, &server_, [this] { move(); });
            }
            QObject::connect(machine_, &QLocalSocket::connected, &server_, [this] { move(); });
            QObject::connect(machine_, &QLocalSocket::disconnected, window_,
                             &QLocalSocket::disconnectFromServer);
            QObject::connect(window_, &QLocalSocket::disconnected, window_, &QObject::deleteLater);
            machine_->connectToServer(daemon);
        });
        return server_.listen(endpoint());
    }
    [[nodiscard]] QString name() const { return server_.fullServerName(); }

    void holdAnswers(const bool hold) {
        answersHeld_ = hold;
        move();
    }
    void holdRequests(const bool hold) {
        requestsHeld_ = hold;
        move();
    }

  private:
    void move() {
        if (!window_ || !machine_ || machine_->state() != QLocalSocket::ConnectedState)
            return;
        if (!requestsHeld_)
            pass(*window_, *machine_);
        if (!answersHeld_)
            pass(*machine_, *window_);
    }
    static void pass(QLocalSocket& from, QLocalSocket& to) {
        while (from.bytesAvailable() > 0 && to.bytesToWrite() < 64 * 1024)
            to.write(from.read(4096));
    }

    QLocalServer server_;
    QPointer<QLocalSocket> window_;
    QPointer<QLocalSocket> machine_;
    bool answersHeld_{false};
    bool requestsHeld_{false};
};

// A machine with one repository. Its notes.md has a change whose diff takes more than half of a
// frame, draft.md and old.md have one to discard, and staged.md waits for a commit.
class Machine final {
  public:
    // Returns what went wrong.
    [[nodiscard]] QString open() {
        base = QFileInfo(directory_.path()).canonicalFilePath();
        root = base + "/repo";
        const auto run = [this](const QStringList& arguments) {
            return QProcess::execute("git", QStringList{"-C", root} + arguments) == 0;
        };
        if (!directory_.isValid() || !QDir().mkpath(root) || !run({"init", "-q"}) ||
            !run({"config", "user.name", "Test Author"}) ||
            !run({"config", "user.email", "test@example.invalid"}) ||
            !run({"config", "core.autocrlf", "false"}))
            return "Unable to create the repository.";
        for (const char* name : {"notes.md", "draft.md", "old.md"}) {
            if (!writeFile(root + '/' + name, "one\n"))
                return "Unable to write the repository.";
        }
        if (!run({"add", "."}) || !run({"commit", "-q", "-m", "Add notes"}) ||
            !writeFile(root + "/notes.md", QByteArray(500 * 1024, 'b') + '\n') ||
            !writeFile(root + "/draft.md", "one\ntwo\n") ||
            !writeFile(root + "/old.md", "one\ntwo\n") ||
            !writeFile(root + "/staged.md", "staged\n") || !run({"add", "staged.md"}) ||
            !writeFile(root + "/new.md", "new\n"))
            return "Unable to change the repository.";
        journal_ = std::make_unique<LocalJournal>(base + "/journal.db");
        host_ = std::make_unique<SessionHost>(journal_.get(), &adapter_);
        server = std::make_unique<LocalIpcServer>(host_.get(), endpoint(), token);
        if (!server->listen())
            return server->errorString();
        if (!journal_->rememberWorktree(root))
            return "The repository was not registered.";
        return {};
    }

    [[nodiscard]] QJsonObject git(const QStringList& arguments) const {
        return {{"path", root},
                {"arguments",
                 QJsonArray::fromStringList(
                     QStringList{"--git-dir", root + "/.git", "--work-tree", root} + arguments)}};
    }
    [[nodiscard]] QJsonObject difference() const {
        return git({"diff", "--no-ext-diff", "--no-color", "--submodule=short", "--find-renames",
                    "--", ":(literal)notes.md"});
    }
    // What a window sends for a Discard, with the revision from the daemon's own status reply.
    [[nodiscard]] QJsonObject discard(const QString& file) const {
        const auto reply = runOwnerWorkspaceGit(
            {root}, git({"status", "--porcelain=v2", "-z", "--branch", "--untracked-files=all"}));
        const auto output =
            QByteArray::fromBase64(reply.value("stdout_base64").toString().toLatin1());
        for (const auto& record : output.split('\0')) {
            const auto fields = QString::fromUtf8(record).split(' ');
            if (fields.value(1) == "faifocode.revision" && fields.value(3) == file)
                return {{"path", root}, {"file", file}, {"revision", fields.value(2)}};
        }
        return {};
    }

    [[nodiscard]] QByteArray read(const QStringList& arguments) const {
        QProcess process;
        process.start("git", QStringList{"-C", root} + arguments);
        process.waitForFinished();
        return process.readAllStandardOutput().trimmed();
    }
    // All that the commands of these tests can change.
    [[nodiscard]] QByteArray state() const {
        return read({"log", "--all", "--format=%H %s"}) + '\n' + read({"status", "--porcelain"}) +
               '\n' + read({"worktree", "list"});
    }
    [[nodiscard]] QByteArray lastMessage() const { return read({"log", "-1", "--format=%s"}); }

    // Whether the daemon has stopped reading the connection that `send` writes to: a folder
    // registered over it stays unknown.
    template <typename Send> bool stopsReading(const Send& send) {
        for (int probe = 0; probe < 20; ++probe) {
            const QString folder = base + "/probe-" + QString::number(++probes_);
            if (!QDir().mkpath(folder))
                return false;
            send("workspace.register", QJsonObject{{"path", folder}});
            if (!QTest::qWaitFor([&] { return journal_->worktreePaths().contains(folder); }, 1'500))
                return true;
        }
        return false;
    }

  private:
    QTemporaryDir directory_{QDir::tempPath() + "/fc-unread-XXXXXX"};
    CodexAdapter adapter_{"/nonexistent/faifocode-test-codex"};
    std::unique_ptr<LocalJournal> journal_;
    std::unique_ptr<SessionHost> host_;
    int probes_{0};

  public:
    QString base;
    QString root;
    std::unique_ptr<LocalIpcServer> server;
};

// A window's own socket, for what DaemonClient does not do: it sends a request in parts, says
// nothing about its patience as older apps do, or leaves the answers unread.
class PlainWindow final {
  public:
    explicit PlainWindow(const LocalIpcServer& server) {
        socket.setReadBufferSize(1024); // What is not read stays with the daemon.
        socket.connectToServer(server.fullServerName());
        connected = socket.waitForConnected();
        send("daemon.hello", {{"token", QString::fromUtf8(token)}, {"client_id", "window-1"}});
    }

    static QByteArray frame(const QString& id, const QString& type, const QJsonObject& payload) {
        return protocol::encodeFrame({{"protocol_version", protocol::currentVersion},
                                      {"message_id", id},
                                      {"message_type", type},
                                      {"sent_at", protocol::timestamp()},
                                      {"payload", payload}});
    }
    QString send(const QString& type, const QJsonObject& payload) {
        const QString id = QUuid::createUuid().toString();
        socket.write(frame(id, type, payload));
        return id;
    }

    // Reads from now on, until request `id` is answered. It reads as the bytes come: macOS passes
    // 8 KiB at a time, and qWaitFor() would sleep after each of them.
    bool answered(const QString& id) {
        QEventLoop loop;
        const auto readMore = [&] {
            read();
            if (answers.contains(id))
                loop.quit();
        };
        QObject::connect(&socket, &QLocalSocket::readyRead, &loop, readMore);
        QTimer::singleShot(20'000, &loop, &QEventLoop::quit);
        socket.setReadBufferSize(0);
        read();
        if (!answers.contains(id))
            loop.exec();
        return answers.contains(id);
    }
    QString error(const QString& id) const {
        return answers.value(id).value("error_code").toString();
    }

    QLocalSocket socket;
    QHash<QString, QJsonObject> answers;
    qint64 clock{-1}; // The daemon's, in the last answer.
    bool connected{false};

  private:
    void read() {
        buffer_ += socket.readAll();
        while (buffer_.size() >= 4) {
            const auto length = qsizetype(qFromBigEndian<quint32>(buffer_.constData()));
            if (buffer_.size() - 4 < length)
                break;
            const auto answer = QJsonDocument::fromJson(buffer_.mid(4, length)).object();
            answers.insert(answer.value("correlation_id").toString(),
                           answer.value("payload").toObject());
            clock = answer.value("clock_ms").toInteger(-1);
            buffer_.remove(0, 4 + length);
        }
    }

    QByteArray buffer_;
};

QJsonObject within(QJsonObject payload, const int timeoutMs) {
    payload.insert("timeout_ms", timeoutMs);
    return payload;
}

} // namespace

class UnreadGitCommandsTest final : public QObject {
    Q_OBJECT

  private slots:
    void init() {
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
        problem_.clear();
        machine_ = std::make_unique<Machine>();
        problem_ = machine_->open();
        QVERIFY2(problem_.isEmpty(), qPrintable(problem_));
    }
    void cleanup() {
        client_.reset();
        link_.reset();
        machine_.reset();
        qunsetenv("FAIFOCODE_DAEMON_SOCKET");
        qunsetenv("FAIFOCODE_DAEMON_TOKEN_FILE");
    }

    // A commit, a Discard and a new worktree, from this app and from one that does not say how
    // long it listens. The connection moves again only after both have given up.
    void whatTheWindowGaveUpOnNeverRuns() {
        Machine& machine = *machine_;
        QVERIFY(connectWindow());
        PlainWindow old(*machine.server);
        QVERIFY(old.connected);
        const QJsonObject draft = machine.discard("draft.md");
        const QJsonObject other = machine.discard("old.md");
        QVERIFY(!draft.isEmpty() && !other.isEmpty());
        const auto worktree = [&machine](const QString& branch) {
            return QJsonObject{{"path", machine.root}, {"branch", branch}, {"base", "HEAD"}};
        };

        link_->holdAnswers(true);
        for (int index = 0; index < 4; ++index) {
            client_->call("git.run", machine.difference(), {}, -1, {});
            old.send("git.run", machine.difference());
        }
        QVERIFY(machine.stopsReading([this](const QString& type, const QJsonObject& payload) {
            client_->call(type, payload, {}, -1, {});
        }));
        QVERIFY(machine.stopsReading(
            [&old](const QString& type, const QJsonObject& payload) { old.send(type, payload); }));
        const QByteArray before = machine.state();

        QHash<QString, QString> errors;
        const auto send = [&](const QString& name, const QString& type,
                              const QJsonObject& payload) {
            client_->call(type, payload, {}, -1,
                          [&errors, name](const QJsonObject&, const QString& error) {
                              errors.insert(name, error);
                          });
        };
        send("commit", "git.run", machine.git({"commit", "-m", "Given up"}));
        send("discard", "git.discard", draft);
        send("worktree", "git.worktree.add", worktree("late"));
        const QStringList sent{
            old.send("git.run", machine.git({"commit", "-m", "Given up by the older app"})),
            old.send("git.discard", other),
            old.send("git.worktree.add", worktree("late-old")),
        };
        QTRY_COMPARE_WITH_TIMEOUT(errors.size(), 2, 40'000);
        for (const char* name : {"commit", "discard"})
            QVERIFY2(errors.value(name).startsWith("Git did not answer in time."),
                     qPrintable(errors.value(name)));
        QCOMPARE(machine.state(), before);

        // One after the other: the first commit would leave nothing for the second.
        link_->holdAnswers(false);
        QTRY_COMPARE_WITH_TIMEOUT(errors.size(), 3, 40'000);
        QTest::qWait(1'500);
        QCOMPARE(machine.state(), before);
        for (const QString& id : sent)
            QVERIFY(old.answered(id));
        QTest::qWait(1'500);
        QCOMPARE(machine.state(), before);
        for (const QString& id : sent)
            QCOMPARE(old.error(id), QString("git_expired"));
        // The window still waited for its worktree, but too little time was left to create it.
        QVERIFY(!errors.value("worktree").isEmpty());
        for (const char* name : {"commit", "discard"})
            QCOMPARE(errors.value(name), QString("Git did not answer in time. The command may have "
                                                 "run, or may still run. Refresh before "
                                                 "retrying."));

        // Only what lay unread is refused.
        send("again", "git.run", machine.git({"commit", "-m", "Sent again"}));
        QTRY_VERIFY_WITH_TIMEOUT(errors.contains("again"), 20'000);
        QCOMPARE(errors.value("again"), QString());
        QCOMPARE(machine.lastMessage(), QByteArray("Sent again"));
    }

    // The connection stands still just after the user acted, and moves again only when the window
    // has reported every command as failed.
    void whatWasOnItsWayTooLongNeverRuns() {
        Machine& machine = *machine_;
        QVERIFY(connectWindow());
        const QJsonObject draft = machine.discard("draft.md");
        QVERIFY(!draft.isEmpty());
        const QByteArray before = machine.state();

        QHash<QString, QString> errors;
        const auto send = [&](const QString& name, const QString& type,
                              const QJsonObject& payload) {
            client_->call(type, payload, {}, -1,
                          [&errors, name](const QJsonObject&, const QString& error) {
                              errors.insert(name, error);
                          });
        };
        link_->holdRequests(true);
        send("commit", "git.run", machine.git({"commit", "-m", "Given up"}));
        send("stage", "git.run", machine.git({"add", "--", ":(literal)notes.md"}));
        send("discard", "git.discard", draft);
        send("worktree", "git.worktree.add",
             {{"path", machine.root}, {"branch", "late"}, {"base", "HEAD"}});
        QTRY_COMPARE_WITH_TIMEOUT(errors.size(), 4, 70'000);
        for (const QString& error : std::as_const(errors))
            QVERIFY2(error.startsWith("Git did not answer in time."), qPrintable(error));

        link_->holdRequests(false);
        // Answered after all four, so the daemon has read them.
        send("read", "git.run", machine.difference());
        QTRY_VERIFY_WITH_TIMEOUT(errors.contains("read"), 20'000);
        QCOMPARE(errors.value("read"), QString());
        QTest::qWait(3'000);
        QCOMPARE(machine.state(), before);

        // The connection serves again at once.
        send("again", "git.run", machine.git({"commit", "-m", "Sent again"}));
        QTRY_VERIFY_WITH_TIMEOUT(errors.contains("again"), 20'000);
        QCOMPARE(errors.value("again"), QString());
        QCOMPARE(machine.lastMessage(), QByteArray("Sent again"));
    }

    void whatWasOnItsWayForAMomentRuns() {
        Machine& machine = *machine_;
        QVERIFY(connectWindow());
        const QJsonObject draft = machine.discard("draft.md");
        QVERIFY(!draft.isEmpty());
        QHash<QString, QString> errors;
        const auto send = [&](const QString& name, const QString& type,
                              const QJsonObject& payload) {
            client_->call(type, payload, {}, -1,
                          [&errors, name](const QJsonObject&, const QString& error) {
                              errors.insert(name, error);
                          });
        };
        link_->holdRequests(true);
        send("commit", "git.run", machine.git({"commit", "-m", "Held"}));
        send("discard", "git.discard", draft);
        send("worktree", "git.worktree.add",
             {{"path", machine.root}, {"branch", "held"}, {"base", "HEAD"}});
        QTest::qWait(5'000);
        QVERIFY(errors.isEmpty());
        QCOMPARE(machine.lastMessage(), QByteArray("Add notes"));
        link_->holdRequests(false);
        QTRY_COMPARE_WITH_TIMEOUT(errors.size(), 3, 40'000);
        for (const QString& error : std::as_const(errors))
            QCOMPARE(error, QString());
        QCOMPARE(machine.lastMessage(), QByteArray("Held"));
        QCOMPARE(machine.read({"diff", "--name-only", "--", "draft.md"}), QByteArray());
        QCOMPARE(machine.read({"rev-parse", "held"}), machine.read({"rev-parse", "HEAD"}));
    }

    // First the connection stands still, then the daemon keeps the commit waiting because the
    // window has much left to read. Neither time alone is too long.
    void timeOnItsWayAndTimeKeptWaitingAddUp_data() {
        QTest::addColumn<int>("onItsWayMs");
        QTest::addColumn<int>("keptMs");
        QTest::addColumn<bool>("runs");
        QTest::newRow("mostly on its way") << 14'000 << 1'000 << true;
        QTest::newRow("mostly kept waiting") << 1'000 << 14'000 << true;
        QTest::newRow("both") << 14'000 << 17'000 << false;
    }
    void timeOnItsWayAndTimeKeptWaitingAddUp() {
        QFETCH(int, onItsWayMs);
        QFETCH(int, keptMs);
        QFETCH(bool, runs);
        Machine& machine = *machine_;
        QVERIFY(connectWindow());
        link_->holdAnswers(true);
        for (int index = 0; index < 4; ++index)
            client_->call("git.run", machine.difference(), {}, -1, {});
        QVERIFY(machine.stopsReading([this](const QString& type, const QJsonObject& payload) {
            client_->call(type, payload, {}, -1, {});
        }));
        const QByteArray before = machine.state();

        QHash<QString, QString> errors;
        const auto send = [&](const QString& name, const QJsonObject& payload) {
            client_->call("git.run", payload, {}, -1,
                          [&errors, name](const QJsonObject&, const QString& error) {
                              errors.insert(name, error);
                          });
        };
        link_->holdRequests(true);
        send("commit", machine.git({"commit", "-m", "Delayed twice"}));
        QTest::qWait(onItsWayMs);
        link_->holdRequests(false);
        QTest::qWait(keptMs);
        QCOMPARE(machine.state(), before);
        if (!runs) {
            QTRY_VERIFY_WITH_TIMEOUT(errors.contains("commit"), 10'000);
            QVERIFY2(errors.value("commit").startsWith("Git did not answer in time."),
                     qPrintable(errors.value("commit")));
        }
        QCOMPARE(errors.contains("commit"), !runs);

        link_->holdAnswers(false);
        // Answered after the commit, so the daemon has come to it.
        send("read", machine.difference());
        QTRY_VERIFY_WITH_TIMEOUT(errors.contains("read"), 20'000);
        QCOMPARE(errors.value("read"), QString());
        if (runs) {
            QTRY_VERIFY_WITH_TIMEOUT(errors.contains("commit"), 20'000);
            QCOMPARE(errors.value("commit"), QString());
            QCOMPARE(machine.lastMessage(), QByteArray("Delayed twice"));
        } else {
            QTest::qWait(3'000);
            QCOMPARE(machine.state(), before);
        }
    }

    // Older apps do not say when a command left, and others may say what cannot be.
    void aCommandCountsFromWhenItLeft_data() {
        QTest::addColumn<QJsonValue>("left"); // After the daemon's clock in its last answer.
        QTest::addColumn<QString>("error");
        QTest::newRow("not said") << QJsonValue(QJsonValue::Undefined) << QString();
        QTest::newRow("just now") << QJsonValue(0) << QString();
        QTest::newRow("long ago") << QJsonValue(-31'000) << QString("git_expired");
        QTest::newRow("ages ago") << QJsonValue(-1e300) << QString("git_expired");
        QTest::newRow("still to come") << QJsonValue(3'600'000) << QString();
        QTest::newRow("no number") << QJsonValue("soon") << QString();
    }
    void aCommandCountsFromWhenItLeft() {
        QFETCH(QJsonValue, left);
        QFETCH(QString, error);
        Machine& machine = *machine_;
        PlainWindow window(*machine.server);
        QVERIFY(window.connected);
        const QString asked = window.send("daemon.clock", {});
        QVERIFY(window.answered(asked));
        QCOMPARE(window.error(asked), QString());
        QVERIFY(window.clock >= 0);
        QJsonObject commit = within(machine.git({"commit", "-m", "Counted"}), 30'000);
        if (left.isDouble())
            commit.insert("sent_clock_ms", double(window.clock) + left.toDouble());
        else if (!left.isUndefined())
            commit.insert("sent_clock_ms", left);
        const QString id = window.send("git.run", commit);
        QVERIFY(window.answered(id));
        QCOMPARE(window.error(id), error);
        QCOMPARE(machine.lastMessage(), QByteArray(error.isEmpty() ? "Counted" : "Add notes"));
    }

#ifndef Q_OS_WIN
    // The checkout of the base branch is looked for within the same time.
    void timeOnItsWayIsGoneForTheLookupToo() {
        Machine& machine = *machine_;
        const QString branch = QString::fromUtf8(machine.read({"symbolic-ref", "HEAD"}));
        const QByteArray before = machine.state();
        PlainWindow window(*machine.server);
        QVERIFY(window.connected);
        QVERIFY(window.answered(window.send("daemon.clock", {})));

        // Reading a pipe waits until its writer closes it, like a disk that does not answer.
        const QString entry = machine.root + "/.git/worktrees/a-stalled";
        const QByteArray pipe = QFile::encodeName(entry + "/gitdir");
        QVERIFY(QDir().mkpath(entry));
        QCOMPARE(::mkfifo(pipe.constData(), 0600), 0);
        const auto answerDisk = [&] {
            const int writer = ::open(pipe.constData(), O_WRONLY | O_NONBLOCK);
            QDir(entry).removeRecursively();
            if (writer >= 0)
                ::close(writer);
            return writer >= 0;
        };
        auto disk = qScopeGuard(answerDisk);

        // Of its 60 seconds, 34 are kept for Git and the answer, and 24 were spent on its way.
        QJsonObject worktree = within({{"path", machine.root},
                                       {"branch", "late"},
                                       { "base",
                                         branch }},
                                      60'000);
        worktree.insert("sent_clock_ms", window.clock - 24'000);
        QElapsedTimer waited;
        waited.start();
        const QString id = window.send("git.worktree.add", worktree);
        QVERIFY(window.answered(id));
        QCOMPARE(window.error(id), QString("git_expired"));
        QVERIFY2(waited.elapsed() < 6'000, qPrintable(QString::number(waited.elapsed())));
        disk.dismiss();
        QVERIFY(answerDisk()); // It was being read.
        QTest::qWait(1'500);
        QCOMPARE(machine.state(), before);
    }
#endif

    void aCommitHeldForAMomentRuns() {
        Machine& machine = *machine_;
        QVERIFY(connectWindow());
        link_->holdAnswers(true);
        for (int index = 0; index < 4; ++index)
            client_->call("git.run", machine.difference(), {}, -1, {});
        QVERIFY(machine.stopsReading([this](const QString& type, const QJsonObject& payload) {
            client_->call(type, payload, {}, -1, {});
        }));
        bool answered = false;
        QString error;
        client_->call("git.run", machine.git({"commit", "-m", "Held"}), {}, -1,
                      [&](const QJsonObject&, const QString& reason) {
                          answered = true;
                          error = reason;
                      });
        QTest::qWait(3'000);
        QVERIFY(!answered);
        QCOMPARE(machine.lastMessage(), QByteArray("Add notes"));
        link_->holdAnswers(false);
        QTRY_VERIFY_WITH_TIMEOUT(answered, 20'000);
        QCOMPARE(error, QString());
        QCOMPARE(machine.lastMessage(), QByteArray("Held"));
    }

    void theTimeACommitLayUnreadCounts_data() {
        QTest::addColumn<QString>("way");
        QTest::newRow("alone") << "alone";
        QTest::newRow("its first part was read before") << "in parts";
        QTest::newRow("among many requests") << "among many";
        QTest::newRow("behind a full buffer") << "behind a full buffer";
        QTest::newRow("while the daemon was busy") << "while busy";
    }

    void theTimeACommitLayUnreadCounts() {
        QFETCH(QString, way);
        constexpr int timeoutMs = 8'000;
        Machine& machine = *machine_;
        PlainWindow window(*machine.server);
        QVERIFY(window.connected);
        QElapsedTimer reading;
        reading.start();
        QVERIFY(window.answered(window.send("git.run", machine.difference())));
        const int readingMs = int(reading.elapsed());
        window.socket.setReadBufferSize(1024);

        const QByteArray before = machine.state();
        const QString commit = QUuid::createUuid().toString();
        const QByteArray frame = PlainWindow::frame(
            commit, "git.run", within(machine.git({"commit", "-m", "Unread"}), timeoutMs));
        for (int index = 0; index < 4; ++index)
            window.send("git.run", machine.difference());
        if (way == "in parts") {
            // Anything sent to see whether the daemon still reads would end up inside the request.
            window.socket.write(frame.first(frame.size() / 2));
            QTest::qWait(2'000 + 4 * readingMs);
            window.socket.write(frame.sliced(frame.size() / 2));
        } else {
            QVERIFY(machine.stopsReading([&](const QString& type, const QJsonObject& payload) {
                window.send(type, payload);
            }));
        }
        if (way == "alone" || way == "while busy")
            window.socket.write(frame);
        if (way == "among many") {
            QByteArray together;
            for (int index = 0; index < 60; ++index) {
                together +=
                    PlainWindow::frame(QUuid::createUuid().toString(), "workspace.list", {});
                if (index == 30)
                    together += frame;
            }
            window.socket.write(together);
        }
        if (way == "behind a full buffer") {
            // Each answer fills a good part of the connection again, so the daemon gets to the
            // commit in several goes.
            QJsonObject padded = machine.difference();
            padded.insert("padding", QString(300 * 1024, 'p'));
            for (int index = 0; index < 6; ++index)
                window.send("git.run", padded);
            window.socket.write(frame);
        }
        if (way == "while busy") {
            window.socket.flush();
            QThread::msleep(timeoutMs + 500);
        } else {
            QTest::qWait(timeoutMs + 500);
        }

        QVERIFY(window.answered(commit));
        QCOMPARE(window.error(commit), QString("git_expired"));
        QTest::qWait(1'500);
        QCOMPARE(machine.state(), before);
        const QString again =
            window.send("git.run", within(machine.git({"commit", "-m", "Sent again"}), 20'000));
        QVERIFY(window.answered(again));
        QCOMPARE(window.error(again), QString());
        QCOMPARE(machine.lastMessage(), QByteArray("Sent again"));
    }

    // Only its own wait counts, not how long the daemon has been waiting for the window.
    void aCommitSentJustBeforeReadingResumesRuns() {
        constexpr int timeoutMs = 12'000;
        Machine& machine = *machine_;
        PlainWindow window(*machine.server);
        QVERIFY(window.connected);
        for (int index = 0; index < 4; ++index)
            window.send("git.run", machine.difference());
        QVERIFY(machine.stopsReading(
            [&](const QString& type, const QJsonObject& payload) { window.send(type, payload); }));
        QTest::qWait(timeoutMs);
        const QString commit =
            window.send("git.run", within(machine.git({"commit", "-m", "Just sent"}), timeoutMs));
        QTest::qWait(200);
        QVERIFY(window.answered(commit));
        QCOMPARE(window.error(commit), QString());
        QCOMPARE(machine.lastMessage(), QByteArray("Just sent"));
    }

    // Once the daemon keeps up again, a pause it had earlier must not age what comes later, also
    // when the window never stops asking.
    void aCommitLongAfterAPauseRunsWhileRequestsKeepComing() {
        constexpr int timeoutMs = 12'000;
        Machine& machine = *machine_;
        PlainWindow window(*machine.server);
        QVERIFY(window.connected);
        for (int index = 0; index < 4; ++index)
            window.send("git.run", machine.difference());
        QVERIFY(machine.stopsReading(
            [&](const QString& type, const QJsonObject& payload) { window.send(type, payload); }));
        QThread::msleep(1'200); // The daemon runs in this thread, so its next check is late.
        QElapsedTimer asking;
        asking.start();
        while (asking.elapsed() < timeoutMs + 1'000) {
            QVERIFY(window.answered(window.send("workspace.list", {})));
            QTest::qWait(100);
        }
        const QString commit =
            window.send("git.run", within(machine.git({"commit", "-m", "Much later"}), timeoutMs));
        QVERIFY(window.answered(commit));
        QCOMPARE(window.error(commit), QString());
        QCOMPARE(machine.lastMessage(), QByteArray("Much later"));
    }

    void aClosedConnectionTakesItsUnreadCommitWithIt() {
        Machine& machine = *machine_;
        const QByteArray before = machine.state();
        PlainWindow window(*machine.server);
        QVERIFY(window.connected);
        for (int index = 0; index < 4; ++index)
            window.send("git.run", machine.difference());
        QVERIFY(machine.stopsReading(
            [&](const QString& type, const QJsonObject& payload) { window.send(type, payload); }));
        window.send("git.run", within(machine.git({"commit", "-m", "Left behind"}), 30'000));
        QTest::qWait(500);
        QCOMPARE(machine.server->connectionCount(), 1);
        window.socket.disconnectFromServer();
        QTRY_COMPARE(machine.server->connectionCount(), 0);
        QTest::qWait(1'500);
        QCOMPARE(machine.state(), before);
    }

    void requestsCountFromTheirLastByte() {
        const RequestArrivals::Clock::time_point start{1h};
        RequestArrivals arrivals;
        arrivals.received(10, false, start);
        QCOMPARE(arrivals.arrival(10), start);
        arrivals.received(15, false, start + 1s); // The first part of a request.
        arrivals.fallBehind(start + 1s);
        arrivals.checked(true, false, start + 1500ms);
        arrivals.received(20, false, start + 1600ms);
        arrivals.checked(true, false, start + 2s);
        arrivals.received(30, false, start + 2100ms);
        arrivals.received(40, false, start + 2200ms);
        // From the last check before they came, at most `checkInterval` earlier.
        QCOMPARE(arrivals.arrival(20), start + 1500ms);
        QCOMPARE(arrivals.arrival(30), start + 2s);
        QCOMPARE(arrivals.arrival(40), start + 2s);
        // Bytes nobody reported count from the last ones that were.
        QCOMPARE(arrivals.arrival(50), start + 2s);

        arrivals.checked(true, true, start + 2500ms);
        QVERIFY(!arrivals.behind());
        arrivals.received(60, false, start + 9s);
        QCOMPARE(arrivals.arrival(60), start + 9s);
    }

    void bytesNoticedLateCountFromTheLastEmptySocket_data() {
        QTest::addColumn<bool>("full");
        QTest::newRow("the buffer was full") << true;
        QTest::newRow("the event loop was busy") << false;
    }

    void bytesNoticedLateCountFromTheLastEmptySocket() {
        QFETCH(bool, full);
        const RequestArrivals::Clock::time_point start{1h};
        RequestArrivals arrivals;
        arrivals.fallBehind(start);
        arrivals.checked(true, false, start + 500ms);
        auto now = start + (full ? 1s : 20s);
        arrivals.received(100, full, now);
        arrivals.checked(!full, false, now);
        // The rest comes piece by piece once there is room, also while the daemon reads again.
        qint64 total = 100;
        for (int piece = 0; piece < 5; ++piece) {
            now += 500ms;
            arrivals.received(total += 10, false, now - 10ms);
            arrivals.checked(true, true, now);
            QCOMPARE(arrivals.arrival(total), start + 500ms);
            QVERIFY(arrivals.behind());
        }
        // Nothing more for a whole interval: all of it is here.
        now += 500ms;
        arrivals.checked(true, true, now);
        QVERIFY(!arrivals.behind());
        arrivals.received(total += 10, false, now + 1s);
        QCOMPARE(arrivals.arrival(total), now + 1s);
    }

    void steadyRequestsDoNotKeepAnOldPause_data() {
        QTest::addColumn<bool>("full");
        QTest::addColumn<bool>("empty");
        QTest::addColumn<bool>("reading");
        QTest::newRow("after a late check") << false << true << true;
        QTest::newRow("after a full buffer") << true << true << true;
        QTest::newRow("each check finds more") << false << false << true;
        QTest::newRow("while requests lie unread") << false << true << false;
    }

    // 200 bytes every 250 ms, which never fill the buffer nor leave out an interval.
    void steadyRequestsDoNotKeepAnOldPause() {
        QFETCH(bool, full);
        QFETCH(bool, empty);
        QFETCH(bool, reading);
        const RequestArrivals::Clock::time_point start{1h};
        RequestArrivals arrivals;
        arrivals.fallBehind(start);
        qint64 total = 200;
        auto now = start + (full ? 500ms : 1200ms);
        arrivals.received(total, full, now);
        arrivals.checked(!full, false, now);
        const auto pauseEnd = now;
        const auto catchUp = RequestArrivals::checksToCatchUp * RequestArrivals::checkInterval;
        while (now < pauseEnd + 31500ms) {
            arrivals.received(total += 200, false, now + 250ms);
            now += 500ms;
            arrivals.received(total += 200, false, now);
            arrivals.checked(empty, reading, now);
            const auto arrival = arrivals.arrival(total);
            // What the sender may have held back counts from before the pause, but not for ever.
            if (now <= pauseEnd + catchUp)
                QCOMPARE(arrival, start);
            else
                QVERIFY(now - arrival <= RequestArrivals::checkInterval);
        }
        QCOMPARE(arrivals.behind(), !reading);
    }

    void pausesThatComeBackDoNotKeepTheFirst() {
        const RequestArrivals::Clock::time_point start{1h};
        RequestArrivals arrivals;
        arrivals.fallBehind(start);
        auto now = start;
        qint64 total = 0;
        constexpr int rounds = 20;
        for (int round = 0; round < rounds; ++round) {
            const auto beforePause = now;
            now += 1200ms;
            arrivals.received(total += 200, false, now);
            arrivals.checked(true, true, now);
            // Whatever waited through this pause counts from before it.
            QVERIFY(arrivals.arrival(total) <= beforePause);
            for (int check = 0; check < 4; ++check) {
                now += 500ms;
                arrivals.received(total += 200, false, now - 10ms);
                arrivals.checked(true, true, now);
                QVERIFY(arrivals.arrival(total) <= beforePause);
            }
        }
        QVERIFY(arrivals.behind());
        // Ten checks with room take two and a half rounds here.
        QVERIFY(now - arrivals.arrival(total) <= 4 * 3200ms);
    }

    void aLongPauseNeverMakesARequestYounger() {
        const RequestArrivals::Clock::time_point start{1h};
        RequestArrivals arrivals;
        arrivals.fallBehind(start);
        constexpr int count = 10 * RequestArrivals::maximumMarks;
        for (int index = 1; index <= count; ++index) {
            arrivals.received(index, false, start + index * 500ms - 1ms);
            arrivals.checked(true, false, start + index * 500ms);
        }
        auto previous = start;
        for (int index = 1; index <= count; ++index) {
            const auto arrival = arrivals.arrival(index);
            QVERIFY(arrival <= start + (index - 1) * 500ms);
            QVERIFY(arrival >= previous);
            previous = arrival;
        }
        // The last request came just before the end and still counts as new.
        QVERIFY(previous >= start + count * 500ms * 9 / 10);
    }

  private:
    bool connectWindow() {
        link_ = std::make_unique<Link>();
        const QString credential = machine_->base + "/local.token";
        if (!link_->open(machine_->server->fullServerName()) || !writeFile(credential, token) ||
            !QFile::setPermissions(credential, QFileDevice::ReadOwner | QFileDevice::WriteOwner))
            return false;
        qputenv("FAIFOCODE_DAEMON_SOCKET", link_->name().toUtf8());
        qputenv("FAIFOCODE_DAEMON_TOKEN_FILE", credential.toUtf8());
        client_ = std::make_unique<DaemonClient>();
        return QTest::qWaitFor([this] { return client_->isReady(); }, 10'000);
    }

    QString problem_;
    std::unique_ptr<Machine> machine_;
    std::unique_ptr<Link> link_;
    std::unique_ptr<DaemonClient> client_;
};

QTEST_GUILESS_MAIN(UnreadGitCommandsTest)
#include "UnreadGitCommandsTest.moc"
