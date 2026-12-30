#include "workspace/OwnerWorkspaceWatch.h"
#include "../ProcessCpuTime.h"
#include "TestSymlink.h"
#include "core/PathLinks.h"
#include "ipc/LocalIpcServer.h"
#include "protocol/DaemonProtocol.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"
#include "workspace/DirectoryWatcher.h"
#include "workspace/OwnerWorkspaceGit.h"
#include "workspace/PathSteps.h"
#include "workspace/WorktreeDirectories.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <QUuid>
#include <QtEndian>
#include <QtTest>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <utility>
#include <vector>

using namespace faifocode::daemon;

namespace {

constexpr int patience = 20'000;

// Windows may update a folder's times late, which reads as a change. That costs the window one more
// read, so only the others are held to reporting nothing.
#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
constexpr bool reportsOnlyLaterChanges = true;
constexpr bool followsLinksBeforeParent = true;
#else
constexpr bool reportsOnlyLaterChanges = false;
constexpr bool followsLinksBeforeParent = false;
#endif
#if defined(Q_OS_LINUX)
constexpr bool usesInotify = true;
#else
constexpr bool usesInotify = false;
#endif

bool writeFile(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

constexpr int longestQueue = 1'000'000;

// How many events inotify holds before it drops them; 0 where there is no inotify.
int inotifyQueueLength() {
    QFile limit(QStringLiteral("/proc/sys/fs/inotify/max_queued_events"));
    return limit.open(QIODevice::ReadOnly) ? limit.readAll().trimmed().toInt() : 0;
}

// No event loop runs here, so nothing takes events off the queue. Two files in turn: the kernel
// merges equal events that follow each other.
bool overflowQueue(const QString& watched, const int queued) {
    QFile first(watched + "/first.txt");
    QFile second(watched + "/second.txt");
    if (!first.open(QIODevice::WriteOnly | QIODevice::Unbuffered) ||
        !second.open(QIODevice::WriteOnly | QIODevice::Unbuffered))
        return false;
    for (int event = 0; event < queued + 100; ++event)
        if ((event % 2 == 0 ? first : second).write("x") != 1)
            return false;
    return true;
}

// A committed checkout with an ignored folder.
class Checkout final {
  public:
    QTemporaryDir directory{QDir::tempPath() + "/kp-watch-XXXXXX"};
    QString root;

    [[nodiscard]] bool create() {
        root = QFileInfo(directory.path()).canonicalFilePath() + "/repo";
        return QDir().mkpath(root + "/src") && QDir().mkpath(root + "/build/deep") &&
               git({"init", "-q", "-b", "main"}) && git({"config", "user.name", "Test Author"}) &&
               git({"config", "user.email", "test@example.invalid"}) &&
               writeFile(root + "/.gitignore", "build/\n") &&
               writeFile(root + "/src/main.cpp", "int main() {}\n") &&
               writeFile(root + "/build/deep/out.o", "o") && git({"add", "."}) &&
               git({"commit", "-qm", "Initial state"});
    }
    [[nodiscard]] bool git(const QStringList& arguments) const {
        return QProcess::execute("git", QStringList{"-C", root} + arguments) == 0;
    }
};

// Everything the watch reported, merged, and how many notices it took.
class Reports final : public QObject {
  public:
    explicit Reports(OwnerWorkspaceWatch* watch) {
        connect(watch, &OwnerWorkspaceWatch::notice, this,
                [this](const QString& type, const QJsonObject& payload) {
                    if (type == "fs.watch.state") {
                        states.append(payload.value("state").toString());
                        messages.append(payload.value("message").toString());
                        return;
                    }
                    ++count;
                    git = git || payload.value("git").toBool();
                    for (const auto& value : payload.value("directories").toArray())
                        directories.insert(value.toString());
                    for (const auto& value : payload.value("files").toArray())
                        files.insert(value.toString());
                });
    }
    void clear() {
        count = 0;
        git = false;
        directories.clear();
        files.clear();
    }
    int count{0};
    bool git{false};
    QSet<QString> directories;
    QSet<QString> files;
    QStringList states;
    QStringList messages;
};

QJsonObject shown(const QString& root, const QStringList& directories, const QStringList& files,
                  const bool git = true) {
    return {{"path", root},
            {"directories", QJsonArray::fromStringList(directories)},
            {"files", QJsonArray::fromStringList(files)},
            {"git", git}};
}

// Gives the folder link `link` another target. At once where the system can, as `ln -sfn` and
// release scripts do.
bool relink(const QString& target, const QString& link) {
#ifdef Q_OS_WIN
    return faifocode::path_links::removeRecursively(link) &&
           faifocode::test::createFolderLink(target, link).isEmpty();
#else
    const QString next = link + ".next";
    return faifocode::test::createFolderLink(target, next).isEmpty() &&
           ::rename(QFile::encodeName(next).constData(), QFile::encodeName(link).constData()) == 0;
#endif
}

// Every way an entry's path can come to lead elsewhere.
enum class Change {
    BecomesLink,
    BecomesLinkOutside,
    LinkBecomesPlain,
    LinkRetargeted,
    LinkLeaves,
    AncestorMoved,
    AncestorReplaced,
    AncestorBecomesLink,
    AncestorBecomesLinkOutside,
};
// When it happens: before the window reads the entry, between that and its request, or later.
enum class Moment { BeforeRead, BeforeWatch, Watched };

// One open file or shown folder, in a checkout of its own, whose path is changed once.
class PathCase final {
  public:
    PathCase(const QString& base, const bool folder, const Change change, const Moment moment)
        : folder_(folder), change_(change), moment_(moment), outside_(base + "/outside"),
          root(base + "/repo"), entry(root + "/deep/way/entry"), reports(&watch) {
        static const QStringList changes{"becomes a link",
                                         "becomes a link out of the checkout",
                                         "link becomes plain",
                                         "link gets another target",
                                         "link leaves the checkout",
                                         "ancestor moved",
                                         "ancestor replaced",
                                         "ancestor becomes a link",
                                         "ancestor becomes a link out of the checkout"};
        static const QStringList moments{"before the read", "before the watch", "while watched"};
        name =
            QStringLiteral("%1, %2, %3")
                .arg(folder ? "folder" : "file", changes.at(int(change)), moments.at(int(moment)));
    }

    [[nodiscard]] bool happens(const Moment moment) const { return moment_ == moment; }
    [[nodiscard]] bool leaves() const {
        return change_ == Change::BecomesLinkOutside || change_ == Change::LinkLeaves ||
               change_ == Change::AncestorBecomesLinkOutside;
    }
    [[nodiscard]] bool gone() const { return change_ == Change::AncestorMoved; }

    // Empty on success, else why the fixture cannot exist here.
    [[nodiscard]] QString create() {
        for (const QString& place :
             {root + "/first", root + "/second", root + "/spare/way", outside_ + "/way"})
            if (!make(place + "/entry"))
                return QStringLiteral("no fixture");
        if (!QDir().mkpath(root + "/deep/way"))
            return QStringLiteral("no fixture");
        const bool startsAsLink = change_ == Change::LinkBecomesPlain ||
                                  change_ == Change::LinkRetargeted ||
                                  change_ == Change::LinkLeaves;
        old_ = startsAsLink ? root + "/first/entry" : entry;
        if (startsAsLink)
            return link(old_, entry);
        return make(entry) ? QString{} : QStringLiteral("no fixture");
    }
    // As LocalIpcServer does around fs.read and fs.list.
    void read() {
        if (OwnerWorkspaceFiles({root}).resolvedInside(entry).isEmpty() ||
            !QFileInfo::exists(entry))
            return;
        watch.rememberRead(entry, OwnerWorkspaceWatch::entryState(entry));
    }
    [[nodiscard]] bool ask() {
        return watch
            .handle("fs.watch",
                    shown(root, folder_ ? QStringList{entry} : QStringList{},
                          folder_ ? QStringList{} : QStringList{entry}, false),
                    {root})
            .value("ok")
            .toBool();
    }
    [[nodiscard]] bool apply() {
        const QString ancestor = root + "/deep";
        const QString moved = root + "/moved";
        switch (change_) {
        case Change::BecomesLink:
        case Change::LinkRetargeted:
            now_ = root + "/second/entry";
            return drop(entry) && link(now_, entry).isEmpty();
        case Change::BecomesLinkOutside:
        case Change::LinkLeaves:
            now_ = outside_ + "/way/entry";
            return drop(entry) && link(now_, entry).isEmpty();
        case Change::LinkBecomesPlain:
            now_ = entry;
            return drop(entry) && make(entry);
        case Change::AncestorMoved:
            old_ = moved + "/way/entry";
            now_.clear();
            return QDir().rename(ancestor, moved);
        case Change::AncestorReplaced:
            old_ = moved + "/way/entry";
            now_ = entry;
            return QDir().rename(ancestor, moved) && QDir().mkpath(ancestor + "/way") &&
                   make(entry);
        case Change::AncestorBecomesLink:
        case Change::AncestorBecomesLinkOutside: {
            old_ = moved + "/way/entry";
            const QString target = leaves() ? outside_ : root + "/spare";
            now_ = target + "/way/entry";
            return QDir().rename(ancestor, moved) &&
                   faifocode::test::createFolderLink(target, ancestor).isEmpty();
        }
        }
        return false;
    }
    // Puts a plain entry back where the path led out of the checkout or to nothing.
    [[nodiscard]] bool restore() {
        if (change_ == Change::AncestorBecomesLinkOutside &&
            !faifocode::path_links::removeRecursively(root + "/deep"))
            return false;
        if (faifocode::path_links::isLink(entry) && !drop(entry))
            return false;
        now_ = entry;
        return QDir().mkpath(root + "/deep/way") && make(entry);
    }
    // Changes what the path leads to now, or led to before.
    [[nodiscard]] bool writeNow() { return now_.isEmpty() || touch(now_); }
    [[nodiscard]] bool writeOld() { return old_ == entry || touch(old_); }
    [[nodiscard]] bool reported() const {
        return (folder_ ? reports.directories : reports.files).contains(entry);
    }

  private:
    [[nodiscard]] bool make(const QString& path) const {
        const auto parent = path.left(path.lastIndexOf('/'));
        return QDir().mkpath(folder_ ? path : parent) &&
               writeFile(folder_ ? path + "/main.cpp" : path, "1\n");
    }
    [[nodiscard]] bool touch(const QString& path) {
        ++writes_;
        return folder_ ? writeFile(QStringLiteral("%1/new%2.txt").arg(path).arg(writes_), "\n")
                       : writeFile(path, QByteArray(writes_ + 1, '2') + '\n');
    }
    [[nodiscard]] bool drop(const QString& path) const {
        return folder_ ? faifocode::path_links::removeRecursively(path) : QFile::remove(path);
    }
    [[nodiscard]] QString link(const QString& target, const QString& path) const {
        return folder_ ? faifocode::test::createFolderLink(target, path)
                       : faifocode::test::createSymlink(target, path);
    }

    bool folder_;
    Change change_;
    Moment moment_;
    QString outside_;
    // Where the path leads now and where it led before the change.
    QString now_;
    QString old_;
    int writes_{0};

  public:
    QString name;
    QString root;
    QString entry;
    OwnerWorkspaceWatch watch;
    Reports reports;
};

// Waits until nothing is on its way any more.
void waitForQuiet(const Reports& reports) {
    for (int before = -1; before != reports.count;) {
        before = reports.count;
        QTest::qWait(OwnerWorkspaceWatch::longestDelayMs + 500);
    }
}

void settle(Reports& reports) {
    waitForQuiet(reports);
    reports.clear();
}

// Waits until the watch has seen a write in a folder that is watched for Git only; `reports` must
// be clear before the write. macOS holds events back for half a second, longer when it is busy,
// and says only that something in the folder changed. An event that comes after the next request
// would then report everything that request shows.
bool waitForWriteSeen(const Reports& reports) {
#ifdef Q_OS_WIN
    // Nothing reports a write to a file that is not open here, so there is no event to wait for.
    QTest::qWait(OwnerWorkspaceWatch::quietMs * 3);
    return true;
#else
    if (!QTest::qWaitFor([&reports] { return reports.git; }, patience))
        return false;
    // One write can come as two events.
    waitForQuiet(reports);
    return true;
#endif
}

class Client final {
  public:
    explicit Client(const QString& server) {
        socket.connectToServer(server);
        QObject::connect(&socket, &QLocalSocket::readyRead, &socket, [this] {
            buffer.append(socket.readAll());
            while (buffer.size() >= 4) {
                const auto length = qsizetype(qFromBigEndian<quint32>(buffer.constData()));
                if (buffer.size() - 4 < length)
                    break;
                frames.append(QJsonDocument::fromJson(buffer.mid(4, length)).object());
                buffer.remove(0, 4 + length);
            }
        });
    }
    QJsonObject call(const QString& type, const QJsonObject& payload) {
        const auto id = QUuid::createUuid().toString(QUuid::Id128);
        socket.write(protocol::encodeFrame({{"protocol_version", protocol::currentVersion},
                                            {"message_id", id},
                                            {"message_type", type},
                                            {"sent_at", protocol::timestamp()},
                                            {"payload", payload}}));
        QJsonObject reply;
        (void)QTest::qWaitFor(
            [&] {
                for (const auto& frame : frames)
                    if (frame.value("correlation_id").toString() == id)
                        reply = frame.value("payload").toObject();
                return !reply.isEmpty();
            },
            patience);
        return reply;
    }
    [[nodiscard]] int notices(const QString& type) const {
        int count = 0;
        for (const auto& frame : frames)
            count += frame.value("message_type") == type && !frame.contains("correlation_id");
        return count;
    }
    QLocalSocket socket;
    QByteArray buffer;
    QList<QJsonObject> frames;
};

} // namespace

// ADR 0144: what a machine window shows, watched on the machine.
class OwnerWorkspaceWatchTest final : public QObject {
    Q_OBJECT

  private slots:
    void cleanup() {
        DirectoryWatcher::setBudgetForTest(0);
        DirectoryWatcher::setRenewHooksForTest({});
        QCOMPARE(DirectoryWatcher::total(), 0);
    }

    void theScanLeavesOutWhatGitIgnores() {
        Checkout checkout;
        QVERIFY(checkout.create());
        QVERIFY(QDir().mkpath(checkout.root + "/empty/nested"));
        QVERIFY(QDir().mkpath(checkout.root + "/vendor/other/src"));
        QCOMPARE(QProcess::execute("git", {"init", "-q", checkout.root + "/vendor/other"}), 0);
        // Links are left out, whether they stay in the checkout or leave it.
        const QString outside = checkout.directory.filePath("outside");
        QVERIFY(QDir().mkpath(outside + "/deep"));
        QCOMPARE(faifocode::test::createFolderLink(outside, checkout.root + "/vendor/leaving"),
                 QString());
        QCOMPARE(faifocode::test::createFolderLink(checkout.root + "/src",
                                                   checkout.root + "/vendor/staying"),
                 QString());
        const auto found = worktreeDirectories(checkout.root, 100);
        QVERIFY(found.ok);
        QCOMPARE(found.gitDirectory, checkout.root + "/.git");
        auto directories = found.directories;
        directories.sort();
        QCOMPARE(directories, (QStringList{checkout.root, checkout.root + "/empty",
                                           checkout.root + "/empty/nested", checkout.root + "/src",
                                           checkout.root + "/vendor"}));
        const auto limited = worktreeDirectories(checkout.root, 2);
        QVERIFY(limited.ok && limited.tooMany && limited.directories.isEmpty());
        QVERIFY(!worktreeDirectories(checkout.directory.path(), 100).ok);
    }

    void shellChangesReachTheWindow() {
        Checkout checkout;
        QVERIFY(checkout.create());
        const QString root = checkout.root;
        const QString file = root + "/src/main.cpp";
        OwnerWorkspaceWatch watch;
        Reports reports(&watch);
        QVERIFY(watch.handle("fs.watch", shown(root, {root, root + "/src"}, {file}), {root})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(reports.states, QStringList{"watching"}, patience);
        settle(reports);

        QVERIFY(writeFile(root + "/src/new.h", "\n"));
        QTRY_VERIFY_WITH_TIMEOUT(reports.directories.contains(root + "/src"), patience);
        QTRY_VERIFY_WITH_TIMEOUT(reports.git, patience);
        settle(reports);

        // An edit in place, then one that replaces the file, as editors save.
        QVERIFY(writeFile(file, "int main() { return 1; }\n"));
        QTRY_VERIFY_WITH_TIMEOUT(reports.files.contains(file), patience);
        QTRY_VERIFY_WITH_TIMEOUT(reports.git, patience);
        settle(reports);
        QVERIFY(writeFile(root + "/src/.tmp", "int main() { return 2; }\n"));
        QCOMPARE(QProcess::execute("mv", {root + "/src/.tmp", file}), 0);
        QTRY_VERIFY_WITH_TIMEOUT(reports.files.contains(file), patience);
        settle(reports);

        QVERIFY(QFile::rename(root + "/src/new.h", root + "/src/renamed.h"));
        QTRY_VERIFY_WITH_TIMEOUT(reports.directories.contains(root + "/src"), patience);
        settle(reports);

        QVERIFY(checkout.git({"add", "."}));
        QVERIFY(checkout.git({"commit", "-qm", "From a shell"}));
        QTRY_VERIFY_WITH_TIMEOUT(reports.git, patience);
        settle(reports);
        // A branch that leaves the files alone changes only HEAD.
        QVERIFY(checkout.git({"switch", "-qc", "topic"}));
        QTRY_VERIFY_WITH_TIMEOUT(reports.git, patience);
        settle(reports);

        // A folder removed and made again under the same name is watched again.
        QVERIFY(checkout.git({"rm", "-rqf", "src"}));
        QTRY_VERIFY_WITH_TIMEOUT(reports.directories.contains(root), patience);
        QVERIFY(checkout.git({"reset", "-q", "--hard"}));
        QTRY_VERIFY_WITH_TIMEOUT(reports.directories.contains(root + "/src"), patience);
        settle(reports);
        QVERIFY(writeFile(root + "/src/again.h", "\n"));
        QTRY_VERIFY_WITH_TIMEOUT(reports.directories.contains(root + "/src"), patience);
    }

    // Source Control shows files no editor or folder shows.
    void filesThatAreNotShownChangeTheGitStatus() {
#if !defined(Q_OS_LINUX)
        QSKIP("Only the inotify watcher sees writes to files that are not open.");
#endif
        Checkout checkout;
        QVERIFY(checkout.create());
        const QString root = checkout.root;
        OwnerWorkspaceWatch watch;
        Reports reports(&watch);
        QVERIFY(watch.handle("fs.watch", shown(root, {root}, {}), {root}).value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(reports.states, QStringList{"watching"}, patience);
        settle(reports);

        QVERIFY(writeFile(root + "/src/main.cpp", "changed\n"));
        QTRY_VERIFY_WITH_TIMEOUT(reports.git, patience);
        QVERIFY(reports.directories.isEmpty());
        settle(reports);

        // New folders join the watch, at any depth.
        QVERIFY(QDir().mkpath(root + "/a/b/c"));
        QTRY_VERIFY_WITH_TIMEOUT(reports.git, patience);
        settle(reports);
        QVERIFY(writeFile(root + "/a/b/c/file.txt", "\n"));
        QTRY_VERIFY_WITH_TIMEOUT(reports.git, patience);
        settle(reports);

        // A renamed folder is followed under its new name only.
        QVERIFY(QDir().rename(root + "/a", root + "/z"));
        QTRY_VERIFY_WITH_TIMEOUT(reports.git, patience);
        settle(reports);
        QVERIFY(writeFile(root + "/z/b/c/file.txt", "two\n"));
        QTRY_VERIFY_WITH_TIMEOUT(reports.git, patience);
        settle(reports);

        // A build in an ignored folder says nothing.
        QVERIFY(writeFile(root + "/build/deep/out.o", "again"));
        QVERIFY(writeFile(root + "/build/deep/more.o", "more"));
        QTest::qWait(2'000);
        QCOMPARE(reports.count, 0);
    }

    void aBurstIsReportedAFewTimes() {
        Checkout checkout;
        QVERIFY(checkout.create());
        const QString root = checkout.root;
        for (int folder = 0; folder < 60; ++folder) {
            const auto path = QStringLiteral("%1/pkg%2").arg(root).arg(folder);
            QVERIFY(QDir().mkpath(path));
            for (int file = 0; file < 50; ++file)
                QVERIFY(writeFile(QStringLiteral("%1/f%2.txt").arg(path).arg(file), "x\n"));
        }
        QVERIFY(checkout.git({"switch", "-qc", "large"}));
        QVERIFY(checkout.git({"add", "."}));
        QVERIFY(checkout.git({"commit", "-qm", "Many files"}));
        QVERIFY(checkout.git({"switch", "-q", "main"}));

        OwnerWorkspaceWatch watch;
        Reports reports(&watch);
        QVERIFY(watch.handle("fs.watch", shown(root, {root}, {}), {root}).value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(reports.states, QStringList{"watching"}, patience);
        settle(reports);
        const int before = watch.watchedDirectories();
        QElapsedTimer elapsed;
        elapsed.start();
        QVERIFY(checkout.git({"switch", "-q", "large"}));
        QTRY_VERIFY_WITH_TIMEOUT(watch.watchedDirectories() >= before + 60, patience);
        QTest::qWait(OwnerWorkspaceWatch::longestDelayMs + 500);
        QVERIFY(reports.git);
        QCOMPARE(reports.directories, QSet<QString>{root});
        QVERIFY2(reports.count <= 3 + elapsed.elapsed() / OwnerWorkspaceWatch::quietMs / 2,
                 qPrintable(QString::number(reports.count)));
        settle(reports);
        QVERIFY(checkout.git({"switch", "-q", "main"}));
        QTRY_VERIFY_WITH_TIMEOUT(watch.watchedDirectories() == before, patience);
        QCOMPARE(reports.states, QStringList{"watching"});
    }

    // The window's own status and diff must not make it read again.
    // Terminal output and answers share the connection's queue with these notices.
    void aClientThatStoppedReadingGetsOneNotice() {
        Checkout checkout;
        QVERIFY(checkout.create());
        const QString root = checkout.root;
        OwnerWorkspaceWatch watch;
        bool ready = true;
        watch.setReady([&ready] { return ready; });
        Reports reports(&watch);
        QVERIFY(watch.handle("fs.watch", shown(root, {root, root + "/src"}, {}), {root})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(reports.states, QStringList{"watching"}, patience);
        settle(reports);

        ready = false;
        for (int index = 0; index < 5; ++index) {
            QVERIFY(writeFile(root + QStringLiteral("/new%1.txt").arg(index), "\n"));
            QTest::qWait(OwnerWorkspaceWatch::quietMs * 2);
        }
        QVERIFY(writeFile(root + "/src/late.cpp", "\n"));
        QTest::qWait(OwnerWorkspaceWatch::longestDelayMs + 500);
        QCOMPARE(reports.count, 0);

        ready = true;
        QTRY_COMPARE_WITH_TIMEOUT(reports.count, 1, patience);
        QCOMPARE(reports.directories, (QSet<QString>{root, root + "/src"}));
        QVERIFY(reports.git);
        QTest::qWait(OwnerWorkspaceWatch::longestDelayMs + 500);
        QCOMPARE(reports.count, 1);
    }

    void readingTheCheckoutReportsNothing() {
        Checkout checkout;
        QVERIFY(checkout.create());
        const QString root = checkout.root;
        QVERIFY(writeFile(root + "/src/main.cpp", "changed\n"));
        OwnerWorkspaceWatch watch;
        Reports reports(&watch);
        QVERIFY(watch
                    .handle("fs.watch",
                            shown(root, {root, root + "/src"}, {root + "/src/main.cpp"}), {root})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(reports.states, QStringList{"watching"}, patience);
        settle(reports);
        const auto run = [&root](const QStringList& arguments) {
            const auto pin =
                QStringList{"--git-dir", root + "/.git", "--work-tree", root} + arguments;
            return runOwnerWorkspaceGit(
                       {root}, {{"path", root}, {"arguments", QJsonArray::fromStringList(pin)}})
                .value("exit_code")
                .toInt(-1);
        };
        QCOMPARE(run({"status", "--porcelain=v2", "-z", "--branch", "--untracked-files=all"}), 0);
        QCOMPARE(run({"worktree", "list", "--porcelain", "-z"}), 0);
        const auto cpuStart = faifocode::testing::processCpuMilliseconds();
        QVERIFY(cpuStart.has_value());
        QTest::qWait(3'000);
        QCOMPARE(reports.count, 0);
        // Nothing polls: an idle watch costs next to no processor time.
        const auto cpuEnd = faifocode::testing::processCpuMilliseconds();
        QVERIFY(cpuEnd.has_value());
        const double used = *cpuEnd - *cpuStart;
        QVERIFY2(used < 100, qPrintable(QString::number(used)));
        // Its own commit is one change.
        QCOMPARE(run({"add", "--", ":(literal)src/main.cpp"}), 0);
        QCOMPARE(run({"commit", "-m", "From the window"}), 0);
        QTRY_VERIFY_WITH_TIMEOUT(reports.git, patience);
        QTest::qWait(2'000);
        QVERIFY2(reports.count <= 2, qPrintable(QString::number(reports.count)));
    }

    void anExhaustedLimitIsSaid() {
        Checkout checkout;
        QVERIFY(checkout.create());
        const QString root = checkout.root;
        for (int folder = 0; folder < 20; ++folder)
            QVERIFY(QDir().mkpath(QStringLiteral("%1/pkg%2").arg(root).arg(folder)));
        OwnerWorkspaceWatch watch;
        Reports reports(&watch);
        DirectoryWatcher::setBudgetForTest(1);
        const auto refused =
            watch.handle("fs.watch", shown(root, {root, root + "/src"}, {}), {root});
        QCOMPARE(refused.value("error_code").toString(), QString("watch_limit"));
        QVERIFY(refused.value("error_message").toString().contains("Refresh"));
        QCOMPARE(DirectoryWatcher::total(), 0);

        // What the window shows stays watched when only the checkout's other folders do not fit.
        DirectoryWatcher::setBudgetForTest(8);
        QVERIFY(watch.handle("fs.watch", shown(root, {root, root + "/src"}, {}), {root})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(reports.states, QStringList{"limited"}, patience);
        QVERIFY(reports.messages.first().contains("Refresh"));
        QVERIFY(DirectoryWatcher::total() <= 4);
        settle(reports);
        QVERIFY(writeFile(root + "/src/new.h", "\n"));
        QTRY_VERIFY_WITH_TIMEOUT(reports.directories.contains(root + "/src"), patience);
        QVERIFY(checkout.git({"add", "."}));
        QTRY_VERIFY_WITH_TIMEOUT(reports.git, patience);

        QVERIFY(watch.handle("fs.unwatch", {}, {root}).value("ok").toBool());
        QCOMPARE(DirectoryWatcher::total(), 0);
    }

    // The one watch there is goes to the folder on screen, not to the Git directory.
    void theShownFolderComesBeforeTheGitDirectory() {
        Checkout checkout;
        QVERIFY(checkout.create());
        const QString root = checkout.root;
        OwnerWorkspaceWatch watch;
        Reports reports(&watch);
        DirectoryWatcher::setBudgetForTest(1);
        QVERIFY(watch.handle("fs.watch", shown(root, {root}, {}), {root}).value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(reports.states, QStringList{"limited"}, patience);
        QCOMPARE(watch.watchedDirectories(), 1);
        settle(reports);
        QVERIFY(writeFile(root + "/new.txt", "\n"));
        QTRY_VERIFY_WITH_TIMEOUT(reports.directories.contains(root), patience);
        QCOMPARE(reports.states, QStringList{"limited"});
    }

    // The window read an entry, a shell changed it, then the window asked to watch it. Its folder
    // was watched all along, for Git and the Explorer.
    void aChangeJustBeforeAnEntryIsAddedIsReported() {
        Checkout checkout;
        QVERIFY(checkout.create());
        const QString root = checkout.root;
        const QString file = root + "/src/main.cpp";
        OwnerWorkspaceWatch watch;
        Reports reports(&watch);
        const auto ask = [&](const QStringList& directories, const QStringList& files,
                             const bool reread = false) {
            auto request = shown(root, directories, files);
            if (reread)
                request.insert("reread", true);
            return watch.handle("fs.watch", request, {root}).value("ok").toBool();
        };
        QVERIFY(ask({root}, {}));
        QTRY_COMPARE_WITH_TIMEOUT(reports.states, QStringList{"watching"}, patience);
        settle(reports);

        QVERIFY(writeFile(file, "int main() { return 1; }\n"));
        QVERIFY(waitForWriteSeen(reports));
        QVERIFY(reports.files.isEmpty() && reports.directories.isEmpty());
        QVERIFY(ask({root, root + "/src"}, {}));
        QVERIFY(ask({root, root + "/src"}, {file}));
        QTRY_VERIFY_WITH_TIMEOUT(reports.files.contains(file), patience);
        settle(reports);

        // A file moved into place keeps its old modification time.
        QVERIFY(ask({root}, {}));
        const QString prepared = root + "/build/prepared.cpp";
        QVERIFY(writeFile(prepared, "int main() { return 2; }\n"));
        {
            QFile old(prepared);
            QVERIFY(old.open(QIODevice::ReadWrite));
            QVERIFY(old.setFileTime(QDateTime::currentDateTime().addDays(-1),
                                    QFileDevice::FileModificationTime));
        }
        reports.clear();
        QCOMPARE(QProcess::execute("mv", {prepared, file}), 0);
        QVERIFY(waitForWriteSeen(reports));
        reports.clear();
        QVERIFY(ask({root, root + "/src"}, {file}));
        QTRY_VERIFY_WITH_TIMEOUT(reports.files.contains(file), patience);
        QVERIFY(reports.directories.contains(root + "/src"));
        // Asking for the same set again adds nothing.
        settle(reports);
        QVERIFY(writeFile(root + "/src/other.h", "\n"));
        QTRY_VERIFY_WITH_TIMEOUT(reports.directories.contains(root + "/src"), patience);
        settle(reports);
        QVERIFY(ask({root, root + "/src"}, {file}));
        QTest::qWait(OwnerWorkspaceWatch::longestDelayMs);
        QVERIFY(reports.directories.isEmpty() && reports.files.isEmpty());

        // A window that reads everything after the reply is not told to read it twice.
        QVERIFY(watch.handle("fs.unwatch", {}, {root}).value("ok").toBool());
        QVERIFY(writeFile(file, "int main() { return 3; }\n"));
        QTest::qWait(OwnerWorkspaceWatch::quietMs * 3);
        reports.clear();
        QVERIFY(ask({root, root + "/src"}, {file}, true));
        QTest::qWait(OwnerWorkspaceWatch::longestDelayMs * 2);
        if (reportsOnlyLaterChanges)
            QVERIFY(reports.directories.isEmpty() && reports.files.isEmpty());
        reports.clear();
        QVERIFY(writeFile(file, "int main() { return 4; }\n"));
        QTRY_VERIFY_WITH_TIMEOUT(reports.files.contains(file), patience);
    }

    // A checkout or a branch switch goes on making folders while the daemon looks for them.
    void aFolderMadeDuringAScanIsWatched() {
        Checkout checkout;
        QVERIFY(checkout.create());
        const QString root = checkout.root;
        const QString folder = root + "/made";
        const QString inner = folder + "/during/the-scan";
        OwnerWorkspaceWatch watch;
        Reports reports(&watch);
        QVERIFY(watch.handle("fs.watch", shown(root, {root}, {}), {root}).value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(reports.states, QStringList{"watching"}, patience);
        settle(reports);

        // The scan for the new folder starts right before this notice. It ends during the sleep,
        // and its result waits for this thread: nothing watches the new folder yet.
        bool made = false;
        connect(&watch, &OwnerWorkspaceWatch::notice, &reports, [&] {
            if (made || !QFileInfo(folder).isDir())
                return;
            QThread::msleep(1'500);
            made = QDir().mkpath(inner);
        });
        QVERIFY(QDir().mkdir(folder));
        QTRY_VERIFY_WITH_TIMEOUT(made, patience);
        settle(reports);
        QVERIFY(writeFile(inner + "/new.txt", "\n"));
        QTRY_VERIFY_WITH_TIMEOUT(reports.git, patience);
    }

    // The request to watch may arrive long after the read: over a slow connection, or behind
    // other requests.
    void aChangeLongBeforeAnEntryIsWatchedIsReported() {
        Checkout checkout;
        QVERIFY(checkout.create());
        const QString root = checkout.root;
        const QString folder = root + "/src";
        const QString changed = folder + "/main.cpp";
        const QString kept = folder + "/kept.cpp";
        QVERIFY(writeFile(kept, "// kept\n"));
        OwnerWorkspaceWatch watch;
        Reports reports(&watch);
        QVERIFY(watch.handle("fs.watch", shown(root, {root}, {}), {root}).value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(reports.states, QStringList{"watching"}, patience);
        // Older than the coarsest file time, so what was read can be told from what came later.
        QTest::qWait(2'500);
        for (const auto& path : {folder, changed, kept})
            watch.rememberRead(path, OwnerWorkspaceWatch::entryState(path));
        QVERIFY(writeFile(changed, "int main() { return 1; }\n"));
        QTest::qWait(6'000);
        reports.clear();
        QVERIFY(watch.handle("fs.watch", shown(root, {root, folder}, {changed, kept}), {root})
                    .value("ok")
                    .toBool());
        QTRY_VERIFY_WITH_TIMEOUT(reports.files.contains(changed), patience);
        settle(reports);

        // Only what changed is read again: neither the other file nor the folder.
        QVERIFY(watch.handle("fs.watch", shown(root, {root}, {}), {root}).value("ok").toBool());
        for (const auto& path : {folder, changed, kept})
            watch.rememberRead(path, OwnerWorkspaceWatch::entryState(path));
        reports.clear();
        QVERIFY(writeFile(changed, "int main() { return 2; }\n"));
        QVERIFY(waitForWriteSeen(reports));
        reports.clear();
        QVERIFY(watch.handle("fs.watch", shown(root, {root, folder}, {changed, kept}), {root})
                    .value("ok")
                    .toBool());
        QTRY_VERIFY_WITH_TIMEOUT(!reports.files.isEmpty(), patience);
        QTest::qWait(OwnerWorkspaceWatch::longestDelayMs);
        QVERIFY(reports.files.contains(changed));
        if (reportsOnlyLaterChanges) {
            QCOMPARE(reports.files, QSet<QString>{changed});
            QVERIFY(reports.directories.isEmpty());
        }
    }

    // The dropped events include a folder that was replaced, so nothing watches the new one. While
    // the folders are watched again, one inside it is replaced too: those below that one must not
    // stay tied to what moved away.
    void aFolderReplacedWhileWatchesAreRenewedIsFollowed_data() {
        QTest::addColumn<int>("renewed");
        for (int renewed = 1; renewed <= 5; ++renewed)
            QTest::addRow("after %d of 6 folders", renewed) << renewed;
    }
    void aFolderReplacedWhileWatchesAreRenewedIsFollowed() {
#ifndef Q_OS_LINUX
        QSKIP("Only inotify has an event queue that overflows");
#else
        QFETCH(int, renewed);
        const int queued = inotifyQueueLength();
        QVERIFY(queued > 0);
        if (queued > longestQueue)
            QSKIP("This machine's inotify queue is too long to fill");
        QTemporaryDir directory{QDir::tempPath() + "/kp-watch-XXXXXX"};
        const QString root = QFileInfo(directory.path()).canonicalFilePath() + "/repo";
        const QString way = root + "/a/b/c/d/e";
        const QString file = way + "/main.cpp";
        const QStringList levels{root + "/a", root + "/a/b", root + "/a/b/c", root + "/a/b/c/d",
                                 way};
        const QSet<QString> all(levels.cbegin(), levels.cend());
        QVERIFY(QDir().mkpath(way) && writeFile(file, "1\n"));
        OwnerWorkspaceWatch watch;
        Reports reports(&watch);
        QVERIFY(watch.handle("fs.watch", shown(root, levels, {file}, false), {root})
                    .value("ok")
                    .toBool());
        settle(reports);
        const int before = DirectoryWatcher::total();
        QCOMPARE(before, 6);

        int added = 0;
        bool replaced = false;
        DirectoryWatcher::setRenewHooksForTest(
            {// The worst order, so the result does not depend on how a hash happens to list them.
             [](QStringList& paths) {
                 paths.sort();
                 std::reverse(paths.begin(), paths.end());
             },
             [&] {
                 if (added++ == renewed)
                     replaced = QDir().rename(root + "/a/b", root + "/moved") &&
                                QDir().mkpath(way) && writeFile(file, "2\n");
             }});
        QVERIFY(overflowQueue(way, queued));
        QVERIFY(QDir().rename(root + "/a", root + "/dropped") && QDir().mkpath(way) &&
                writeFile(file, "1\n"));
        QTRY_VERIFY_WITH_TIMEOUT(replaced, patience);
        QTRY_VERIFY_WITH_TIMEOUT(reports.files.contains(file), patience);
        settle(reports);
        QCOMPARE(DirectoryWatcher::total(), before);

        QVERIFY(writeFile(file, "a longer line\n"));
        for (const auto& level : levels)
            QVERIFY(writeFile(level + "/new.txt", "\n"));
        (void)QTest::qWaitFor(
            [&] { return reports.files.contains(file) && reports.directories == all; },
            patience / 4);
        QCOMPARE(reports.directories, all);
        QCOMPARE(reports.files, QSet<QString>{file});
        settle(reports);

        for (const auto* const old :
             {"/dropped", "/dropped/b", "/dropped/b/c", "/dropped/b/c/d", "/dropped/b/c/d/e",
              "/moved", "/moved/c", "/moved/c/d", "/moved/c/d/e"})
            QVERIFY(writeFile(root + old + "/old.txt", "\n"));
        QTest::qWait(OwnerWorkspaceWatch::longestDelayMs + 500);
        QCOMPARE(reports.count, 0);
#endif
    }

    // The queue overflows, and what it drops includes a folder replaced by another one.
    void aFolderReplacedDuringAnOverflowIsWatchedAgain() {
#ifndef Q_OS_LINUX
        QSKIP("Only inotify has an event queue that overflows");
#else
        const int queued = inotifyQueueLength();
        QVERIFY(queued > 0);
        if (queued > longestQueue)
            QSKIP("This machine's inotify queue is too long to fill");
        Checkout checkout;
        QVERIFY(checkout.create());
        const QString root = checkout.root;
        const QString file = root + "/src/main.cpp";
        OwnerWorkspaceWatch watch;
        Reports reports(&watch);
        QVERIFY(watch.handle("fs.watch", shown(root, {root, root + "/src"}, {file}), {root})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(reports.states, QStringList{"watching"}, patience);
        settle(reports);
        const int before = DirectoryWatcher::total();

        QVERIFY(overflowQueue(root + "/src", queued));
        QVERIFY(QFile::rename(root + "/src", checkout.directory.filePath("replaced")));
        QVERIFY(QDir().mkpath(root + "/src"));
        QVERIFY(writeFile(file, "int main() { return 1; }\n"));
        QTRY_VERIFY_WITH_TIMEOUT(reports.directories.contains(root + "/src"), patience);
        QTRY_VERIFY_WITH_TIMEOUT(reports.files.contains(file), patience);
        settle(reports);
        QCOMPARE(DirectoryWatcher::total(), before);

        QVERIFY(writeFile(file, "int main() { return 2; }\n"));
        QTRY_VERIFY_WITH_TIMEOUT(reports.files.contains(file), patience);
        settle(reports);
        // The folder that was moved away is no longer watched.
        QVERIFY(writeFile(checkout.directory.filePath("replaced/later.txt"), "\n"));
        QTest::qWait(OwnerWorkspaceWatch::longestDelayMs);
        QCOMPARE(reports.count, 0);
#endif
    }

    void onlyRegisteredCheckoutsAreWatched() {
        Checkout checkout;
        QVERIFY(checkout.create());
        QTemporaryDir outside;
        OwnerWorkspaceWatch watch;
        Reports reports(&watch);
        const auto reply = watch.handle(
            "fs.watch",
            shown(outside.path(), {outside.path(), checkout.root + "/../"}, {"/etc/hosts", "src"}),
            {checkout.root});
        QVERIFY(reply.value("ok").toBool());
        QCOMPARE(reply.value("directories").toInt(-1), 0);
        QCOMPARE(reply.value("files").toInt(-1), 0);
        QCOMPARE(reply.value("git").toBool(true), false);
        QCOMPARE(DirectoryWatcher::total(), 0);
    }

    void linksOutOfTheCheckoutAreNotWatched() {
        Checkout checkout;
        QVERIFY(checkout.create());
        const QString root = checkout.root;
        const QString outside = checkout.directory.filePath("outside");
        QVERIFY(QDir().mkpath(outside));
        QVERIFY(writeFile(outside + "/secret.txt", "1\n"));
        QCOMPARE(faifocode::test::createFolderLink(outside, root + "/leaving"), QString());
        QCOMPARE(faifocode::test::createSymlink(outside + "/secret.txt", root + "/secret.txt"),
                 QString());
        QCOMPARE(faifocode::test::createFolderLink(root + "/src", root + "/staying"), QString());
        OwnerWorkspaceWatch watch;
        Reports reports(&watch);
        // The checkout named as a file would have the folder that holds it watched.
        auto reply =
            watch.handle("fs.watch",
                         shown(root, {root + "/leaving"},
                               {root + "/leaving/secret.txt", root + "/secret.txt", root}, false),
                         {root});
        QVERIFY(reply.value("ok").toBool());
        QCOMPARE(reply.value("directories").toInt(-1), 0);
        QCOMPARE(reply.value("files").toInt(-1), 0);
        // Only the checkout itself, which holds the links and would show them get another target.
        QCOMPARE(DirectoryWatcher::total(), 1);
        settle(reports);
        QVERIFY(writeFile(outside + "/secret.txt", "1\n2\n"));
        QVERIFY(writeFile(outside + "/new.txt", "\n"));
        QTest::qWait(OwnerWorkspaceWatch::longestDelayMs * 2);
        QCOMPARE(reports.count, 0);

        // One that stays in the checkout is watched, and reported by the window's own path.
        reply = watch.handle("fs.watch", shown(root, {root + "/staying"}, {}, false), {root});
        QCOMPARE(reply.value("directories").toInt(-1), 1);
        QCOMPARE(DirectoryWatcher::total(), 2);
        settle(reports);
        QVERIFY(writeFile(root + "/src/new.txt", "\n"));
        QTRY_COMPARE_WITH_TIMEOUT(reports.directories, QSet<QString>{root + "/staying"}, patience);
    }

    void aWatchedFolderReplacedByALinkIsLetGo_data() {
        QTest::addColumn<bool>("overflow");
        QTest::newRow("reported") << false;
        QTest::newRow("dropped by a full queue") << true;
    }

    // The path was inside when the window asked; watching it again must not follow the link.
    void aWatchedFolderReplacedByALinkIsLetGo() {
        QFETCH(bool, overflow);
        const int queued = inotifyQueueLength();
        if (overflow && (queued <= 0 || queued > longestQueue))
            QSKIP("There is no inotify queue here, or it is too long to fill");
        Checkout checkout;
        QVERIFY(checkout.create());
        const QString root = checkout.root;
        const QString file = root + "/src/main.cpp";
        const QString outside = checkout.directory.filePath("outside");
        QVERIFY(QDir().mkpath(outside));
        QVERIFY(writeFile(outside + "/main.cpp", "1\n"));
        OwnerWorkspaceWatch watch;
        Reports reports(&watch);
        QVERIFY(watch.handle("fs.watch", shown(root, {root, root + "/src"}, {file}), {root})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(reports.states, QStringList{"watching"}, patience);
        settle(reports);
        const int before = DirectoryWatcher::total();

        if (overflow)
            QVERIFY(overflowQueue(root + "/src", queued));
        QVERIFY(QFile::rename(root + "/src", checkout.directory.filePath("replaced")));
        QCOMPARE(faifocode::test::createFolderLink(outside, root + "/src"), QString());
        QTRY_VERIFY_WITH_TIMEOUT(reports.directories.contains(root + "/src"), patience);
        QTRY_VERIFY_WITH_TIMEOUT(reports.files.contains(file), patience);
        settle(reports);
        QCOMPARE(DirectoryWatcher::total(), before - 1);
        QVERIFY(writeFile(outside + "/main.cpp", "2\n"));
        QVERIFY(writeFile(outside + "/new.txt", "\n"));
        QTest::qWait(OwnerWorkspaceWatch::longestDelayMs * 2);
        QVERIFY(!reports.files.contains(file));
        QVERIFY(!reports.directories.contains(root + "/src"));

        // A real folder in its place is watched again, without a new request.
        QVERIFY(faifocode::path_links::removeRecursively(root + "/src")); // Only the link.
        QVERIFY(QFileInfo::exists(outside + "/main.cpp"));
        QVERIFY(QDir().mkpath(root + "/src"));
        QTRY_COMPARE_WITH_TIMEOUT(DirectoryWatcher::total(), before, patience);
        settle(reports);
        QVERIFY(writeFile(file, "int main() { return 1; }\n"));
        QTRY_VERIFY_WITH_TIMEOUT(reports.files.contains(file), patience);
        // The file is watched again as well: this changes nothing in the folder's listing.
        settle(reports);
        QVERIFY(writeFile(file, "int main() { return 2; }\n"));
        QTRY_VERIFY_WITH_TIMEOUT(reports.files.contains(file), patience);
    }

    // The link leads to another checkout: neither its files nor its Git state are the window's.
    void aCheckoutReplacedByALinkIsNotWatched() {
        Checkout checkout;
        Checkout other;
        QVERIFY(checkout.create());
        QVERIFY(other.create());
        const QString root = checkout.root;
        QVERIFY(QDir().rename(root, checkout.directory.filePath("replaced")));
        QCOMPARE(faifocode::test::createFolderLink(other.root, root), QString());
        OwnerWorkspaceWatch watch;
        Reports reports(&watch);
        const auto reply = watch.handle(
            "fs.watch", shown(root, {root, root + "/src"}, {root + "/src/main.cpp"}), {root});
        QVERIFY(reply.value("ok").toBool());
        QCOMPARE(reply.value("directories").toInt(-1), 0);
        QCOMPARE(reply.value("files").toInt(-1), 0);
        QCOMPARE(reply.value("git").toBool(true), false);
        QCOMPARE(DirectoryWatcher::total(), 0);
        QVERIFY(faifocode::path_links::removeRecursively(root)); // Only the link.
        QVERIFY(QFileInfo::exists(other.root + "/src/main.cpp"));
    }

    void aWatchedCheckoutReplacedByALinkIsLetGo() {
#ifdef Q_OS_WIN
        QSKIP("Windows does not rename a folder while one below it is watched");
#endif
        Checkout checkout;
        Checkout other;
        QVERIFY(checkout.create());
        QVERIFY(other.create());
        const QString root = checkout.root;
        const QString moved = checkout.directory.filePath("replaced");
        OwnerWorkspaceWatch watch;
        Reports reports(&watch);
        QVERIFY(watch
                    .handle("fs.watch",
                            shown(root, {root, root + "/src"}, {root + "/src/main.cpp"}), {root})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(reports.states, QStringList{"watching"}, patience);
        settle(reports);

        QVERIFY(QFile::rename(root, moved));
        QCOMPARE(faifocode::test::createFolderLink(other.root, root), QString());
        // The window is told that this checkout is no longer covered. Without inotify nothing
        // says so: only the folder above the checkout changed, and that one is not watched.
        if (usesInotify) {
            QTRY_COMPARE_WITH_TIMEOUT(reports.states, (QStringList{"watching", "unavailable"}),
                                      patience);
            QCOMPARE(DirectoryWatcher::total(), 0);
        }
        settle(reports);
        for (const auto& folder : {other.root, moved}) {
            QVERIFY(writeFile(folder + "/src/main.cpp", "2\n"));
            QVERIFY(writeFile(folder + "/new.txt", "\n"));
        }
        QVERIFY(other.git({"add", "."}));
        QVERIFY(other.git({"commit", "-qm", "Outside"}));
        QTest::qWait(OwnerWorkspaceWatch::longestDelayMs * 2);
        QCOMPARE(reports.count, 0);
    }

    // inotify has one watch for a folder, however many names lead to it.
    void aFolderWatchedUnderTwoNamesIsReportedUnderBoth() {
        if (!usesInotify)
            QSKIP("Only inotify reports a folder under each of its names");
        Checkout checkout;
        QVERIFY(checkout.create());
        const QString root = checkout.root;
        const QString kept = root + "/lib";
        const QString replaced = root + "/src";
        QVERIFY(QDir().mkpath(kept));
        QVERIFY(writeFile(kept + "/main.cpp", "1\n"));
        const QSet<QString> files{kept + "/main.cpp", replaced + "/main.cpp"};
        OwnerWorkspaceWatch watch;
        Reports reports(&watch);
        QVERIFY(watch
                    .handle("fs.watch",
                            shown(root, {root, kept, replaced}, QStringList(files.values()), false),
                            {root})
                    .value("ok")
                    .toBool());
        settle(reports);
        const int before = DirectoryWatcher::total();

        QVERIFY(QFile::rename(replaced, checkout.directory.filePath("replaced")));
        QCOMPARE(faifocode::test::createFolderLink(kept, replaced), QString());
        QTRY_VERIFY_WITH_TIMEOUT(reports.directories.contains(replaced), patience);
        // Each write is reported under both names, whichever of them it went through. They lead to
        // one folder now, which is watched once.
        for (const auto& name : {kept, replaced, kept}) {
            settle(reports);
            QCOMPARE(DirectoryWatcher::total(), before - 1);
            QVERIFY(writeFile(name + "/main.cpp", "2\n"));
            QTRY_COMPARE_WITH_TIMEOUT(reports.files, files, patience);
        }

        // Another link in its place leads elsewhere; the folder it led to before stays watched.
        const QString other = root + "/other";
        QVERIFY(QDir().mkpath(other));
        QVERIFY(writeFile(other + "/main.cpp", "1\n"));
        settle(reports);
        QCOMPARE(faifocode::test::createFolderLink(other, root + "/next"), QString());
        QVERIFY(::rename(QFile::encodeName(root + "/next").constData(),
                         QFile::encodeName(replaced).constData()) == 0);
        QTRY_VERIFY_WITH_TIMEOUT(reports.directories.contains(replaced), patience);
        settle(reports);
        QCOMPARE(DirectoryWatcher::total(), before);
        QVERIFY(writeFile(other + "/main.cpp", "2\n"));
        QTRY_COMPARE_WITH_TIMEOUT(reports.files, QSet<QString>{replaced + "/main.cpp"}, patience);
        settle(reports);
        QVERIFY(writeFile(kept + "/main.cpp", "3\n"));
        QTRY_COMPARE_WITH_TIMEOUT(reports.files, QSet<QString>{kept + "/main.cpp"}, patience);

        // Letting go of one name keeps the other.
        QVERIFY(QFile::remove(replaced));
        QCOMPARE(faifocode::test::createFolderLink(kept, replaced), QString());
        QTRY_VERIFY_WITH_TIMEOUT(reports.directories.contains(replaced), patience);
        settle(reports);
        QVERIFY(
            watch.handle("fs.watch", shown(root, {root, kept}, {kept + "/main.cpp"}, false), {root})
                .value("ok")
                .toBool());
        settle(reports);
        QCOMPARE(DirectoryWatcher::total(), before - 1);
        QVERIFY(writeFile(kept + "/main.cpp", "4\n"));
        QTRY_COMPARE_WITH_TIMEOUT(reports.files, QSet<QString>{kept + "/main.cpp"}, patience);
    }

    // The window names the path through the link and asks again only when it shows something else.
    void aLinkGivenAnotherTargetIsFollowed_data() {
        QTest::addColumn<bool>("folderShown");
        QTest::newRow("open file only") << false;
        QTest::newRow("folder in the Explorer") << true;
    }
    void aLinkGivenAnotherTargetIsFollowed() {
        QFETCH(bool, folderShown);
        Checkout checkout;
        QVERIFY(checkout.create());
        const QString root = checkout.root;
        const QString first = root + "/lib";
        const QString second = root + "/other";
        const QString outside = QFileInfo(root).path() + "/outside";
        const QString link = root + "/deep/current";
        for (const auto& folder : {first, second, outside}) {
            QVERIFY(QDir().mkpath(folder));
            QVERIFY(writeFile(folder + "/main.cpp", "1\n"));
        }
        QVERIFY(QDir().mkpath(root + "/deep"));
        QCOMPARE(faifocode::test::createFolderLink(first, link), QString());
        const QString file = link + "/main.cpp";
        OwnerWorkspaceWatch watch;
        Reports reports(&watch);
        // Nothing else has the link's own folder watched.
        QVERIFY(
            watch
                .handle("fs.watch",
                        shown(root, folderShown ? QStringList{link} : QStringList{}, {file}, false),
                        {root})
                .value("ok")
                .toBool());
        settle(reports);
        const int before = DirectoryWatcher::total();
        QByteArray content = "1\n";
        const auto follows = [&](const QString& target) {
            settle(reports);
            content += "2\n";
            if (!writeFile(target + "/main.cpp", content) ||
                !QTest::qWaitFor([&] { return reports.files.contains(file); }, patience))
                return false;
            settle(reports);
            return true;
        };
        const auto ignores = [&](const QString& target) {
            settle(reports);
            content += "3\n";
            if (!writeFile(target + "/main.cpp", content))
                return false;
            QTest::qWait(OwnerWorkspaceWatch::longestDelayMs * 2);
            return reports.count == 0;
        };
        const auto reported = [&] {
            return reports.files.contains(file) &&
                   (!folderShown || reports.directories.contains(link));
        };
        QVERIFY(follows(first));

        QVERIFY(relink(second, link));
        QTRY_VERIFY_WITH_TIMEOUT(reported(), patience);
        QVERIFY(follows(second));
        QVERIFY(ignores(first));
        QCOMPARE(DirectoryWatcher::total(), before);

        // Out of the checkout: said once, and nothing is watched there.
        QVERIFY(relink(outside, link));
        QTRY_VERIFY_WITH_TIMEOUT(reported(), patience);
        QVERIFY(ignores(outside));
        QVERIFY(ignores(second));

        // Removed, and made again later.
        QVERIFY(faifocode::path_links::removeRecursively(link));
        settle(reports);
        QCOMPARE(faifocode::test::createFolderLink(first, link), QString());
        QTRY_VERIFY_WITH_TIMEOUT(reported(), patience);
        QVERIFY(follows(first));
        QVERIFY(ignores(second));

        // A real folder in the link's place.
        QVERIFY(faifocode::path_links::removeRecursively(link));
        QVERIFY(QDir().mkpath(link));
        QVERIFY(writeFile(file, "1\n"));
        QTRY_VERIFY_WITH_TIMEOUT(reported(), patience);
        QVERIFY(follows(link));
        QVERIFY(ignores(first));
    }

    // The link on the way changes after the entry was resolved and before anything is watched, and
    // the entry still leads to the same file.
    void anotherWayToTheSameFileIsFollowed() {
        Checkout checkout;
        QVERIFY(checkout.create());
        const QString root = checkout.root;
        for (const QString folder : {"/lib", "/other", "/first", "/second", "/deep"})
            QVERIFY(QDir().mkpath(root + folder));
        QVERIFY(writeFile(root + "/lib/main.cpp", "1\n"));
        QVERIFY(writeFile(root + "/other/main.cpp", "1\n"));
        const QString current = root + "/deep/current";
        QCOMPARE(faifocode::test::createFolderLink(root + "/lib", root + "/first/way"), QString());
        QCOMPARE(faifocode::test::createFolderLink(root + "/lib", root + "/second/way"), QString());
        QCOMPARE(faifocode::test::createFolderLink(root + "/first/way", current), QString());
        const QString file = current + "/main.cpp";
        OwnerWorkspaceWatch watch;
        Reports reports(&watch);
        bool replaced = false;
        watch.setBeforeArmForTest([&] {
            if (!std::exchange(replaced, true))
                QVERIFY(relink(root + "/second/way", current));
        });
        QVERIFY(
            watch.handle("fs.watch", shown(root, {}, {file}, false), {root}).value("ok").toBool());
        QVERIFY(replaced);
        settle(reports);
        // The folders of the file, of `current` and of the second way, and the checkout that holds
        // them; not the folder of the first.
        QCOMPARE(DirectoryWatcher::total(), 4);
        QVERIFY(relink(root + "/other", root + "/second/way"));
        QTRY_COMPARE_WITH_TIMEOUT(reports.files, QSet<QString>{file}, patience);
        settle(reports);
        QVERIFY(writeFile(root + "/other/main.cpp", "1\n2\n"));
        QTRY_COMPARE_WITH_TIMEOUT(reports.files, QSet<QString>{file}, patience);
    }

    // The window sends its next request between the change of a link and the notice about it.
    void aLinkChangedJustBeforeARequestIsReported_data() {
        QTest::addColumn<bool>("leaves");
        QTest::addColumn<bool>("seen");
        QTest::newRow("out of the checkout, not seen yet") << true << false;
        QTest::newRow("out of the checkout, notice held back") << true << true;
        QTest::newRow("inside the checkout, not seen yet") << false << false;
        QTest::newRow("inside the checkout, notice held back") << false << true;
    }
    void aLinkChangedJustBeforeARequestIsReported() {
        QFETCH(bool, leaves);
        QFETCH(bool, seen);
        Checkout checkout;
        QVERIFY(checkout.create());
        const QString root = checkout.root;
        const QString target = leaves ? QFileInfo(root).path() + "/outside" : root + "/other";
        const QString link = root + "/deep/current";
        for (const auto& folder : {root + "/lib", target}) {
            QVERIFY(QDir().mkpath(folder));
            QVERIFY(writeFile(folder + "/main.cpp", "1\n"));
        }
        QVERIFY(QDir().mkpath(root + "/deep"));
        QCOMPARE(faifocode::test::createFolderLink(root + "/lib", link), QString());
        const QString file = link + "/main.cpp";
        OwnerWorkspaceWatch watch;
        Reports reports(&watch);
        bool ready = true;
        watch.setReady([&] { return ready; });
        QVERIFY(watch.handle("fs.watch", shown(root, {link}, {file}, false), {root})
                    .value("ok")
                    .toBool());
        settle(reports);

        ready = false;
        QVERIFY(relink(target, link));
        // Without this no event loop runs before the request, so the watch has not seen the change.
        if (seen)
            QTest::qWait(OwnerWorkspaceWatch::longestDelayMs * 2);
        QCOMPARE(reports.count, 0);
        QVERIFY(
            watch
                .handle("fs.watch",
                        shown(root, {link, root + "/src"}, {file, root + "/src/main.cpp"}, false),
                        {root})
                .value("ok")
                .toBool());
        ready = true;
        QTRY_VERIFY_WITH_TIMEOUT(reports.files.contains(file) && reports.directories.contains(link),
                                 patience);
        settle(reports);
        // Said once, and what it leads to now is followed only inside the checkout.
        QVERIFY(writeFile(target + "/main.cpp", "1\n2\n"));
        if (leaves) {
            QTest::qWait(OwnerWorkspaceWatch::longestDelayMs * 2);
            QCOMPARE(reports.count, 0);
        } else {
            QTRY_VERIFY_WITH_TIMEOUT(reports.files.contains(file), patience);
        }
    }

    // `..` in a link's target starts from where the link before it leads, not from its own folder.
    void aLinkBeforeAParentFolderIsFollowed() {
        if (!followsLinksBeforeParent)
            QSKIP("Covers how Linux and macOS follow `..` in a link's target");
        Checkout checkout;
        QVERIFY(checkout.create());
        const QString root = checkout.root;
        for (const QString folder : {"/bridge", "/deep", "/one/inner", "/two/inner"})
            QVERIFY(QDir().mkpath(root + folder));
        QVERIFY(writeFile(root + "/one/main.cpp", "1\n"));
        QVERIFY(writeFile(root + "/two/main.cpp", "1\n"));
        const QString middle = root + "/bridge/switch";
        const QString file = root + "/deep/active.cpp";
        QCOMPARE(faifocode::test::createSymlink("../one/inner", middle, true), QString());
        QCOMPARE(faifocode::test::createSymlink("../bridge/switch/../main.cpp", file), QString());
        QCOMPARE(QFileInfo(file).canonicalFilePath(), root + "/one/main.cpp");
        auto steps = pathSteps(file);
        steps.removeIf([](const auto& step) { return !faifocode::path_links::isLink(step); });
        QCOMPARE(steps, QStringList({file, middle}));
        OwnerWorkspaceWatch watch;
        Reports reports(&watch);
        QVERIFY(
            watch.handle("fs.watch", shown(root, {}, {file}, false), {root}).value("ok").toBool());
        settle(reports);
        QVERIFY(relink("../two/inner", middle));
        QTRY_COMPARE_WITH_TIMEOUT(reports.files, QSet<QString>{file}, patience);
        settle(reports);
        QVERIFY(writeFile(root + "/two/main.cpp", "1\n2\n"));
        QTRY_COMPARE_WITH_TIMEOUT(reports.files, QSet<QString>{file}, patience);
        settle(reports);
        QVERIFY(writeFile(root + "/one/main.cpp", "1\n2\n"));
        QTest::qWait(OwnerWorkspaceWatch::longestDelayMs * 2);
        QCOMPARE(reports.count, 0);
    }

    // Every kind of entry, change of its path and moment. All at once, so they share the waits.
    void everyChangeOfAPathIsFollowed() {
        QTemporaryDir directory{QDir::tempPath() + "/kp-watch-XXXXXX"};
        const QString base = QFileInfo(directory.path()).canonicalFilePath();
        std::vector<std::unique_ptr<PathCase>> cases;
        QStringList skipped;
        for (const bool folder : {false, true})
            for (int change = 0; change <= int(Change::AncestorBecomesLinkOutside); ++change)
                for (const auto moment :
                     {Moment::BeforeRead, Moment::BeforeWatch, Moment::Watched}) {
                    auto next = std::make_unique<PathCase>(
                        QStringLiteral("%1/%2").arg(base).arg(cases.size() + skipped.size()),
                        folder, Change(change), moment);
#ifdef Q_OS_WIN
                    // Windows does not rename a folder while one below it is watched.
                    if (moment == Moment::Watched && change >= int(Change::AncestorMoved)) {
                        skipped.append(next->name);
                        continue;
                    }
#endif
                    if (const auto reason = next->create(); !reason.isEmpty()) {
                        skipped.append(next->name + ": " + reason);
                        continue;
                    }
                    cases.push_back(std::move(next));
                }
        if (!skipped.isEmpty())
            qInfo().noquote() << "not covered here:" << skipped.join("; ");
        QStringList failures;
        const auto expect = [&failures](const PathCase& one, const bool ok, const char* what) {
            if (!ok)
                failures.append(one.name + ": " + what);
        };
        const auto waitFor = [&](const auto& done) {
            (void)QTest::qWaitFor([&] { return std::all_of(cases.begin(), cases.end(), done); },
                                  patience / 2);
        };
        const auto settleAll = [&] {
            for (int before = -1, now = 0; before != now;) {
                before = now;
                QTest::qWait(OwnerWorkspaceWatch::longestDelayMs + 500);
                now = 0;
                for (const auto& one : cases)
                    now += one->reports.count;
            }
        };
        const auto clearAll = [&] {
            for (const auto& one : cases)
                one->reports.clear();
        };

        for (const auto& one : cases)
            if (one->happens(Moment::BeforeRead))
                expect(*one, one->apply(), "could not be changed");
        // Older than the coarsest file time, so the states that were read are trusted.
        QTest::qWait(2'500);
        for (const auto& one : cases)
            one->read();
        for (const auto& one : cases)
            if (one->happens(Moment::BeforeWatch))
                expect(*one, one->apply(), "could not be changed");
        for (const auto& one : cases)
            expect(*one, one->ask(), "was refused");
        waitFor(
            [](const auto& one) { return !one->happens(Moment::BeforeWatch) || one->reported(); });
        settleAll();
        for (const auto& one : cases) {
            if (one->happens(Moment::BeforeWatch))
                expect(*one, one->reported() && one->reports.count == 1,
                       "is not reported once after the request");
            else if (reportsOnlyLaterChanges &&
                     !(one->happens(Moment::BeforeRead) && (one->leaves() || one->gone())))
                expect(*one, one->reports.count == 0, "is reported without a change");
        }

        clearAll();
        for (const auto& one : cases)
            if (one->happens(Moment::Watched))
                expect(*one, one->apply(), "could not be changed");
        waitFor([](const auto& one) { return !one->happens(Moment::Watched) || one->reported(); });
        settleAll();
        for (const auto& one : cases)
            if (one->happens(Moment::Watched))
                expect(*one, one->reported(), "is not reported when it changes");

        // What the path leads to now is followed, unless that is outside.
        clearAll();
        for (const auto& one : cases)
            expect(*one, one->writeNow(), "could not be written");
        waitFor([](const auto& one) { return one->leaves() || one->gone() || one->reported(); });
        settleAll();
        for (const auto& one : cases) {
            if (one->leaves())
                expect(*one, one->reports.count == 0, "is followed out of the checkout");
            else if (!one->gone())
                expect(*one, one->reported(), "does not follow what it leads to now");
        }

        // What it led to before is not.
        clearAll();
        for (const auto& one : cases)
            expect(*one, one->writeOld(), "could not be written at its old place");
        settleAll();
        for (const auto& one : cases)
            expect(*one, !one->reported(), "still follows what it led to before");

        // A plain entry at the path again is found without a new request.
        clearAll();
        const auto returns = [](const auto& one) { return one->leaves() || one->gone(); };
        for (const auto& one : cases)
            if (returns(one))
                expect(*one, one->restore(), "could not be put back");
        waitFor([&](const auto& one) { return !returns(one) || one->reported(); });
        settleAll();
        for (const auto& one : cases)
            if (returns(one))
                expect(*one, one->reported(), "is not reported when it is back");
        clearAll();
        for (const auto& one : cases)
            if (returns(one))
                expect(*one, one->writeNow(), "could not be written once back");
        waitFor([&](const auto& one) { return !returns(one) || one->reported(); });
        for (const auto& one : cases)
            if (returns(one))
                expect(*one, one->reported(), "is not followed once back");
        if (!failures.isEmpty())
            QFAIL(qPrintable(QStringLiteral("%1 failures:\n").arg(failures.size()) +
                             failures.join('\n')));
    }

    // A folder on the way is replaced after some of them are watched and before the others are.
    // Watched in any other order than from the checkout down, one below it may stay tied to the
    // folder that moved away. Several checkouts for each moment, as such an order may vary.
    void aFolderReplacedBetweenTwoWatchesIsFollowed() {
#ifdef Q_OS_WIN
        QSKIP("Windows does not rename a folder while one below it is watched.");
#endif
        struct Case {
            QString root;
            QString file;
            QStringList shown;
            int added{0};
            bool replaced{false};
            OwnerWorkspaceWatch watch;
            Reports reports{&watch};
        };
        // The checkout and the five folders below it.
        constexpr int folders = 6;
        constexpr int checkouts = 4;
        const QString way = QStringLiteral("/a/b/c/d/e");
        // All of them are shown, so a watch left on any folder that moved away is noticed.
        const QStringList levels{"/a", "/a/b", "/a/b/c", "/a/b/c/d", way};
        QTemporaryDir directory{QDir::tempPath() + "/kp-watch-XXXXXX"};
        const QString base = QFileInfo(directory.path()).canonicalFilePath();
        std::vector<std::unique_ptr<Case>> cases;
        for (int before = 1; before < folders; ++before)
            for (int checkout = 0; checkout < checkouts; ++checkout) {
                auto next = std::make_unique<Case>();
                auto* const one = next.get();
                one->root = QStringLiteral("%1/%2-%3").arg(base).arg(before).arg(checkout);
                one->file = one->root + way + "/main.cpp";
                for (const auto& level : levels)
                    one->shown.append(one->root + level);
                QVERIFY(QDir().mkpath(one->root + way) && writeFile(one->file, "1\n"));
                one->watch.setBeforeAddForTest([one, before, way] {
                    if (one->added++ != before)
                        return;
                    one->replaced = QDir().rename(one->root + "/a", one->root + "/moved") &&
                                    QDir().mkpath(one->root + way) && writeFile(one->file, "2\n");
                });
                cases.push_back(std::move(next));
            }
        for (const auto& one : cases) {
            QVERIFY(one->watch
                        .handle("fs.watch", shown(one->root, one->shown, {one->file}, false),
                                {one->root})
                        .value("ok")
                        .toBool());
            QVERIFY(one->replaced);
        }
        const auto allReported = [&cases] {
            return std::all_of(cases.begin(), cases.end(), [](const auto& one) {
                return one->reports.files.contains(one->file) &&
                       one->reports.directories.size() == one->shown.size();
            });
        };
        const auto settleAll = [&cases] {
            for (int before = -1, now = 0; before != now;) {
                before = now;
                QTest::qWait(OwnerWorkspaceWatch::longestDelayMs + 500);
                now = 0;
                for (const auto& one : cases)
                    now += one->reports.count;
            }
            for (const auto& one : cases)
                one->reports.clear();
        };
        QTRY_VERIFY_WITH_TIMEOUT(allReported(), patience);
        settleAll();

        for (const auto& one : cases) {
            QVERIFY(writeFile(one->file, "a longer line\n"));
            for (const auto& level : one->shown)
                QVERIFY(writeFile(level + "/new.txt", "\n"));
        }
        (void)QTest::qWaitFor(allReported, patience / 2);
        QStringList lost;
        for (const auto& one : cases)
            if (!one->reports.files.contains(one->file) ||
                one->reports.directories.size() != one->shown.size())
                lost.append(QFileInfo(one->root).fileName());
        QVERIFY2(lost.isEmpty(), qPrintable("not followed (folders watched before the change - "
                                            "checkout): " +
                                            lost.join(' ')));
        settleAll();
        for (const auto& one : cases) {
            QVERIFY(writeFile(one->root + "/moved/b/c/d/e/main.cpp", "an old line\n"));
            for (const auto* const old : {"", "/b", "/b/c", "/b/c/d", "/b/c/d/e"})
                QVERIFY(writeFile(one->root + "/moved" + old + "/old.txt", "\n"));
        }
        QTest::qWait(OwnerWorkspaceWatch::longestDelayMs + 500);
        for (const auto& one : cases) {
            QCOMPARE(one->reports.files, QSet<QString>{});
            QCOMPARE(one->reports.directories, QSet<QString>{});
        }
    }

    // The folders on the way count against the limit, and none above the checkout is watched.
    void theFoldersOnTheWayCountAgainstTheLimit() {
        Checkout checkout;
        QVERIFY(checkout.create());
        const QString root = checkout.root;
        QVERIFY(QDir().mkpath(root + "/a/b/c"));
        const QString file = root + "/a/b/c/main.cpp";
        QVERIFY(writeFile(file, "1\n"));
        OwnerWorkspaceWatch watch;
        const auto request = shown(root, {}, {file}, false);
        QVERIFY(watch.handle("fs.watch", request, {root}).value("ok").toBool());
        QCOMPARE(DirectoryWatcher::total(), 4);
        QVERIFY(watch.handle("fs.unwatch", {}, {root}).value("ok").toBool());
        DirectoryWatcher::setBudgetForTest(3);
        QCOMPARE(watch.handle("fs.watch", request, {root}).value("error_code").toString(),
                 QString("watch_limit"));
        QCOMPARE(DirectoryWatcher::total(), 0);
    }

    // The same for a link that is the open file itself, reached through a second link.
    void anOpenFileThatIsALinkIsFollowed() {
        Checkout checkout;
        QVERIFY(checkout.create());
        const QString root = checkout.root;
        // In two folders: without inotify a change is reported for every open file in its folder.
        QVERIFY(QDir().mkpath(root + "/config"));
        QVERIFY(QDir().mkpath(root + "/other"));
        QVERIFY(writeFile(root + "/config/one.txt", "1\n"));
        QVERIFY(writeFile(root + "/other/two.txt", "1\n"));
        const QString middle = root + "/build/active.txt";
        const QString file = root + "/src/active.txt";
        if (const auto reason = faifocode::test::createSymlink(root + "/config/one.txt", middle);
            !reason.isEmpty())
            QSKIP(qPrintable("Unable to create a symbolic link: " + reason));
        QCOMPARE(faifocode::test::createSymlink("../build/active.txt", file), QString());
        OwnerWorkspaceWatch watch;
        Reports reports(&watch);
        QVERIFY(
            watch.handle("fs.watch", shown(root, {}, {file}, false), {root}).value("ok").toBool());
        settle(reports);
        QVERIFY(writeFile(root + "/config/one.txt", "1\n2\n"));
        QTRY_COMPARE_WITH_TIMEOUT(reports.files, QSet<QString>{file}, patience);
        settle(reports);

        QVERIFY(QFile::remove(middle));
        QCOMPARE(faifocode::test::createSymlink(root + "/other/two.txt", middle), QString());
        QTRY_COMPARE_WITH_TIMEOUT(reports.files, QSet<QString>{file}, patience);
        settle(reports);
        QVERIFY(writeFile(root + "/other/two.txt", "1\n2\n"));
        QTRY_COMPARE_WITH_TIMEOUT(reports.files, QSet<QString>{file}, patience);
        settle(reports);
        QVERIFY(writeFile(root + "/config/one.txt", "1\n2\n3\n"));
        QTest::qWait(OwnerWorkspaceWatch::longestDelayMs * 2);
        QCOMPARE(reports.count, 0);
    }

    void aConnectionOwnsItsWatch() {
        QVERIFY(protocol::features(protocol::currentMinor).contains(QStringLiteral("fs.watch/1")));
        Checkout checkout;
        QVERIFY(checkout.create());
        const QString root = checkout.root;
        LocalJournal journal(checkout.directory.filePath("journal.db"));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        const auto command = [&root](const QString& type) {
            return QJsonObject{{"protocol_version", protocol::currentVersion},
                               {"message_id", QUuid::createUuid().toString()},
                               {"message_type", type},
                               {"payload", QJsonObject{{"path", root}}}};
        };
        QVERIFY(host.handleCommand(command("workspace.register"), "admin").value("ok").toBool());
        // Control v2 reaches the host with its own client id and is refused there.
        for (const auto* type : {"fs.watch", "fs.unwatch"})
            QCOMPARE(host.handleCommand(command(type), "cloud-control-v2")
                         .value("error_code")
                         .toString(),
                     QString("forbidden"));

        LocalIpcServer server(&host, checkout.directory.filePath("ipc"), "fixture-token");
        QVERIFY(server.listen());
        const QJsonObject hello{{"token", "fixture-token"}, {"protocol_minor", 1}};
        Client other(server.fullServerName());
        QVERIFY(other.call("daemon.hello", hello).value("ok").toBool());
        {
            Client window(server.fullServerName());
            const auto greeting = window.call("daemon.hello", hello);
            QVERIFY(greeting.value("features").toArray().contains("fs.watch/1"));
            QVERIFY(window.call("fs.watch", shown(root, {root}, {})).value("ok").toBool());
            QTRY_COMPARE_WITH_TIMEOUT(window.notices("fs.watch.state"), 1, patience);
            QVERIFY(DirectoryWatcher::total() > 0);
            int before = window.notices("fs.changed");
            QVERIFY(writeFile(root + "/new.txt", "\n"));
            QTRY_VERIFY_WITH_TIMEOUT(window.notices("fs.changed") > before, patience);

            // The connection's own reads are what a new entry is compared with.
            const QString file = root + "/src/main.cpp";
            const auto fileNotices = [&window, &file] {
                int count = 0;
                for (const auto& frame : std::as_const(window.frames))
                    count +=
                        frame.value("payload").toObject().value("files").toArray().contains(file);
                return count;
            };
            QTest::qWait(2'500);
            QVERIFY(window.call("fs.read", {{"path", file}}).value("ok").toBool());
            QVERIFY(window.call("fs.watch", shown(root, {root}, {file})).value("ok").toBool());
            QTest::qWait(OwnerWorkspaceWatch::longestDelayMs * 2);
            if (reportsOnlyLaterChanges)
                QCOMPARE(fileNotices(), 0);
            QVERIFY(window.call("fs.watch", shown(root, {root}, {})).value("ok").toBool());
            QVERIFY(window.call("fs.read", {{"path", file}}).value("ok").toBool());
            QVERIFY(writeFile(file, "int main() { return 1; }\n"));
            QTest::qWait(OwnerWorkspaceWatch::longestDelayMs);
            const int earlier = fileNotices();
            if (reportsOnlyLaterChanges)
                QCOMPARE(earlier, 0);
            QVERIFY(window.call("fs.watch", shown(root, {root}, {file})).value("ok").toBool());
            QTRY_VERIFY_WITH_TIMEOUT(fileNotices() > earlier, patience);
            if (reportsOnlyLaterChanges)
                QCOMPARE(fileNotices(), 1);
            // The same for a file read in parts. A sample of it afterwards, which tells the
            // file's type, does not stand for what the tab holds.
            QVERIFY(window.call("fs.watch", shown(root, {root}, {})).value("ok").toBool());
            QTest::qWait(2'500);
            QVERIFY(
                window.call("fs.read_part", {{"path", file}, {"offset", 0}}).value("eof").toBool());
            QVERIFY(writeFile(file, "int main() { return 2; }\n"));
            QTest::qWait(2'500);
            QVERIFY(window.call("fs.read_part", {{"path", file}, {"offset", 0}, {"length", 8}})
                        .value("ok")
                        .toBool());
            const int beforeParts = fileNotices();
            QVERIFY(window.call("fs.watch", shown(root, {root}, {file})).value("ok").toBool());
            QTRY_VERIFY_WITH_TIMEOUT(fileNotices() > beforeParts, patience);
            // A part with the current content leaves nothing to report.
            QVERIFY(window.call("fs.watch", shown(root, {root}, {})).value("ok").toBool());
            QVERIFY(
                window.call("fs.read_part", {{"path", file}, {"offset", 0}}).value("eof").toBool());
            const int current = fileNotices();
            QVERIFY(window.call("fs.watch", shown(root, {root}, {file})).value("ok").toBool());
            QTest::qWait(OwnerWorkspaceWatch::longestDelayMs * 2);
            if (reportsOnlyLaterChanges)
                QCOMPARE(fileNotices(), current);
            // Read in parts through a link that leads elsewhere by the time it is watched.
            const QString way = root + "/way";
            const QString behind = way + "/main.cpp";
            const auto behindNotices = [&window, &behind] {
                int count = 0;
                for (const auto& frame : std::as_const(window.frames))
                    count +=
                        frame.value("payload").toObject().value("files").toArray().contains(behind);
                return count;
            };
            QVERIFY(QDir().mkpath(root + "/elsewhere"));
            QVERIFY(QFile::copy(file, root + "/elsewhere/main.cpp"));
            QCOMPARE(faifocode::test::createFolderLink(root + "/src", way), QString());
            QTest::qWait(2'500);
            for (const bool replaced : {false, true}) {
                QVERIFY(window.call("fs.watch", shown(root, {root}, {})).value("ok").toBool());
                QVERIFY(window.call("fs.read_part", {{"path", behind}, {"offset", 0}})
                            .value("eof")
                            .toBool());
                if (replaced) {
                    QVERIFY(faifocode::path_links::removeRecursively(way));
                    QCOMPARE(faifocode::test::createFolderLink(root + "/elsewhere", way),
                             QString());
                    QTest::qWait(OwnerWorkspaceWatch::longestDelayMs * 2);
                }
                const int beforeWatch = behindNotices();
                QVERIFY(
                    window.call("fs.watch", shown(root, {root}, {behind})).value("ok").toBool());
                if (replaced) {
                    QTRY_VERIFY_WITH_TIMEOUT(behindNotices() > beforeWatch, patience);
                } else if (reportsOnlyLaterChanges) {
                    QTest::qWait(OwnerWorkspaceWatch::longestDelayMs * 2);
                    QCOMPARE(behindNotices(), beforeWatch);
                }
            }
            QCOMPARE(other.notices("fs.changed"), 0);
            window.socket.abort();
        }
        QTRY_COMPARE_WITH_TIMEOUT(DirectoryWatcher::total(), 0, patience);
    }
};

QTEST_GUILESS_MAIN(OwnerWorkspaceWatchTest)
#include "OwnerWorkspaceWatchTest.moc"
