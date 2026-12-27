// How `git.branches` and `git.worktree.add` find the checkouts of a repository: links written as
// relative paths, and a disk that is slow to answer.
#include "cloud/WorktreeBranches.h"
#include "cloud/WorktreeRepositories.h"
#include "protocol/DaemonProtocol.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QProcess>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QThread>
#include <QUuid>
#include <QtTest>

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>

#ifndef Q_OS_WIN
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

using namespace faifocode::daemon;

namespace {

// Longer than a command takes that nothing holds up, for checks that something does not happen.
constexpr int settleMs = 400;
constexpr quint64 thisWindow = 1;
constexpr quint64 anotherWindow = 2;

bool writeFile(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

bool git(const QString& in, const QStringList& arguments) {
    return QProcess::execute("git", QStringList{"-C", in} + arguments) == 0;
}

QString gitOutput(const QString& in, const QStringList& arguments) {
    QProcess process;
    process.start("git", QStringList{"-C", in} + arguments);
    process.waitForFinished();
    return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
}

QJsonObject request(const QString& type, const QJsonObject& payload) {
    return {{"protocol_version", protocol::currentVersion},
            {"message_id", QUuid::createUuid().toString()},
            {"message_type", type},
            {"sent_at", protocol::timestamp()},
            {"payload", payload}};
}

// A repository, and a worktree of it two folders away that has `topic/linked` out.
struct Repository final {
    Repository() {
        const QString top = QFileInfo(directory.path()).canonicalFilePath();
        root = top + "/repo";
        linked = top + "/trees/deep/linked";
        ready = QDir().mkpath(root) && git(root, {"init", "-q", "-b", "main"}) &&
                git(root, {"config", "user.name", "Test Author"}) &&
                git(root, {"config", "user.email", "test@example.invalid"}) &&
                git(root, {"config", "core.autocrlf", "false"}) &&
                writeFile(root + "/notes.md", "one\n") && git(root, {"add", "notes.md"}) &&
                git(root, {"commit", "-qm", "Initial state"}) &&
                QDir().mkpath(top + "/trees/deep") &&
                git(root, {"worktree", "add", "-q", "-b", "topic/linked", linked});
        administration = root + "/.git/worktrees/linked";
    }

    // As `git worktree add --relative-paths` writes them, which needs Git 2.48.
    bool linkRelatively() const {
        return writeFile(administration + "/gitdir",
                         (QDir(administration).relativeFilePath(linked) + "/.git\n").toUtf8()) &&
               writeFile(
                   linked + "/.git",
                   ("gitdir: " + QDir(linked).relativeFilePath(administration) + "\n").toUtf8());
    }

    QTemporaryDir directory{QDir::tempPath() + "/fc-lookup-XXXXXX"};
    QString root;
    QString linked;
    QString administration;
    bool ready{false};
};

// The daemon's side of a machine window, with both checkouts registered.
struct Machine final {
    explicit Machine(const Repository& repository)
        : journal(repository.directory.filePath("journal.db")) {
        ready = add(repository.root) && add(repository.linked);
    }

    bool add(const QString& path) {
        return host.handleCommand(request("workspace.register", {{"path", path}}), "window")
            .value("ok")
            .toBool();
    }

    // The answer is `answers[name]`, once there is one.
    void send(const QString& name, const QString& type, const QJsonObject& payload,
              const quint64 connection = thisWindow) {
        host.handleCommandDeferred(
            request(type, payload), "window",
            [this, name](const QJsonObject& reply) {
                order.append(name);
                answers.insert(name, reply);
            },
            connection);
    }

    void addWorktree(const QString& branch, const QString& path,
                     const QString& base = "refs/heads/topic/linked",
                     const int timeoutMs = 60'000) {
        send("worktree", "git.worktree.add",
             {{"path", path}, {"branch", branch}, {"base", base}, {"timeout_ms", timeoutMs}});
    }

    void run(const QString& name, const QString& path, const QStringList& arguments,
             const quint64 connection = thisWindow) {
        const QString directory = gitOutput(path, {"rev-parse", "--absolute-git-dir"});
        send(name, "git.run",
             {{"path", path},
              {"arguments",
               QJsonArray::fromStringList(QStringList{"--git-dir", directory, "--work-tree", path} +
                                          arguments)},
              {"timeout_ms", 30'000}},
             connection);
    }

    QString code(const QString& name) const {
        const auto answer = answers.value(name);
        return answer.isEmpty()              ? QStringLiteral("no answer")
               : answer.value("ok").toBool() ? QStringLiteral("ok")
                                             : answer.value("error_code").toString();
    }

    LocalJournal journal;
    CodexAdapter adapter{"/nonexistent/faifocode-test-codex"};
    SessionHost host{&journal, &adapter};
    QStringList order;
    QHash<QString, QJsonObject> answers;
    bool ready{false};
};

const QStringList statusArguments{"status", "--porcelain=v2", "-z", "--branch",
                                  "--untracked-files=all"};

// Holds up the threads that look for a checkout, like a disk that does not answer. If the event
// loop is among them, it is let go after a while so that the test fails instead of hanging.
class SlowDisk final {
  public:
    explicit SlowDisk(SessionHost& host) {
        host.setOwnerCheckoutReadForTest([state = state_, loop = QThread::currentThread()] {
            ++state->reads;
            if (QThread::currentThread() == loop)
                state->onEventLoop = true;
            if (state->open.tryAcquire(1, QThread::currentThread() == loop ? 1'000 : 30'000))
                state->open.release();
        });
    }
    ~SlowDisk() { answer(); }

    void answer() { state_->open.release(); }
    int reads() const { return state_->reads; }
    bool readOnEventLoop() const { return state_->onEventLoop; }

  private:
    struct State final {
        QSemaphore open;
        std::atomic_int reads{0};
        std::atomic_bool onEventLoop{false};
    };
    std::shared_ptr<State> state_{std::make_shared<State>()};
};

#ifndef Q_OS_WIN
// A worktree entry whose file does not answer: reading a pipe waits until its writer closes it.
// Git would wait there too, so the entry is removed before the reader goes on.
class StalledEntry final {
  public:
    explicit StalledEntry(const QString& repository)
        : folder_(repository + "/.git/worktrees/a-stalled"),
          pipe_(QFile::encodeName(folder_ + "/gitdir")) {
        ready = QDir().mkpath(folder_) && ::mkfifo(pipe_.constData(), 0600) == 0;
        // Were it read on the event loop, the test could not go on to fail.
        watchdog_.reset(QThread::create([this] {
            if (!over_.tryAcquire(1, 8'000))
                answer();
        }));
        watchdog_->start();
    }

    ~StalledEntry() {
        over_.release();
        watchdog_->wait();
        answer();
    }

    // Whether something waits for the file by now.
    bool isRead() {
        const std::scoped_lock lock(mutex_);
        // This fails while nothing reads it.
        if (writer_ < 0)
            writer_ = ::open(pipe_.constData(), O_WRONLY | O_NONBLOCK);
        return writer_ >= 0;
    }

    void answer() {
        (void)isRead();
        const std::scoped_lock lock(mutex_);
        QDir(folder_).removeRecursively();
        if (writer_ >= 0)
            ::close(writer_);
        writer_ = -1;
    }

    bool ready{false};

  private:
    QString folder_;
    QByteArray pipe_;
    int writer_{-1};
    std::mutex mutex_;
    QSemaphore over_;
    std::unique_ptr<QThread> watchdog_;
};
#endif

} // namespace

class OwnerWorktreeLookupTest final : public QObject {
    Q_OBJECT

  private slots:
    void relativeLinksLeadToTheirCheckout_data() {
        QTest::addColumn<QString>("links");
        QTest::newRow("absolute") << "absolute";
        QTest::newRow("relative") << "relative";
        QTest::newRow("relative, written by Git") << "git";
    }

    void relativeLinksLeadToTheirCheckout() {
        QFETCH(QString, links);
        Repository repository;
        QVERIFY(repository.ready);
        if (links == "relative")
            QVERIFY(repository.linkRelatively());
        if (links == "git") {
            QVERIFY(git(repository.root, {"worktree", "remove", repository.linked}));
            if (!git(repository.root, {"worktree", "add", "-q", "--relative-paths",
                                       repository.linked, "topic/linked"}))
                QSKIP("This Git cannot write relative links.");
        }
        QCOMPARE(repositoryCheckouts(repository.root),
                 (QStringList{repository.root, repository.linked}));
        QCOMPARE(linkedCheckout(repository.administration), repository.linked);
        QCOMPARE(worktreeGitDirectory(repository.linked), repository.administration);
        QCOMPARE(worktreeRepository(repository.linked), repository.root);
        QCOMPARE(worktreeCommonDirectory(repository.linked), repository.root + "/.git");
        QCOMPARE(checkoutBranch(repository.linked), QString("topic/linked"));
    }

    // An absolute link is not rewritten, nor looked up.
    void absoluteLinksStayAsWritten() {
        Repository repository;
        QVERIFY(repository.ready);
        const QString written = repository.root + "/x/../.git/worktrees/linked";
        QVERIFY(writeFile(repository.linked + "/.git", ("gitdir: " + written + "\n").toUtf8()));
        QCOMPARE(worktreeGitDirectory(repository.linked), written);
    }

#ifndef Q_OS_WIN
    // The system follows a symbolic link before the `..` behind it, so the text alone misleads.
    void relativeLinksAreFollowedFromTheRealFolder() {
        Repository repository;
        QVERIFY(repository.ready);
        QVERIFY(repository.linkRelatively());
        const QString links = repository.directory.filePath("links");
        QVERIFY(QDir().mkpath(links));
        // From the worktree to its repository.
        QVERIFY(QFile::link(repository.linked, links + "/worktree"));
        QCOMPARE(worktreeGitDirectory(links + "/worktree"), repository.administration);
        QCOMPARE(worktreeRepository(links + "/worktree"), repository.root);
        QCOMPARE(checkoutBranch(links + "/worktree"), QString("topic/linked"));
        // From the repository to its worktree, with its Git directory kept elsewhere.
        const QString store = repository.directory.filePath("stores/one/two/git");
        QVERIFY(QDir().mkpath(QFileInfo(store).path()));
        QVERIFY(QDir().rename(repository.root + "/.git", store));
        QVERIFY(QFile::link(store, repository.root + "/.git"));
        const QString real = QFileInfo(store).canonicalFilePath() + "/worktrees/linked";
        QVERIFY(writeFile(real + "/gitdir",
                          (QDir(real).relativeFilePath(repository.linked) + "/.git\n").toUtf8()));
        QCOMPARE(repositoryCheckouts(repository.root),
                 (QStringList{repository.root, repository.linked}));
    }
#endif

    // The phone's list: the repository of a worktree is the same text however its links are
    // written, and what an older daemon saved is put right, also for a worktree that is gone.
    void savedRepositoriesOfRelativeLinksArePutRight_data() {
        QTest::addColumn<bool>("deleted");
        QTest::addColumn<bool>("saved");
        QTest::newRow("there, saved before") << false << true;
        QTest::newRow("deleted, saved before") << true << true;
        QTest::newRow("deleted, never saved") << true << false;
    }

    void savedRepositoriesOfRelativeLinksArePutRight() {
        QFETCH(bool, deleted);
        QFETCH(bool, saved);
        Repository repository;
        QVERIFY(repository.ready);
        QVERIFY(repository.linkRelatively());
        LocalJournal journal(repository.directory.filePath("journal.db"));
        QVERIFY(journal.rememberWorktree(repository.linked));
        QVERIFY(journal.rememberWorktree(repository.root));
        if (saved)
            QVERIFY(journal.rememberWorktreeRepository(repository.linked,
                                                       repository.linked + "/../../../repo"));
        QVERIFY(!deleted || QDir(repository.linked).removeRecursively());
        QCOMPARE(resolveWorktreeRepositories(journal).value(repository.linked), repository.root);
        QCOMPARE(journal.worktreeRepositories().value(repository.linked), repository.root);
    }

    void aSlowDiskDoesNotHoldUpTheEventLoop_data() {
        QTest::addColumn<QString>("type");
        QTest::newRow("branches") << "git.branches";
        QTest::newRow("a new worktree") << "git.worktree.add";
    }

    void aSlowDiskDoesNotHoldUpTheEventLoop() {
        QFETCH(QString, type);
        Repository repository;
        QVERIFY(repository.ready);
        Machine machine(repository);
        QVERIFY(machine.ready);
        SlowDisk disk(machine.host);
        machine.send("asked", type,
                     {{"path", repository.root},
                      {"branch", "topic/new"},
                      {"base", "HEAD"},
                      {"timeout_ms", 60'000}});
        QTRY_COMPARE(disk.reads(), 1);
        machine.run("status", repository.root, statusArguments);
        QTRY_COMPARE_WITH_TIMEOUT(machine.code("status"), QString("ok"), 10'000);
        QVERIFY(machine.add(repository.linked));
        QCOMPARE(machine.code("asked"), QString("no answer"));
        disk.answer();
        QTRY_COMPARE_WITH_TIMEOUT(machine.code("asked"), QString("ok"), 20'000);
        QVERIFY(!disk.readOnEventLoop());
        // A new worktree is looked up again when it is made.
        QCOMPARE(disk.reads(), type == "git.branches" ? 1 : 2);
        if (type == "git.branches")
            QCOMPARE(machine.answers.value("asked").value("local").toArray(),
                     (QJsonArray{"main", "topic/linked"}));
    }

    // The checkout found first took its turn, and was checked against the repositories being
    // removed. Another one behind the same name by then has not.
    void aCheckoutReplacedSinceItWasFoundIsRefused_data() {
        QTest::addColumn<QString>("change");
        QTest::newRow("deleted") << "deleted";
#ifndef Q_OS_WIN
        QTest::newRow("another repository") << "another repository";
#endif
    }

    void aCheckoutReplacedSinceItWasFoundIsRefused() {
        QFETCH(QString, change);
        Repository repository;
        Repository other;
        QVERIFY(repository.ready && other.ready);
        Machine machine(repository);
        QVERIFY(machine.ready);
        QVERIFY(machine.add(other.root));
        QString named = repository.linked;
        if (change == "another repository") {
            named = repository.directory.filePath("named");
            QVERIFY(QFile::link(repository.root, named));
        }
        const auto reads = std::make_shared<std::atomic_int>(0);
        machine.host.setOwnerCheckoutReadForTest([&, reads] {
            if (++*reads != 2)
                return;
            QDir(repository.linked).removeRecursively();
            if (change == "another repository") {
                QFile::remove(named);
                QFile::link(other.root, named);
            }
        });
        machine.addWorktree("topic/new", named, "HEAD");
        QTRY_COMPARE_WITH_TIMEOUT(machine.code("worktree"), QString("invalid_worktree"), 10'000);
        QCOMPARE(reads->load(), 2);
        for (const QString& root : {repository.root, other.root}) {
            QVERIFY(gitOutput(root, {"branch", "--list", "topic/new"}).isEmpty());
            QVERIFY(!QFileInfo::exists(newWorktreePath(root, "topic/new")));
        }
    }

    void aRepositoryBeingRemovedSinceItWasFoundIsLeftAlone() {
        Repository repository;
        QVERIFY(repository.ready);
        Machine machine(repository);
        QVERIFY(machine.ready);
        SlowDisk disk(machine.host);
        machine.addWorktree("topic/new", repository.linked);
        QTRY_COMPARE(disk.reads(), 1);
        disk.answer();
        // The lookup ends while the event loop is busy, which then takes up the removal first.
        QThread::msleep(500);
        machine.send("removal", "workspace.repository.preview",
                     {{"path", repository.root}, {"keep_worktrees", true}});
        QTRY_COMPARE_WITH_TIMEOUT(machine.code("worktree"), QString("repository_busy"), 10'000);
        QTRY_COMPARE_WITH_TIMEOUT(machine.code("removal"), QString("ok"), 10'000);
        QVERIFY(gitOutput(repository.root, {"branch", "--list", "topic/new"}).isEmpty());
    }

    void anUnknownCheckoutIsRefusedAtOnce() {
        Repository repository;
        Repository unknown;
        QVERIFY(repository.ready && unknown.ready);
        Machine machine(repository);
        QVERIFY(machine.ready);
        for (const QString& path :
             {unknown.root, QString("repo"), QString(), repository.root + "/missing"}) {
            for (const char* type : {"git.branches", "git.worktree.add"}) {
                machine.answers.clear();
                machine.send("asked", type,
                             {{"path", path}, {"branch", "topic/new"}, {"base", "HEAD"}});
                QTRY_COMPARE(machine.code("asked"), QString("invalid_worktree"));
            }
        }
        QVERIFY(gitOutput(unknown.root, {"branch", "--list", "topic/new"}).isEmpty());
    }

#ifndef Q_OS_WIN
    // The request names the main checkout; the branch it starts from is out in another one. Which
    // one is only known once every worktree entry was read, and one of them does not answer.
    void aCommitSentWhileTheBaseIsLookedForStaysOut_data() {
        QTest::addColumn<bool>("relative");
        QTest::newRow("absolute links") << false;
        QTest::newRow("relative links") << true;
    }

    void aCommitSentWhileTheBaseIsLookedForStaysOut() {
        QFETCH(bool, relative);
        Repository repository;
        QVERIFY(repository.ready);
        QVERIFY(!relative || repository.linkRelatively());
        const QString before = gitOutput(repository.root, {"rev-parse", "topic/linked"});
        QVERIFY(writeFile(repository.linked + "/notes.md", "two\n"));
        QVERIFY(git(repository.linked, {"add", "notes.md"}));
        Machine machine(repository);
        QVERIFY(machine.ready);
        StalledEntry stalled(repository.root);
        QVERIFY(stalled.ready);

        QElapsedTimer sending;
        sending.start();
        machine.addWorktree("topic/new", repository.root);
        machine.run("commit", repository.linked, {"commit", "-m", "Sent later"});
        machine.run("later status", repository.linked, statusArguments);
        machine.run("status", repository.root, statusArguments);
        QVERIFY2(sending.elapsed() < 5'000, "The event loop waited for the disk.");
        QTRY_VERIFY(stalled.isRead());
        // Reading goes on, but not ahead of the commit it was sent after.
        QTRY_COMPARE_WITH_TIMEOUT(machine.code("status"), QString("ok"), 5'000);
        QTest::qWait(settleMs);
        QCOMPARE(machine.order, QStringList{"status"});
        QCOMPARE(gitOutput(repository.linked, {"rev-parse", "HEAD"}), before);

        stalled.answer();
        for (const char* name : {"worktree", "commit", "later status"})
            QTRY_COMPARE_WITH_TIMEOUT(machine.code(name), QString("ok"), 20'000);
        QVERIFY(machine.order.indexOf("commit") < machine.order.indexOf("later status"));
        QCOMPARE(gitOutput(repository.root, {"rev-parse", "topic/new"}), before);
        QCOMPARE(gitOutput(repository.linked, {"rev-parse", "HEAD^"}), before);
    }

    void aBaseNotFoundInTimeLeavesNoWorktree() {
        Repository repository;
        QVERIFY(repository.ready);
        QVERIFY(writeFile(repository.linked + "/notes.md", "two\n"));
        QVERIFY(git(repository.linked, {"add", "notes.md"}));
        Machine machine(repository);
        QVERIFY(machine.ready);
        StalledEntry stalled(repository.root);
        QVERIFY(stalled.ready);
        // A second is left to find it: the rest is for Git and the answer.
        machine.addWorktree("topic/new", repository.root, "refs/heads/topic/linked",
                            worktreeAdditionMs + 2'000);
        machine.run("commit", repository.linked, {"commit", "-m", "Sent later"});
        QTRY_VERIFY(stalled.isRead());
        QCOMPARE(machine.order, QStringList());
        QTRY_COMPARE_WITH_TIMEOUT(machine.code("worktree"), QString("git_expired"), 4'000);
        // The commit no longer waits for a disk that still does not answer.
        QTRY_COMPARE_WITH_TIMEOUT(machine.code("commit"), QString("ok"), 5'000);
        stalled.answer();
        QTest::qWait(settleMs);
        QVERIFY(gitOutput(repository.root, {"branch", "--list", "topic/new"}).isEmpty());
        QVERIFY(!QFileInfo::exists(newWorktreePath(repository.root, "topic/new")));
        QCOMPARE(gitOutput(repository.root, {"worktree", "list", "--porcelain"}).count("worktree "),
                 2);
    }

    void aWindowThatClosesWhileTheBaseIsLookedForGetsNoWorktree() {
        Repository repository;
        QVERIFY(repository.ready);
        QVERIFY(writeFile(repository.linked + "/notes.md", "two\n"));
        QVERIFY(git(repository.linked, {"add", "notes.md"}));
        Machine machine(repository);
        QVERIFY(machine.ready);
        StalledEntry stalled(repository.root);
        QVERIFY(stalled.ready);
        machine.addWorktree("topic/new", repository.root);
        machine.run("commit", repository.linked, {"commit", "-m", "Another window's"},
                    anotherWindow);
        QTRY_VERIFY(stalled.isRead());
        machine.host.connectionClosed(thisWindow);
        QCOMPARE(machine.code("worktree"), QString("git_cancelled"));
        QTRY_COMPARE_WITH_TIMEOUT(machine.code("commit"), QString("ok"), 5'000);
        stalled.answer();
        QTest::qWait(settleMs);
        QVERIFY(gitOutput(repository.root, {"branch", "--list", "topic/new"}).isEmpty());
        QVERIFY(!QFileInfo::exists(newWorktreePath(repository.root, "topic/new")));
    }

    void aDaemonThatStopsWhileTheBaseIsLookedForMakesNoWorktree() {
        Repository repository;
        QVERIFY(repository.ready);
        // It outlives the machine, but its time starts once the checkouts are registered.
        std::optional<StalledEntry> stalled;
        std::unique_ptr<QThread> disk;
        {
            Machine machine(repository);
            QVERIFY(machine.ready);
            stalled.emplace(repository.root);
            QVERIFY(stalled->ready);
            machine.addWorktree("topic/new", repository.root);
            QTRY_VERIFY(stalled->isRead());
            // Stopping waits for the read, as it does for any command that runs.
            disk.reset(QThread::create([&stalled] {
                QThread::msleep(300);
                stalled->answer();
            }));
            disk->start();
        }
        QVERIFY(disk->wait(10'000));
        QVERIFY(gitOutput(repository.root, {"branch", "--list", "topic/new"}).isEmpty());
        QVERIFY(!QFileInfo::exists(newWorktreePath(repository.root, "topic/new")));
    }
#endif
};

QTEST_GUILESS_MAIN(OwnerWorktreeLookupTest)
#include "OwnerWorktreeLookupTest.moc"
