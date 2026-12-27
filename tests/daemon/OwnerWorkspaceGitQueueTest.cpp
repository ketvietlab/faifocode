#include "workspace/OwnerWorkspaceGitQueue.h"
#include "cloud/WorktreeBranches.h"
#include "runtime/WorktreeAddition.h"
#include "workspace/OwnerWorkspaceGit.h"

#include "ipc/LocalIpcServer.h"
#include "protocol/DaemonProtocol.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"

#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QMutex>
#include <QProcess>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <QUuid>
#include <QtEndian>
#include <QtTest>

#include <algorithm>
#include <limits>
#include <memory>
#include <optional>
#include <utility>

using namespace faifocode::daemon;

namespace {

// Longer than the wait of any request here, for checks that something does not happen.
constexpr int settleMs = 150;

QJsonObject command(const QString& path, const QStringList& arguments) {
    return {{"path", path},
            {"arguments",
             QJsonArray::fromStringList(
                 QStringList{"--git-dir", path + "/.git", "--work-tree", path} + arguments)}};
}

// Sockets of the queue's commands.
constexpr quint64 thisWindow = 1;
constexpr quint64 anotherWindow = 2;

// A queue whose commands run until the test finishes them, by name.
class Rig final {
  public:
    std::unique_ptr<OwnerWorkspaceGitQueue> queue{std::make_unique<OwnerWorkspaceGitQueue>(
        [this] { return registered; },
        [this](const QStringList& roots, const QJsonObject& request,
               const QDeadlineTimer answerBy) {
            const QString name = request.value("name").toString();
            {
                const QMutexLocker lock(&mutex_);
                started_.append(name);
                roots_.insert(name, roots);
                timeLeft_.insert(name, answerBy.remainingTime());
            }
            gate(name)->acquire();
            return QJsonObject{{"ok", true}, {"changed", request.value("changes")}};
        },
        nullptr, [this] { return faifocode::sleepClockNow() + asleep; })};
    // How long the machine has slept so far. Its other clocks did not notice.
    std::chrono::milliseconds asleep{0};
    QStringList registered{"/a", "/b"};
    QHash<QString, QString> answers;

    ~Rig() {
        for (const QString& name : std::as_const(sent_)) {
            finish("find " + name);
            finish(name);
        }
        queue.reset();
    }

    // "read" is a status, "change" a commit.
    void send(const QString& name, const QString& kind, const QString& path = "/a",
              const quint64 connection = thisWindow, const QJsonValue& timeoutMs = 30'000) {
        sent_.append(name);
        const bool change = kind == "change";
        auto request =
            command(path, change ? QStringList{"commit", "-m", name} : QStringList{"status"});
        request.insert("name", name);
        request.insert("changes", change);
        request.insert("timeout_ms", timeoutMs);
        queue->run(connection, request, [this, name](const QJsonObject& reply) {
            answers.insert(name, reply.value("ok").toBool() ? QStringLiteral("ok")
                                                            : reply.value("error_code").toString());
        });
    }

    // A change whose checkout is looked up first, until found() says where it is.
    void sendLocating(const QString& name, const quint64 connection = thisWindow,
                      const QJsonValue& timeoutMs = 30'000, const int locateMs = 10'000) {
        sent_.append(name);
        OwnerWorkspaceGitQueue::Operation operation;
        operation.change = true;
        operation.locateMs = locateMs;
        operation.locate = [this, name] {
            {
                const QMutexLocker lock(&mutex_);
                looked_.append(name);
            }
            gate("find " + name)->acquire();
            const QMutexLocker lock(&mutex_);
            return found_.value(name);
        };
        operation.prepare = [this, name](const OwnerWorkspaceGitQueue::Release&) {
            return [this, name](QDeadlineTimer) {
                {
                    const QMutexLocker lock(&mutex_);
                    started_.append(name);
                }
                gate(name)->acquire();
                return QJsonObject{{"ok", true}};
            };
        };
        queue->run(connection, std::move(operation), timeoutMs,
                   [this, name](const QJsonObject& reply) {
                       answers.insert(name, reply.value("ok").toBool()
                                                ? QStringLiteral("ok")
                                                : reply.value("error_code").toString());
                   });
    }

    void found(const QString& name, const OwnerWorkspaceGitQueue::Located& result) {
        {
            const QMutexLocker lock(&mutex_);
            found_.insert(name, result);
        }
        gate("find " + name)->release();
    }

    // The commands whose checkout is or was looked up.
    QStringList looked() const {
        const QMutexLocker lock(&mutex_);
        return looked_;
    }

    void fillSlots() {
        for (int slot = 0; slot < OwnerWorkspaceGitQueue::maximumRunning; ++slot)
            send(QStringLiteral("slot%1").arg(slot), "read", "/b", anotherWindow);
    }

    void finish(const QString& name) { gate(name)->release(); }

    QStringList started() const {
        const QMutexLocker lock(&mutex_);
        return started_;
    }

    // The checkouts the command was given. The others can start later and be given older ones.
    QStringList roots(const QString& name) const {
        const QMutexLocker lock(&mutex_);
        return roots_.value(name);
    }

    // How long the command had for its answer when it started.
    qint64 timeLeft(const QString& name) const {
        const QMutexLocker lock(&mutex_);
        return timeLeft_.value(name, -1);
    }

  private:
    std::shared_ptr<QSemaphore> gate(const QString& name) {
        const QMutexLocker lock(&mutex_);
        auto& gate = gates_[name];
        if (!gate)
            gate = std::make_shared<QSemaphore>();
        return gate;
    }

    QStringList sent_;
    mutable QMutex mutex_;
    QStringList started_;
    QStringList looked_;
    QHash<QString, OwnerWorkspaceGitQueue::Located> found_;
    QHash<QString, QStringList> roots_;
    QHash<QString, qint64> timeLeft_;
    QHash<QString, std::shared_ptr<QSemaphore>> gates_;
};

#ifndef Q_OS_WIN
bool writeFile(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

// A repository behind a `git` whose reads wait until openGate(), and whose other commands take as
// long as delay() says.
class SlowGit final {
  public:
    SlowGit() : path_(qgetenv("PATH")) {
        root = QFileInfo(directory.path()).canonicalFilePath() + "/repo";
        const QString real = QStandardPaths::findExecutable("git");
        const auto git = [this](const QStringList& arguments) {
            return QProcess::execute("git", QStringList{"-C", root} + arguments) == 0;
        };
        const QString bin = directory.filePath("bin");
        const QString script = bin + "/git";
        ready =
            !real.isEmpty() && QDir().mkpath(root) && QDir().mkpath(bin) && git({"init", "-q"}) &&
            git({"config", "user.name", "Test Author"}) &&
            git({"config", "user.email", "test@example.invalid"}) &&
            writeFile(root + "/notes.md", "one\n") && git({"add", "notes.md"}) &&
            writeFile(script, QStringLiteral("#!/bin/sh\n"
                                             "case \" $* \" in *' status '*|*' list '*)\n"
                                             "  echo waiting >> '%1/reads'\n"
                                             "  while [ ! -e '%1/gate' ]; do sleep 0.02; done\n"
                                             "esac\n"
                                             "for delayed in '%1'/delay-*; do\n"
                                             "  case \" $* \" in *\" ${delayed##*/delay-} \"*)\n"
                                             "    sleep \"$(cat \"$delayed\")\"\n"
                                             "  esac\n"
                                             "done\n"
                                             "exec '%2' \"$@\"\n")
                                  .arg(directory.path(), real)
                                  .toUtf8()) &&
            QFile::setPermissions(script, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                              QFileDevice::ExeOwner);
        qputenv("PATH", bin.toUtf8() + ':' + path_);
    }

    ~SlowGit() {
        openGate();
        qputenv("PATH", path_);
    }

    void openGate() { writeFile(directory.filePath("gate"), "open"); }
    void closeGate() { QFile::remove(directory.filePath("gate")); }

    bool run(const QStringList& arguments) const {
        return QProcess::execute("git", QStringList{"-C", root} + arguments) == 0;
    }

    // What a window sends back with a Discard, from the daemon's own status reply.
    QString revision(const QString& file) {
        openGate();
        const auto reply = runOwnerWorkspaceGit(
            {root},
            command(root, {"status", "--porcelain=v2", "-z", "--branch", "--untracked-files=all"}));
        QFile::remove(directory.filePath("reads"));
        const auto output =
            QByteArray::fromBase64(reply.value("stdout_base64").toString().toLatin1());
        for (const auto& record : output.split('\0')) {
            const auto fields = QString::fromUtf8(record).split(' ');
            if (fields.value(1) == "faifocode.revision" && fields.value(3) == file)
                return fields.value(2);
        }
        return {};
    }

    QByteArray read(const QStringList& arguments) const {
        QProcess git;
        git.start("git", QStringList{"-C", root} + arguments);
        git.waitForFinished();
        return git.readAllStandardOutput().trimmed();
    }

    bool delay(const QString& command, const int seconds) {
        return writeFile(directory.filePath("delay-" + command), QByteArray::number(seconds));
    }

    int waitingReads() const {
        QFile file(directory.filePath("reads"));
        return file.open(QIODevice::ReadOnly) ? int(file.readAll().count('\n')) : 0;
    }

    int commits() const { return read({"rev-list", "--count", "--all"}).toInt(); }
    QByteArray lastMessage() const { return read({"log", "-1", "--format=%s"}); }

    QTemporaryDir directory{QDir::tempPath() + "/fc-git-XXXXXX"};
    QString root;
    bool ready{false};

  private:
    QByteArray path_;
};

QJsonObject request(const QString& type, const QJsonObject& payload) {
    return {{"protocol_version", protocol::currentVersion},
            {"message_id", QUuid::createUuid().toString()},
            {"message_type", type},
            {"sent_at", protocol::timestamp()},
            {"payload", payload}};
}

// A window's socket that can leave what the daemon sends unread.
class SlowWindow final {
  public:
    SlowWindow(const LocalIpcServer& server, const QString& token) {
        socket.setReadBufferSize(1024); // What is not read stays with the daemon.
        socket.connectToServer(server.fullServerName());
        connected = socket.waitForConnected();
        send("daemon.hello", {{"token", token}, {"client_id", "window-1"}});
    }

    void send(const QString& type, const QJsonObject& payload) {
        socket.write(protocol::encodeFrame(request(type, payload)));
    }

    // The answers read so far, the one to daemon.hello first.
    qsizetype read() {
        buffer_ += socket.readAll();
        while (buffer_.size() >= 4) {
            const auto length = qsizetype(qFromBigEndian<quint32>(buffer_.constData()));
            if (buffer_.size() - 4 < length)
                break;
            const auto frame = QJsonDocument::fromJson(buffer_.mid(4, length)).object();
            if (frame.contains("correlation_id"))
                answers.append(frame.value("payload").toObject());
            buffer_.remove(0, 4 + length);
        }
        return answers.size();
    }

    QLocalSocket socket;
    QList<QJsonObject> answers;
    bool connected{false};

  private:
    QByteArray buffer_;
};

// A file of an Atlas bundle whose answer takes more than half of one frame.
struct LargeBundle final {
    explicit LargeBundle(const QString& root) : path(root + "/shop.ketatlas") {
        ready = QDir().mkpath(path) && writeFile(path + "/large.html", bytes);
    }

    QJsonObject question() const {
        const auto digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
        return {{"path", path},
                {"files", QJsonArray{QJsonObject{{"name", "large.html"},
                                                 {"size", bytes.size()},
                                                 {"sha256", QString::fromLatin1(digest)}}}}};
    }

    QByteArray bytes{QByteArray(500 * 1024, 'a')};
    QString path;
    bool ready{false};
};

const QStringList difference{
    "diff", "--no-ext-diff",     "--no-color", "--submodule=short", "--find-renames",
    "--",   ":(literal)notes.md"};

// The two commands GitService sends together for every refresh of a window.
const QList<QStringList> refreshCommands{
    {"status", "--porcelain=v2", "-z", "--branch", "--untracked-files=all"},
    {"worktree", "list", "--porcelain", "-z"}};
#endif

} // namespace

class OwnerWorkspaceGitQueueTest final : public QObject {
    Q_OBJECT

  private slots:
#ifndef Q_OS_WIN
    // Two windows refreshing take all four slots. The commit that follows used to be refused.
    void aCommitWaitsWhileTwoWindowsRefresh() {
        SlowGit git;
        QVERIFY(git.ready);
        LocalJournal journal(git.directory.filePath("journal.db"));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        QVERIFY(host.handleCommand(request("workspace.register", {{"path", git.root}}), "window-1")
                    .value("ok")
                    .toBool());
        QSignalSpy notices(&host, &SessionHost::noticeReady);

        int refreshed = 0;
        for (const QString window : {"window-1", "window-2"}) {
            for (const auto& arguments : refreshCommands)
                host.handleCommandDeferred(request("git.run", command(git.root, arguments)), window,
                                           [&refreshed](const QJsonObject& reply) {
                                               refreshed += reply.value("ok").toBool() ? 1 : 0;
                                           });
        }
        QTRY_COMPARE(git.waitingReads(), 4);

        QJsonObject committed;
        host.handleCommandDeferred(
            request("git.run", command(git.root, {"commit", "-m", "Save notes"})), "window-1",
            [&committed](const QJsonObject& reply) { committed = reply; });
        QTest::qWait(settleMs);
        QVERIFY2(committed.isEmpty(), qPrintable(committed.value("error_message").toString()));
        QCOMPARE(git.commits(), 0);

        git.openGate();
        QTRY_VERIFY(!committed.isEmpty());
        QVERIFY2(committed.value("ok").toBool(),
                 qPrintable(committed.value("error_message").toString()));
        QCOMPARE(committed.value("exit_code").toInt(-1), 0);
        QCOMPARE(git.commits(), 1);
        QTRY_COMPARE(refreshed, 4);
        QCOMPARE(notices.size(), 1);
        QCOMPARE(notices.first().first().toString(), QString("workspace.git.changed"));
    }

    // Discard, the branch list and a new worktree share the slots, so they wait like a commit.
    void theOwnersOtherGitActionsWaitWhileTwoWindowsRefresh() {
        SlowGit git;
        QVERIFY(git.ready);
        QVERIFY(git.run({"commit", "-qm", "Initial state"}));
        QVERIFY(writeFile(git.root + "/notes.md", "edited\n"));
        const auto revision = git.revision("notes.md");
        QVERIFY(!revision.isEmpty());
        LocalJournal journal(git.directory.filePath("journal.db"));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        QVERIFY(host.handleCommand(request("workspace.register", {{"path", git.root}}), "window-1")
                    .value("ok")
                    .toBool());
        QHash<QString, QJsonObject> answers;
        const auto ask = [&](const QString& type, QJsonObject payload) {
            payload.insert("path", git.root);
            host.handleCommandDeferred(
                request(type, payload), "window-1",
                [&answers, type](const QJsonObject& reply) { answers.insert(type, reply); });
        };
        git.closeGate();
        for (const QString window : {"window-1", "window-2"}) {
            for (const auto& arguments : refreshCommands)
                host.handleCommandDeferred(request("git.run", command(git.root, arguments)), window,
                                           [](const QJsonObject&) {});
        }
        QTRY_COMPARE(git.waitingReads(), 4);
        ask("git.discard", {{"file", "notes.md"}, {"revision", revision}, {"timeout_ms", 30'000}});
        ask("git.branches", {{"timeout_ms", 30'000}});
        ask("git.worktree.add",
            {{"branch", "topic/two"}, {"base", "HEAD"}, {"timeout_ms", 60'000}});
        QTest::qWait(settleMs);
        QVERIFY(answers.isEmpty());

        git.openGate();
        QTRY_COMPARE_WITH_TIMEOUT(answers.size(), 3, 20'000);
        for (const auto& answer : std::as_const(answers))
            QVERIFY2(answer.value("ok").toBool(),
                     qPrintable(answer.value("error_message").toString()));
        QFile notes(git.root + "/notes.md");
        QVERIFY(notes.open(QIODevice::ReadOnly));
        QCOMPARE(notes.readAll(), QByteArray("one\n"));
        QVERIFY(journal.worktreePaths().contains(
            answers.value("git.worktree.add").value("path").toString()));
    }

    // The base is read at once, or a commit sent after the request would be in the new worktree.
    // The commit does not wait for the rest, which can take half a minute.
    void aNewWorktreeLeavesOutTheCommitSentAfterIt_data() {
        QTest::addColumn<bool>("byName");
        QTest::addColumn<bool>("elsewhere");
        QTest::addColumn<QString>("tracking");
        QTest::addColumn<bool>("relative");
        QTest::newRow("HEAD") << false << false << QString() << false;
        QTest::newRow("the branch checked out") << true << false << QString() << false;
        // The request names the main checkout, the commit is made in the branch's own.
        QTest::newRow("a branch checked out in another worktree")
            << true << true << QString() << false;
        // As `git worktree add --relative-paths` links the two.
        QTest::newRow("a branch checked out in a worktree with relative links")
            << true << true << QString() << true;
        // Git has to be given the name, so the commit waits until the worktree is there.
        QTest::newRow("a branch to track") << true << false << "always" << false;
    }

    void aNewWorktreeLeavesOutTheCommitSentAfterIt() {
        QFETCH(bool, byName);
        QFETCH(bool, elsewhere);
        QFETCH(QString, tracking);
        QFETCH(bool, relative);
        SlowGit git;
        QVERIFY(git.ready);
        QVERIFY(git.run({"commit", "-qm", "Initial state"}));
        QVERIFY(tracking.isEmpty() || git.run({"config", "branch.autoSetupMerge", tracking}));
        const auto before = git.read({"rev-parse", "HEAD"});
        const QString tree = elsewhere ? QFileInfo(git.root).path() + "/linked" : git.root;
        QVERIFY(!elsewhere || git.run({"worktree", "add", "-q", "-b", "topic/linked", tree}));
        if (relative) {
            QVERIFY(writeFile(tree + "/.git", "gitdir: ../repo/.git/worktrees/linked\n"));
            QVERIFY(
                writeFile(git.root + "/.git/worktrees/linked/gitdir", "../../../../linked/.git\n"));
        }
        const auto branch = "refs/heads/" + git.read({"-C", tree, "branch", "--show-current"});
        QVERIFY(writeFile(tree + "/notes.md", "two\n"));
        QVERIFY(git.run({"-C", tree, "add", "notes.md"}));
        const auto gitDirectory = git.read({"-C", tree, "rev-parse", "--absolute-git-dir"});
        // Time for the commit to overtake the request, if it could.
        QVERIFY(git.delay("for-each-ref", 1));
        LocalJournal journal(git.directory.filePath("journal.db"));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        for (const QString& path : {git.root, tree})
            QVERIFY(host.handleCommand(request("workspace.register", {{"path", path}}), "window-1")
                        .value("ok")
                        .toBool());

        // Another worktree is being added, so this one cannot be written yet.
        std::optional<WorktreeAddition> other;
        if (tracking.isEmpty())
            other.emplace(git.root);
        QStringList order;
        QJsonObject added;
        QJsonObject committed;
        host.handleCommandDeferred(
            request("git.worktree.add",
                    {{"path", git.root},
                     {"branch", "topic/new"},
                     {"base", byName ? QString::fromUtf8(branch) : QStringLiteral("HEAD")},
                     {"timeout_ms", 60'000}}),
            "window-1", [&](const QJsonObject& reply) {
                order.append("worktree");
                added = reply;
            });
        const QJsonObject commit{
            {"path", tree},
            {"arguments", QJsonArray{"--git-dir", QString::fromUtf8(gitDirectory), "--work-tree",
                                     tree, "commit", "-m", "Sent later"}},
            {"timeout_ms", 30'000}};
        host.handleCommandDeferred(request("git.run", commit), "window-1",
                                   [&](const QJsonObject& reply) {
                                       order.append("commit");
                                       committed = reply;
                                   });
        QTRY_VERIFY_WITH_TIMEOUT(!committed.isEmpty(), 20'000);
        QVERIFY2(committed.value("ok").toBool(),
                 qPrintable(committed.value("error_message").toString()));
        QCOMPARE(committed.value("exit_code").toInt(-1), 0);
        other.reset();
        QTRY_VERIFY_WITH_TIMEOUT(!added.isEmpty(), 20'000);
        QVERIFY2(added.value("ok").toBool(), qPrintable(added.value("error_message").toString()));
        QCOMPARE(order, tracking.isEmpty() ? (QStringList{"commit", "worktree"})
                                           : (QStringList{"worktree", "commit"}));
        QCOMPARE(git.read({"rev-parse", "refs/heads/topic/new"}), before);
        QCOMPARE(git.read({"-C", tree, "rev-parse", "HEAD^"}), before);
        QCOMPARE(git.read({"config", "--get", "branch.topic/new.merge"}),
                 tracking.isEmpty() ? QByteArray() : branch);
        QCOMPARE(git.read({"config", "--get", "branch.topic/new.faifocode-base"}),
                 byName ? branch : QByteArray("HEAD"));
    }

    // Writing a large checkout takes longer than any other command may.
    void aNewWorktreeMayTakeLongerThanOtherCommands() {
        SlowGit git;
        QVERIFY(git.ready);
        QVERIFY(git.run({"commit", "-qm", "Initial state"}));
        QVERIFY(git.delay("add", ownerWorkspaceGitTimeoutMs / 1'000 + 1));
        const auto added =
            addWorktreeFromRef(git.root, git.root, "topic/slow", "HEAD", QDeadlineTimer(59'000));
        QCOMPARE(added.errorCode, QString());
        QVERIFY(QFileInfo(added.path + "/notes.md").isFile());
    }

    // Recording it follows `git worktree add`, whose reserve does not cover it.
    void aNewWorktreesBaseIsRecordedInTheTimeLeft() {
        QCOMPARE(baseRecordMilliseconds(QDeadlineTimer(QDeadlineTimer::Forever)), 5'000);
        QCOMPARE(baseRecordMilliseconds(QDeadlineTimer(30'000)), 5'000);
        const int some = baseRecordMilliseconds(QDeadlineTimer(7'000));
        QVERIFY2(some > 0 && some <= 3'000, qPrintable(QString::number(some)));
        QCOMPARE(baseRecordMilliseconds(QDeadlineTimer(4'000)), 0);
        QCOMPARE(baseRecordMilliseconds(QDeadlineTimer(0)), 0);

        SlowGit git;
        QVERIFY(git.ready);
        QVERIFY(git.run({"commit", "-qm", "Initial state"}));
        const QString base = QStringLiteral("refs/heads/") +
                             QString::fromUtf8(git.read({"branch", "--show-current"})).trimmed();
        const auto added =
            addWorktreeFromRef(git.root, git.root, "topic/base", base, QDeadlineTimer(59'000));
        QCOMPARE(added.errorCode, QString());
        QCOMPARE(
            QString::fromUtf8(git.read({"config", "--get", "branch.topic/base.faifocode-base"}))
                .trimmed(),
            base);
        // A Git that hangs while recording does not hold the answer.
        QVERIFY(git.delay("config", 20));
        QElapsedTimer waited;
        waited.start();
        const auto unrecorded = addWorktreeFromRef(git.root, git.root, "topic/unrecorded", base,
                                                   QDeadlineTimer(59'000));
        QCOMPARE(unrecorded.errorCode, QString());
        QVERIFY(QFileInfo(unrecorded.path).isDir());
        QVERIFY2(waited.elapsed() < 15'000, qPrintable(QString::number(waited.elapsed())));
    }

    // It is never still being written when the client gives up.
    void aNewWorktreeStartsOnlyWithItsWholeTimeLeft() {
        SlowGit git;
        QVERIFY(git.ready);
        QVERIFY(git.run({"commit", "-qm", "Initial state"}));
        const auto late = addWorktreeFromRef(git.root, git.root, "topic/late", "HEAD",
                                             QDeadlineTimer(worktreeAdditionMs - 1));
        QCOMPARE(late.errorCode, QString("git_expired"));
        {
            // Another worktree is being added to this repository.
            const WorktreeAddition other(git.root);
            QElapsedTimer waited;
            waited.start();
            QJsonObject answer;
            const auto thread = std::unique_ptr<QThread>(QThread::create([&] {
                const auto held = addWorktreeFromRef(git.root, git.root, "topic/held", "HEAD",
                                                     QDeadlineTimer(worktreeAdditionMs + 1'000));
                answer.insert("error_code", held.errorCode);
            }));
            thread->start();
            QVERIFY(thread->wait(10'000));
            QCOMPARE(answer.value("error_code").toString(), QString("git_expired"));
            QVERIFY(waited.elapsed() < 5'000);
        }
        QVERIFY(git.read({"branch", "--list", "topic/*"}).isEmpty());
        git.openGate();
        QCOMPARE(git.read({"worktree", "list", "--porcelain"}).count("worktree "), 1);
    }

    // A fetch of the daemon holds the repository for up to 20 s.
    void aNewWorktreeWaitsForAFetchOnlyInItsTime_data() {
        QTest::addColumn<bool>("endsInTime");
        QTest::newRow("a fetch that ends in time") << true;
        QTest::newRow("a fetch that takes too long") << false;
    }

    void aNewWorktreeWaitsForAFetchOnlyInItsTime() {
        QFETCH(bool, endsInTime);
        SlowGit git;
        QVERIFY(git.ready);
        QVERIFY(git.run({"commit", "-qm", "Initial state"}));
        const QString target = newWorktreePath(git.root, "topic/fetched");
        std::optional<RepositoryWrite> fetch(std::in_place, git.root);
        QSemaphore baseRead;
        AddedWorktree added;
        const auto thread = std::unique_ptr<QThread>(QThread::create([&] {
            added = addWorktreeFromRef(
                git.root, git.root, "topic/fetched", "HEAD",
                QDeadlineTimer(worktreeAdditionMs + (endsInTime ? 25'000 : 1'000)),
                [&baseRead] { baseRead.release(); });
        }));
        thread->start();
        // A commit sent meanwhile does not wait for the fetch.
        const bool readFirst = baseRead.tryAcquire(1, 10'000);
        const bool answered = thread->wait(endsInTime ? 1'000 : 10'000);
        const bool createdEarly = QFileInfo::exists(target);
        // The thread ends before any check can leave the test.
        fetch.reset();
        QVERIFY(thread->wait(60'000));

        QVERIFY(readFirst);
        QCOMPARE(answered, !endsInTime);
        QVERIFY(!createdEarly);
        QCOMPARE(added.errorCode, endsInTime ? QString() : QString("git_expired"));
        QCOMPARE(QFileInfo::exists(target), endsInTime);
        QCOMPARE(git.read({"branch", "--list", "topic/*"}).isEmpty(), !endsInTime);
        git.openGate();
        QCOMPARE(git.read({"worktree", "list", "--porcelain"}).count("worktree "),
                 endsInTime ? 2 : 1);
    }

    void aClosedConnectionTakesItsWaitingCommitWithIt() {
        SlowGit git;
        QVERIFY(git.ready);
        LocalJournal journal(git.directory.filePath("journal.db"));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        QVERIFY(host.handleCommand(request("workspace.register", {{"path", git.root}}), "window-1")
                    .value("ok")
                    .toBool());
        const QString token(40, 'k');
        LocalIpcServer server(&host, git.directory.filePath("ipc.sock"), token.toUtf8());
        QVERIFY2(server.listen(), qPrintable(server.errorString()));

        QLocalSocket socket;
        socket.connectToServer(server.fullServerName());
        QVERIFY(socket.waitForConnected());
        const auto send = [&socket](const QString& type, const QJsonObject& payload) {
            socket.write(protocol::encodeFrame(request(type, payload)));
        };
        send("daemon.hello", {{"token", token}, {"client_id", "window-1"}});
        for (int window = 0; window < 2; ++window) {
            for (const auto& arguments : refreshCommands)
                send("git.run", command(git.root, arguments));
        }
        QTRY_COMPARE(git.waitingReads(), 4);
        // The answer to a later request shows that the daemon has taken the commit.
        send("git.run", command(git.root, {"commit", "-m", "Never answered"}));
        socket.readAll();
        send("workspace.list", {});
        QTRY_VERIFY(socket.bytesAvailable() > 0);

        socket.disconnectFromServer();
        QTRY_COMPARE(server.connectionCount(), 0);
        git.openGate();
        // A command sent afterwards runs, so the queue has moved past the dropped commit.
        QJsonObject status;
        host.handleCommandDeferred(request("git.run", command(git.root, refreshCommands.first())),
                                   "window-2",
                                   [&status](const QJsonObject& reply) { status = reply; });
        QTRY_VERIFY(status.value("ok").toBool());
        QTest::qWait(settleMs);
        QCOMPARE(git.commits(), 0);
    }

    // Atlas answers wait for the window to read, and Git commands wait for a slot. Both go with
    // the connection, and the next window is served.
    void aClosedConnectionTakesItsUnreadAtlasAnswersAndItsCommit() {
        SlowGit git;
        QVERIFY(git.ready);
        const LargeBundle bundle(git.root);
        QVERIFY(bundle.ready);
        LocalJournal journal(git.directory.filePath("journal.db"));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        QVERIFY(host.handleCommand(request("workspace.register", {{"path", git.root}}), "window-1")
                    .value("ok")
                    .toBool());
        const QString token(40, 'k');
        LocalIpcServer server(&host, git.directory.filePath("ipc.sock"), token.toUtf8());
        QVERIFY2(server.listen(), qPrintable(server.errorString()));

        SlowWindow leaving(server, token);
        QVERIFY(leaving.connected);
        for (int window = 0; window < 2; ++window) {
            for (const auto& arguments : refreshCommands)
                leaving.send("git.run", command(git.root, arguments));
        }
        QTRY_COMPARE(git.waitingReads(), 4);
        leaving.send("git.run", command(git.root, {"commit", "-m", "Never answered"}));
        for (int file = 0; file < 8; ++file)
            leaving.send("fs.read_bundle", bundle.question());
        // Time for the Atlas answers to be ready: two fill the socket and six are kept back.
        QTest::qWait(1'000);
        QCOMPARE(server.connectionCount(), 1);

        leaving.socket.abort();
        QTRY_COMPARE(server.connectionCount(), 0);
        git.openGate();
        SlowWindow next(server, token);
        QVERIFY(next.connected);
        next.socket.setReadBufferSize(0);
        next.send("git.run", command(git.root, refreshCommands.first()));
        next.send("fs.read_bundle", bundle.question());
        QTRY_COMPARE(next.read(), 3);
        for (const auto& answer : std::as_const(next.answers))
            QVERIFY(answer.value("ok").toBool());
        QTest::qWait(settleMs);
        QCOMPARE(git.commits(), 0);
    }

    // Over a slow link several large answers are ready before the first is read. The daemon must
    // not take the window for one that stopped reading.
    void aSlowWindowGetsEveryLargeAnswer_data() {
        QTest::addColumn<int>("differences");
        QTest::addColumn<int>("files");
        QTest::addColumn<int>("searches");
        QTest::addColumn<int>("eventBytes");
        QTest::newRow("Atlas alone") << 0 << 4 << 0 << 0;
        QTest::newRow("Git alone") << 4 << 0 << 0 << 0;
        QTest::newRow("Git beside Atlas") << 4 << 4 << 0 << 0;
        QTest::newRow("Git, then searches") << 10 << 0 << 8 << 0;
        QTest::newRow("Git, then a large event") << 10 << 0 << 0 << 1'000'000;
    }
    void aSlowWindowGetsEveryLargeAnswer() {
        QFETCH(int, differences);
        QFETCH(int, files);
        QFETCH(int, searches);
        QFETCH(int, eventBytes);
        SlowGit git;
        QVERIFY(git.ready);
        QVERIFY(writeFile(git.root + "/notes.md", QByteArray(500 * 1024, 'b') + '\n'));
        if (searches > 0)
            QVERIFY(writeFile(git.root + "/found.txt",
                              ("needle " + QByteArray(92, 'x') + '\n').repeated(6'000)));
        const LargeBundle bundle(git.root);
        QVERIFY(bundle.ready);
        LocalJournal journal(git.directory.filePath("journal.db"));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        QVERIFY(host.handleCommand(request("workspace.register", {{"path", git.root}}), "window-1")
                    .value("ok")
                    .toBool());
        const QString token(40, 'k');
        LocalIpcServer server(&host, git.directory.filePath("ipc.sock"), token.toUtf8());
        QVERIFY2(server.listen(), qPrintable(server.errorString()));

        SlowWindow window(server, token);
        QVERIFY(window.connected);
        for (int file = 0; file < files; ++file)
            window.send("fs.read_bundle", bundle.question());
        for (int count = 0; count < differences; ++count)
            window.send("git.run", command(git.root, difference));
        for (int search = 0; search < searches; ++search) {
            const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            window.send(
                "search.start",
                {{"search_id", id}, {"path", git.root}, {"kind", "text"}, {"query", "needle"}});
            window.send("search.next", {{"search_id", id}, {"cursor", 0}});
        }
        QTest::qWait(2'000); // Time for every answer to be ready while none is read.
        if (eventBytes > 0)
            emit host.noticeReady("test.notice", {{"text", QString(eventBytes, 'n')}});
        QCOMPARE(server.connectionCount(), 1);
        window.socket.setReadBufferSize(0);
        QTRY_COMPARE_WITH_TIMEOUT(window.read(), 1 + differences + files + 2 * searches, 20'000);
        int large = 0;
        for (const auto& answer : window.answers.mid(1)) {
            QVERIFY2(answer.value("ok").toBool(),
                     qPrintable(answer.value("error_message").toString()));
            large += QJsonDocument(answer).toJson().size() > 600 * 1024 ? 1 : 0;
        }
        QCOMPARE(large, differences + files);
    }

    void aWindowThatStoppedReadingIsDropped_data() {
        QTest::addColumn<int>("questions");
        QTest::addColumn<bool>("kept");
        QTest::newRow("what may wait") << 32 << true;
        QTest::newRow("more than may wait") << 36 << false;
    }

    // One that reads nothing at all is let go once more than 32 answers wait for it.
    void aWindowThatStoppedReadingIsDropped() {
        QFETCH(int, questions);
        QFETCH(bool, kept);
        SlowGit git;
        QVERIFY(git.ready);
        QVERIFY(writeFile(git.root + "/notes.md", QByteArray(500 * 1024, 'b') + '\n'));
        LocalJournal journal(git.directory.filePath("journal.db"));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        QVERIFY(host.handleCommand(request("workspace.register", {{"path", git.root}}), "window-1")
                    .value("ok")
                    .toBool());
        const QString token(40, 'k');
        LocalIpcServer server(&host, git.directory.filePath("ipc.sock"), token.toUtf8());
        QVERIFY2(server.listen(), qPrintable(server.errorString()));
        SlowWindow window(server, token);
        QVERIFY(window.connected);
        QTRY_COMPARE(server.connectionCount(), 1);
        if (!kept)
            QTest::ignoreMessage(QtWarningMsg, "Dropping a client: 32 answers already wait.");
        for (int count = 0; count < questions; ++count)
            window.send("git.run", command(git.root, difference));
        if (!kept) {
            QTRY_COMPARE_WITH_TIMEOUT(server.connectionCount(), 0, 20'000);
            return;
        }
        QTest::qWait(6'000); // Time for every answer to be ready while none is read.
        QCOMPARE(server.connectionCount(), 1);
        window.socket.setReadBufferSize(0);
        QTRY_COMPARE_WITH_TIMEOUT(window.read(), 1 + questions, 20'000);
    }

    // Files are answered at once. A window that always has more of them on order keeps much
    // unread, and a diff asked for meanwhile must still reach it.
    void aDiffPassesFilesThatKeepComing() {
        SlowGit git;
        QVERIFY(git.ready);
        QVERIFY(writeFile(git.root + "/notes.md", QByteArray(500 * 1024, 'b') + '\n'));
        LocalJournal journal(git.directory.filePath("journal.db"));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        QVERIFY(host.handleCommand(request("workspace.register", {{"path", git.root}}), "window-1")
                    .value("ok")
                    .toBool());
        const QString token(40, 'k');
        LocalIpcServer server(&host, git.directory.filePath("ipc.sock"), token.toUtf8());
        QVERIFY2(server.listen(), qPrintable(server.errorString()));
        SlowWindow window(server, token);
        QVERIFY(window.connected);
        window.socket.setReadBufferSize(64 * 1024);
        QTRY_COMPARE(window.read(), 1);

        const QJsonObject file{{"path", git.root + "/notes.md"}};
        for (int wanted = 0; wanted < 4; ++wanted)
            window.send("fs.read", file);
        window.send("git.run", command(git.root, difference));
        int files = 0;
        bool shown = false;
        QElapsedTimer clock;
        clock.start();
        for (qsizetype seen = 1; !shown && files < 20 && clock.elapsed() < 30'000;) {
            QTest::qWait(20); // About 3 MB/s.
            window.read();
            for (; seen < window.answers.size(); ++seen) {
                const auto answer = window.answers.at(seen);
                QVERIFY2(answer.value("ok").toBool(),
                         qPrintable(answer.value("error_message").toString()));
                shown = shown || answer.contains("stdout_base64");
                if (answer.contains("content_base64")) {
                    ++files;
                    window.send("fs.read", file);
                }
            }
        }
        QVERIFY2(shown, qPrintable(QStringLiteral("%1 files, no diff").arg(files)));
        QVERIFY2(files <= 8, qPrintable(QStringLiteral("after %1 files").arg(files)));
    }

    // A client keeps its id when it reconnects, and its old socket can close after that.
    void aLateCloseSparesTheCommitOfTheNextConnection() {
        SlowGit git;
        QVERIFY(git.ready);
        LocalJournal journal(git.directory.filePath("journal.db"));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        QVERIFY(host.handleCommand(request("workspace.register", {{"path", git.root}}), "window-1")
                    .value("ok")
                    .toBool());
        const QString token(40, 'k');
        LocalIpcServer server(&host, git.directory.filePath("ipc.sock"), token.toUtf8());
        QVERIFY2(server.listen(), qPrintable(server.errorString()));

        QLocalSocket before;
        QLocalSocket after;
        const auto send = [](QLocalSocket& socket, const QString& type,
                             const QJsonObject& payload) {
            socket.write(protocol::encodeFrame(request(type, payload)));
        };
        // The answer to a later request shows that the daemon has taken what came before it.
        const auto taken = [&send](QLocalSocket& socket) {
            QTest::qWait(settleMs);
            socket.readAll();
            send(socket, "workspace.list", {});
            return QTest::qWaitFor([&socket] { return socket.bytesAvailable() > 0; });
        };
        for (QLocalSocket* socket : {&before, &after}) {
            socket->connectToServer(server.fullServerName());
            QVERIFY(socket->waitForConnected());
            send(*socket, "daemon.hello", {{"token", token}, {"client_id", "window-1"}});
        }
        for (int window = 0; window < 2; ++window) {
            for (const auto& arguments : refreshCommands)
                send(before, "git.run", command(git.root, arguments));
        }
        QTRY_COMPARE(git.waitingReads(), 4);
        send(before, "git.run", command(git.root, {"commit", "-m", "Before the reconnect"}));
        QVERIFY(taken(before));
        send(after, "git.run", command(git.root, {"commit", "-m", "After the reconnect"}));
        QVERIFY(taken(after));

        before.disconnectFromServer();
        QTRY_COMPARE(server.connectionCount(), 1);
        git.openGate();
        QTRY_COMPARE(git.commits(), 1);
        QTest::qWait(settleMs);
        QCOMPARE(git.commits(), 1);
        QCOMPARE(git.lastMessage(), QByteArray("After the reconnect"));
    }

    // The daemon looks up the checkout before it commits. When that is slow, the time the client
    // still listens can run out before the commit starts, or while it runs.
    void aSlowCommitNeverRunsAfterTheClientGaveUp_data() {
        QTest::addColumn<QString>("slow");
        QTest::addColumn<int>("seconds");
        QTest::addColumn<int>("timeoutMs");
        QTest::addColumn<QString>("error");
        QTest::newRow("up during the lookup") << "rev-parse" << 3 << 2'500 << "git_timeout";
        QTest::newRow("too little left after the lookup")
            << "rev-parse" << 3 << 8'500 << "git_expired";
        QTest::newRow("up during the commit") << "commit" << 20 << 14'000 << "git_timeout";
        QTest::newRow("enough left") << "rev-parse" << 1 << 30'000 << QString();
    }

    void aSlowCommitNeverRunsAfterTheClientGaveUp() {
        QFETCH(QString, slow);
        QFETCH(int, seconds);
        QFETCH(int, timeoutMs);
        QFETCH(QString, error);
        SlowGit git;
        QVERIFY(git.ready);
        QVERIFY(git.delay(slow, seconds));
        OwnerWorkspaceGitQueue queue([&git] { return QStringList{git.root}; });
        auto commit = command(git.root, {"commit", "-m", "Save notes"});
        commit.insert("timeout_ms", timeoutMs);
        QJsonObject answer;
        qint64 answeredAfter = -1;
        QElapsedTimer sinceSent;
        sinceSent.start();
        queue.run(thisWindow, commit, [&](const QJsonObject& reply) {
            answer = reply;
            answeredAfter = sinceSent.elapsed();
        });
        QTRY_VERIFY_WITH_TIMEOUT(!answer.isEmpty(), 20'000);
        QCOMPARE(answer.value("error_code").toString(), error);
        QVERIFY2(answeredAfter < timeoutMs, qPrintable(QString::number(answeredAfter)));
        // Past the delay, when a commit that was still coming would have run.
        QTest::qWait(int(std::max<qint64>(seconds * 1'000 + 500 - sinceSent.elapsed(), 0)));
        QCOMPARE(git.commits(), error.isEmpty() ? 1 : 0);
    }
#endif

    void commandsOfACheckoutKeepTheirOrderAroundAChange() {
        Rig rig;
        rig.send("before", "read");
        rig.send("stage", "change");
        rig.send("commit", "change");
        rig.send("after", "read");
        // Another window's change to the same checkout would only meet Git's index lock.
        rig.send("their-stage", "change", "/a", anotherWindow);
        rig.send("elsewhere", "change", "/b");
        // A read still running does not hold a change back; a change holds what follows it.
        QTRY_COMPARE(rig.started().size(), 3);
        QTest::qWait(settleMs);
        QCOMPARE(QSet<QString>(rig.started().cbegin(), rig.started().cend()).size(), 3);
        for (const QString name : {"before", "stage", "elsewhere"})
            QVERIFY2(rig.started().contains(name), qPrintable(name));

        QSignalSpy changed(rig.queue.get(), &OwnerWorkspaceGitQueue::changed);
        rig.finish("stage");
        QTRY_COMPARE(rig.started().size(), 4);
        QCOMPARE(rig.started().constLast(), QString("commit"));
        QCOMPARE(rig.answers.value("stage"), QString("ok"));
        QTRY_COMPARE(changed.size(), 1);
        QCOMPARE(changed.first().first().toString(), QString("/a"));
        QTest::qWait(settleMs);
        QCOMPARE(rig.started().size(), 4);

        rig.finish("commit");
        QTRY_COMPARE(rig.started().size(), 6);
        QVERIFY(rig.started().contains("after"));
        QVERIFY(rig.started().contains("their-stage"));
    }

    void aChangeCanLetTheNextStartBeforeItIsDone() {
        // They outlive the rig, which waits for its running commands when it goes.
        QSemaphore read;
        QSemaphore written;
        Rig rig;
        const auto unblock = qScopeGuard([&] {
            read.release();
            written.release();
        });
        OwnerWorkspaceGitQueue::Operation worktree;
        worktree.path = "/a";
        worktree.change = true;
        worktree.prepare = [&](const OwnerWorkspaceGitQueue::Release& release) {
            return [&read, &written, release](QDeadlineTimer) {
                read.acquire();
                release();
                written.acquire();
                return QJsonObject{{"ok", true}};
            };
        };
        bool done = false;
        rig.queue->run(thisWindow, worktree, 60'000, [&done](const QJsonObject&) { done = true; });
        rig.send("commit", "change");
        rig.send("next", "change");
        QTest::qWait(settleMs);
        QCOMPARE(rig.started(), QStringList());
        read.release();
        QTRY_COMPARE(rig.started(), QStringList{"commit"});
        QVERIFY(!done);
        // Its end does not end the hold of the commit that runs by now.
        written.release();
        QTRY_VERIFY(done);
        QTest::qWait(settleMs);
        QCOMPARE(rig.started(), QStringList{"commit"});
        rig.finish("commit");
        QTRY_COMPARE(rig.started(), (QStringList{"commit", "next"}));
    }

    // Which checkout the first change belongs to is not known yet: it can be any.
    void changesWaitWhileTheCheckoutOfOneIsLookedUp() {
        Rig rig;
        rig.sendLocating("worktree");
        rig.send("commit", "change", "/a");
        rig.send("status after the commit", "read", "/a");
        rig.send("commit elsewhere", "change", "/b");
        rig.send("status", "read", "/c");
        QTRY_COMPARE(rig.looked(), QStringList{"worktree"});
        QTRY_COMPARE(rig.started(), QStringList{"status"});
        QTest::qWait(settleMs);
        // A command sent after a change waits for it, although the change itself still waits.
        QCOMPARE(rig.started(), QStringList{"status"});

        // From here on only its own checkout waits for it.
        rig.found("worktree", {"/a/", {}});
        QTRY_COMPARE(rig.started().size(), 3);
        QTest::qWait(settleMs);
        QCOMPARE(QSet<QString>(rig.started().cbegin(), rig.started().cend()),
                 (QSet<QString>{"status", "worktree", "commit elsewhere"}));
        rig.finish("worktree");
        QTRY_COMPARE(rig.started().size(), 4);
        QCOMPARE(rig.started().constLast(), QString("commit"));
        QCOMPARE(rig.answers.value("worktree"), QString("ok"));
        rig.finish("commit");
        QTRY_COMPARE(rig.started().constLast(), QString("status after the commit"));
    }

    void aChangeKeepsItsPlaceWhileItsCheckoutIsLookedUp() {
        Rig rig;
        rig.send("before", "change", "/a");
        rig.sendLocating("first");
        rig.sendLocating("second");
        rig.send("after", "change", "/a");
        // Looking does not wait for the change before it.
        QTRY_COMPARE(rig.looked().size(), 2);
        rig.found("second", {"/a", {}});
        QTest::qWait(settleMs);
        QCOMPARE(rig.started(), QStringList{"before"});
        rig.found("first", {"/a", {}});
        QTest::qWait(settleMs);
        QCOMPARE(rig.started(), QStringList{"before"});
        for (const QString name : {"before", "first", "second"}) {
            QCOMPARE(rig.started().constLast(), name);
            const auto started = rig.started().size();
            rig.finish(name);
            QTRY_COMPARE(rig.started().size(), started + 1);
        }
        QCOMPARE(rig.started().constLast(), QString("after"));
    }

    void lookingForACheckoutTakesASlot() {
        Rig rig;
        rig.fillSlots();
        rig.sendLocating("worktree");
        rig.send("commit", "change", "/a");
        QTRY_COMPARE(rig.started().size(), 4);
        QTest::qWait(settleMs);
        QCOMPARE(rig.looked(), QStringList());
        rig.finish("slot0");
        QTRY_COMPARE(rig.looked(), QStringList{"worktree"});
        rig.finish("slot1");
        QTest::qWait(settleMs);
        QCOMPARE(rig.started().size(), 4);
        rig.found("worktree", {"/a", {}});
        QTRY_COMPARE(rig.started().size(), 5);
        QCOMPARE(rig.started().constLast(), QString("worktree"));
        QVERIFY(rig.looked().size() == 1);
    }

    void aCheckoutNotFoundInTimeEndsTheCommand_data() {
        QTest::addColumn<int>("timeoutMs");
        QTest::addColumn<int>("locateMs");
        QTest::newRow("the lookup's own time") << 30'000 << 300;
        QTest::newRow("the command's time to wait") << 16'300 << 10'000;
    }

    void aCheckoutNotFoundInTimeEndsTheCommand() {
        QFETCH(int, timeoutMs);
        QFETCH(int, locateMs);
        Rig rig;
        rig.sendLocating("worktree", thisWindow, timeoutMs, locateMs);
        rig.send("commit", "change", "/a");
        QTRY_COMPARE(rig.looked(), QStringList{"worktree"});
        QCOMPARE(rig.started(), QStringList());
        QTRY_COMPARE(rig.answers.value("worktree"), QString("git_expired"));
        QTRY_COMPARE(rig.started(), QStringList{"commit"});

        // The disk still holds the thread, and so one of the four slots.
        for (int index = 0; index < 3; ++index)
            rig.send(QStringLiteral("read%1").arg(index), "read", "/b");
        QTRY_COMPARE(rig.started().size(), 3);
        QTest::qWait(settleMs);
        QCOMPARE(rig.started().size(), 3);
        // What it finds in the end only frees the slot.
        rig.send("next", "change", "/a");
        rig.found("worktree", {"/a", {}});
        QTRY_COMPARE(rig.started().size(), 4);
        QTest::qWait(settleMs);
        QCOMPARE(rig.started().size(), 4);
        QVERIFY(!rig.started().contains("worktree"));
        QVERIFY(!rig.started().contains("next"));
        QCOMPARE(rig.answers.size(), 1);
        rig.finish("commit");
        QTRY_VERIFY(rig.started().contains("next"));
    }

    // Found out while the event loop was held up, before its timer could say so.
    void aCheckoutFoundTooLateIsNotUsed() {
        Rig rig;
        rig.sendLocating("worktree", thisWindow, 16'100);
        QTRY_COMPARE(rig.looked(), QStringList{"worktree"});
        rig.found("worktree", {"/a", {}});
        QTest::qSleep(300);
        QTRY_COMPARE(rig.answers.value("worktree"), QString("git_expired"));
        QTest::qWait(settleMs);
        QCOMPARE(rig.started(), QStringList());
    }

    void withoutTimeToWaitNoCheckoutIsLookedUp() {
        Rig rig;
        rig.sendLocating("worktree", thisWindow, 16'000);
        QCOMPARE(rig.answers.value("worktree"), QString("git_expired"));
        rig.send("commit", "change", "/a", thisWindow, 10'000);
        QTRY_COMPARE(rig.started(), QStringList{"commit"});
        QCOMPARE(rig.looked(), QStringList());
    }

    // It would have started at once if its checkout had been known.
    void aFullQueueStillLooksUpACheckoutInAFreeSlot() {
        Rig rig;
        rig.send("commit", "change", "/a");
        for (int index = 0; index < OwnerWorkspaceGitQueue::maximumWaiting; ++index)
            rig.send(QStringLiteral("waiting%1").arg(index), "read", "/a");
        rig.sendLocating("worktree");
        QTRY_COMPARE(rig.looked(), QStringList{"worktree"});
        rig.found("worktree", {"/b", {}});
        QTRY_VERIFY(rig.started().contains("worktree"));
        QVERIFY(rig.answers.isEmpty());
        rig.queue->connectionClosed(thisWindow);
    }

    // Its own checkout may be busy, or it may have none.
    void aRefusalFromTheLookupDoesNotWait() {
        Rig rig;
        rig.send("commit", "change", "/a");
        rig.sendLocating("worktree");
        rig.send("next", "change", "/b");
        rig.found("worktree", {{}, {{"ok", false}, {"error_code", "invalid_worktree"}}});
        QTRY_COMPARE(rig.answers.value("worktree"), QString("invalid_worktree"));
        QTRY_VERIFY(rig.started().contains("next"));
        QVERIFY(!rig.started().contains("worktree"));
        QVERIFY(!rig.answers.contains("commit"));
    }

    void aClosedConnectionEndsItsLookup() {
        Rig rig;
        rig.sendLocating("mine");
        rig.send("theirs", "change", "/a", anotherWindow);
        QTRY_COMPARE(rig.looked(), QStringList{"mine"});
        rig.queue->connectionClosed(thisWindow);
        QCOMPARE(rig.answers.value("mine"), QString("git_cancelled"));
        QTRY_COMPARE(rig.started(), QStringList{"theirs"});
        rig.found("mine", {"/b", {}});
        QTest::qWait(settleMs);
        QCOMPARE(rig.started(), QStringList{"theirs"});
        QCOMPARE(rig.answers.size(), 1);
    }

    void stoppingDropsACommandWhoseCheckoutIsLookedUp() {
        Rig rig;
        rig.sendLocating("worktree");
        QTRY_COMPARE(rig.looked(), QStringList{"worktree"});
        rig.found("worktree", {"/a", {}});
        rig.queue.reset();
        QTest::qWait(settleMs);
        QCOMPARE(rig.started(), QStringList());
        QVERIFY(rig.answers.isEmpty());
    }

    void noMoreThanFourRunAtOnce() {
        Rig rig;
        rig.fillSlots();
        for (int index = 0; index < 4; ++index)
            rig.send(QStringLiteral("next%1").arg(index), "read");
        QTRY_COMPARE(rig.started().size(), 4);
        for (int index = 0; index < 4; ++index) {
            QTest::qWait(20);
            QCOMPARE(rig.started().size(), 4 + index);
            rig.finish(QStringLiteral("slot%1").arg(index));
            QTRY_COMPARE(rig.started().size(), 5 + index);
            QCOMPARE(rig.started().constLast(), QStringLiteral("next%1").arg(index));
        }
    }

    void theWaitEndsBeforeTheClientGivesUp() {
        const auto wait = [](const QJsonObject& request) {
            return OwnerWorkspaceGitQueue::waitMilliseconds(request);
        };
        // The command's own 15 seconds and a second for the answer are set aside.
        QCOMPARE(wait({{"timeout_ms", 30'000}}), 14'000);
        QCOMPARE(wait({{"timeout_ms", 10'000}}), 0);
        QCOMPARE(wait({{"timeout_ms", -5}}), 0);
        QCOMPARE(wait({{"timeout_ms", 1e15}}), 15'000);
        QCOMPARE(wait({{"timeout_ms", std::numeric_limits<qint64>::min()}}), 0);
        QCOMPARE(wait({{"timeout_ms", std::numeric_limits<qint64>::max()}}), 15'000);
        // A new worktree keeps its own, longer time free.
        OwnerWorkspaceGitQueue::Operation worktree;
        worktree.runMs = worktreeAdditionMs;
        QCOMPARE(OwnerWorkspaceGitQueue::waitMilliseconds(worktree, 60'000), 15'000);
        QCOMPARE(OwnerWorkspaceGitQueue::waitMilliseconds(worktree, 45'000), 10'000);
        // An app from before `timeout_ms` listens for 20 seconds.
        QCOMPARE(wait({}), 4'000);
        QCOMPARE(wait({{"timeout_ms", "30000"}}), 4'000);
        QCOMPARE(wait({{"timeout_ms", QJsonValue::Null}}), 4'000);
        QCOMPARE(wait({{"timeout_ms", 17'500.5}}), 1'500);
        QCOMPARE(wait({{"timeout_ms", 1e300}}), 15'000);
    }

    void aCommandThatWaitedTooLongIsRefusedAndNeverRuns() {
        Rig rig;
        rig.fillSlots();
        rig.send("late", "change", "/a", thisWindow, 16'200);
        rig.send("no-time", "change", "/a", thisWindow, 10'000);
        QCOMPARE(rig.answers.value("no-time"), QString("git_busy"));
        QVERIFY(!rig.answers.contains("late"));
        QTRY_COMPARE(rig.answers.value("late"), QString("git_busy"));

        for (int slot = 0; slot < OwnerWorkspaceGitQueue::maximumRunning; ++slot)
            rig.finish(QStringLiteral("slot%1").arg(slot));
        QTRY_COMPARE(rig.answers.size(), 6);
        // With a slot free, a request that has no time to wait still runs.
        rig.send("now", "change", "/a", thisWindow, 10'000);
        QTRY_VERIFY(rig.started().contains("now"));
        // It is told when the client stops listening, less the second for the answer.
        QVERIFY(rig.timeLeft("now") > 0);
        QVERIFY(rig.timeLeft("now") <= 9'000);
        QVERIFY(!rig.started().contains("late"));
        QVERIFY(!rig.started().contains("no-time"));
    }

    // The client has given up, or will before an answer reaches it, so a free slot does not matter.
    void aCommandThatArrivesTooLateNeverRuns_data() {
        QTest::addColumn<QJsonValue>("timeoutMs");
        QTest::newRow("none left") << QJsonValue(0);
        QTest::newRow("overdue") << QJsonValue(-5);
        QTest::newRow("only enough for the answer") << QJsonValue(1'000);
        QTest::newRow("a fraction") << QJsonValue(999.5);
        QTest::newRow("beyond any whole number") << QJsonValue(-1e300);
        // Taking the answer's second from these would overflow.
        QTest::newRow("smallest number") << QJsonValue(std::numeric_limits<qint64>::min());
        QTest::newRow("near the smallest number")
            << QJsonValue(std::numeric_limits<qint64>::min() + 999);
    }

    void aCommandThatArrivesTooLateNeverRuns() {
        QFETCH(QJsonValue, timeoutMs);
        Rig rig;
        rig.send("too-late", "change", "/a", thisWindow, timeoutMs);
        QCOMPARE(rig.answers.value("too-late"), QString("git_expired"));
        rig.send("in-time", "change");
        QTRY_VERIFY(rig.started().contains("in-time"));
        QTest::qWait(settleMs);
        QCOMPARE(rig.started(), QStringList{"in-time"});
    }

    void theLargestTimeoutStillRuns() {
        Rig rig;
        rig.send("patient", "change", "/a", thisWindow, std::numeric_limits<qint64>::max());
        QTRY_VERIFY(rig.started().contains("patient"));
        QVERIFY(rig.timeLeft("patient") > 0);
    }

    void oneCheckoutKeepsItsOrderHoweverItIsWritten_data() {
        QTest::addColumn<QString>("path");
        QTest::newRow("slash at the end") << "/a/";
        QTest::newRow("dot at the end") << "/a/.";
        QTest::newRow("two slashes") << "/a//";
    }

    void oneCheckoutKeepsItsOrderHoweverItIsWritten() {
        QFETCH(QString, path);
        Rig rig;
        QSignalSpy changed(rig.queue.get(), &OwnerWorkspaceGitQueue::changed);
        rig.send("stage", "change", path);
        rig.send("commit", "change", "/a");
        rig.send("after", "read", path);
        QTRY_COMPARE(rig.started().size(), 1);
        QTest::qWait(settleMs);
        QCOMPARE(rig.started(), QStringList{"stage"});
        rig.finish("stage");
        QTRY_COMPARE(rig.started(), (QStringList{"stage", "commit"}));
        QTest::qWait(settleMs);
        QCOMPARE(rig.started().size(), 2);
        rig.finish("commit");
        QTRY_COMPARE(rig.started().size(), 3);
        QTRY_COMPARE(changed.size(), 2);
        QCOMPARE(changed.first().first().toString(), QString("/a"));
    }

    void aCommandWhoseTimeRanOutUnnoticedIsNotStarted() {
        Rig rig;
        rig.fillSlots();
        QTRY_COMPARE(rig.started().size(), 4);
        rig.send("late", "change", "/a", thisWindow, 16'050);
        // The slot comes free and the time runs out while the event loop is held up.
        rig.finish("slot0");
        QTest::qSleep(200);
        QTRY_COMPARE(rig.answers.value("late"), QString("git_busy"));
        QTest::qWait(settleMs);
        QVERIFY(!rig.started().contains("late"));
    }

    // The window counted that time, so it has given up by now.
    void aCommandTheMachineSleptThroughIsNotStarted() {
        Rig rig;
        rig.send("first", "change");
        rig.send("late", "change", "/a", thisWindow, 18'000);
        rig.asleep += std::chrono::seconds(20);
        rig.finish("first");
        QTRY_COMPARE(rig.answers.value("first"), QString("ok"));
        // Only what waited then is refused.
        rig.send("next", "change");
        QTRY_COMPARE(rig.started(), (QStringList{"first", "next"}));
        QTRY_COMPARE(rig.answers.value("late"), QString("git_busy"));
        QCOMPARE(rig.started(), (QStringList{"first", "next"}));
    }

    void aShortSleepLeavesACommandLessTime() {
        Rig rig;
        rig.send("first", "change");
        rig.send("second", "change");
        rig.asleep += std::chrono::seconds(10);
        rig.finish("first");
        QTRY_COMPARE(rig.started(), (QStringList{"first", "second"}));
        QVERIFY(rig.timeLeft("second") > 0);
        QVERIFY(rig.timeLeft("second") <= 19'000);
    }

    void noCheckoutIsLookedUpForACommandTheMachineSleptThrough() {
        Rig rig;
        rig.fillSlots();
        QTRY_COMPARE(rig.started().size(), 4);
        rig.sendLocating("worktree", thisWindow, 18'000);
        rig.asleep += std::chrono::seconds(20);
        rig.finish("slot0");
        QTRY_COMPARE(rig.answers.value("slot0"), QString("ok"));
        QTRY_VERIFY(rig.answers.contains("worktree"));
        QCOMPARE(rig.looked(), QStringList());
        QVERIFY(!rig.started().contains("worktree"));
    }

    void aCheckoutFoundAfterSleepIsNotUsed() {
        Rig rig;
        rig.sendLocating("worktree");
        QTRY_COMPARE(rig.looked(), QStringList{"worktree"});
        rig.asleep += std::chrono::seconds(20);
        rig.found("worktree", {"/a", {}});
        QTRY_COMPARE(rig.answers.value("worktree"), QString("git_expired"));
        QCOMPARE(rig.started(), QStringList());
    }

    void aFullQueueRefusesTheNextCommand() {
        Rig rig;
        rig.fillSlots();
        for (int index = 0; index < OwnerWorkspaceGitQueue::maximumWaiting; ++index)
            rig.send(QStringLiteral("waiting%1").arg(index), "read");
        QVERIFY(rig.answers.isEmpty());
        rig.send("one-more", "change");
        QCOMPARE(rig.answers.size(), 1);
        QCOMPARE(rig.answers.value("one-more"), QString("git_busy"));
        rig.queue->connectionClosed(thisWindow);
    }

    void aClosedConnectionDropsOnlyItsOwnWaitingCommands() {
        Rig rig;
        rig.fillSlots();
        rig.send("mine", "change");
        rig.send("theirs", "change", "/a", anotherWindow);
        rig.queue->connectionClosed(thisWindow);
        QCOMPARE(rig.answers.value("mine"), QString("git_cancelled"));
        rig.finish("slot0");
        QTRY_VERIFY(rig.started().contains("theirs"));
        QVERIFY(!rig.started().contains("mine"));
    }

    void stoppingFinishesWhatRunsAndDropsWhatWaits() {
        Rig rig;
        rig.fillSlots();
        rig.send("waiting", "change");
        QTRY_COMPARE(rig.started().size(), 4);
        for (int slot = 0; slot < OwnerWorkspaceGitQueue::maximumRunning; ++slot)
            rig.finish(QStringLiteral("slot%1").arg(slot));
        rig.queue.reset();
        QTest::qWait(settleMs);
        QCOMPARE(rig.started().size(), 4);
        QVERIFY(rig.answers.isEmpty());
    }

    void theCheckoutIsLookedUpWhenTheCommandStarts() {
        Rig rig;
        rig.fillSlots();
        rig.send("waiting", "read");
        rig.registered = {"/b"};
        rig.finish("slot0");
        QTRY_VERIFY(rig.started().contains("waiting"));
        QCOMPARE(rig.roots("waiting"), QStringList{"/b"});
    }
};

QTEST_GUILESS_MAIN(OwnerWorkspaceGitQueueTest)
#include "OwnerWorkspaceGitQueueTest.moc"
