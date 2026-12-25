// Changes to a machine's files that are held up on their way to it. Once the window has said that
// the machine did not answer, they must not run: the user may have made a new file of that name.
// The real daemon, its socket, the disk and DaemonClient, on every system.
#include "DaemonClient.h"
#include "SleepClock.h"
#include "WindowLink.h"
#include "ipc/LocalIpcServer.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"
#include "workspace/OwnerFileParts.h"
#include "workspace/OwnerWorkspaceFiles.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonObject>
#include <QStringList>
#include <QTemporaryDir>
#include <QtTest>

#include <chrono>
#include <functional>
#include <memory>

namespace faifocode::remote {
class DaemonClientTestAccess {
  public:
    static void useClock(DaemonClient& client, std::function<std::chrono::milliseconds()> clock) {
        client.clockNow_ = std::move(clock);
    }
};
} // namespace faifocode::remote

using faifocode::remote::DaemonClient;
using namespace faifocode::daemon;
using namespace faifocode::daemon::window_link;

namespace {

constexpr qsizetype part = OwnerWorkspaceFiles::maximumPartBytes;

QString encoded(const QByteArray& bytes) { return QString::fromLatin1(bytes.toBase64()); }

QString digest(const QByteArray& bytes) {
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

// A machine with one registered folder.
class Machine final {
  public:
    // Returns what went wrong.
    [[nodiscard]] QString open() {
        base = QFileInfo(directory_.path()).canonicalFilePath();
        root = base + "/repo";
        if (!directory_.isValid() || !QDir().mkpath(root))
            return "Unable to create the folder.";
        journal_ = std::make_unique<LocalJournal>(base + "/journal.db");
        host_ = std::make_unique<SessionHost>(journal_.get(), &adapter_);
        server = std::make_unique<LocalIpcServer>(host_.get(), endpoint(), token);
        if (!server->listen())
            return server->errorString();
        return journal_->rememberWorktree(root) ? QString() : "The folder was not registered.";
    }

    [[nodiscard]] QString path(const QString& name) const { return root + '/' + name; }
    [[nodiscard]] bool put(const QString& name, const QByteArray& bytes) const {
        return writeFile(path(name), bytes);
    }
    // Every entry with its content, temporary files included.
    [[nodiscard]] QStringList state() const {
        QStringList entries;
        QDirIterator iterator(root, QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot,
                              QDirIterator::Subdirectories);
        while (iterator.hasNext()) {
            const QFileInfo entry(iterator.next());
            QFile file(entry.filePath());
            entries.append(QDir(root).relativeFilePath(entry.filePath()) + ": " +
                           (entry.isDir()                     ? QString("folder")
                            : !file.open(QIODevice::ReadOnly) ? QString("unreadable")
                            : file.size() > 100               ? digest(file.readAll())
                                                              : QString(file.readAll())));
        }
        entries.sort();
        return entries;
    }

  private:
    QTemporaryDir directory_{QDir::tempPath() + "/fc-late-XXXXXX"};
    CodexAdapter adapter_{"/nonexistent/faifocode-test-codex"};
    std::unique_ptr<LocalJournal> journal_;
    std::unique_ptr<SessionHost> host_;

  public:
    QString base;
    QString root;
    std::unique_ptr<LocalIpcServer> server;
};

} // namespace

class LateFileChangesTest final : public QObject {
    Q_OBJECT

  private slots:
    void init() {
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
        machine_ = std::make_unique<Machine>();
        const QString problem = machine_->open();
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
        // On Linux the Trash of this test; elsewhere the system chooses it.
        qputenv("XDG_DATA_HOME", (machine_->base + "/data").toUtf8());
        answers_.clear();
        errors_.clear();
    }
    void cleanup() {
        client_.reset();
        link_.reset();
        machine_.reset();
        for (const char* name :
             {"FAIFOCODE_DAEMON_SOCKET", "FAIFOCODE_DAEMON_TOKEN_FILE", "XDG_DATA_HOME"})
            qunsetenv(name);
    }

    // Each change twice: on a file that stays as it was, and on one that somebody replaced by a
    // new file of the same name after the window gave up.
    void whatWasOnItsWayTooLongNeverRuns() {
        const Machine& machine = *machine_;
        for (const char* name : {"removed", "overwritten", "saved", "renamed"}) {
            QVERIFY(machine.put(name, "old"));
            QVERIFY(machine.put(QString(name) + "-again", "old"));
        }
        QVERIFY(connectWindow());
        link_->holdRequests(true);
        for (const QString again : {"", "-again"}) {
            send("remove" + again, "fs.remove", {{"path", machine.path("removed" + again)}});
            // Overwrite and Save As name no content that they expect.
            send("overwrite" + again, "fs.write",
                 {{"path", machine.path("overwritten" + again)},
                  {"content_base64", encoded("late")},
                  {"create_only", false}});
            send("save" + again, "fs.write",
                 {{"path", machine.path("saved" + again)},
                  {"content_base64", encoded("late")},
                  {"create_only", false},
                  {"expected_sha256", digest("old")}});
            send("rename" + again, "fs.rename",
                 {{"path", machine.path("renamed" + again)},
                  {"to", machine.path("late-name" + again)}});
        }
        send("create", "fs.write",
             {{"path", machine.path("late-file")}, {"content_base64", ""}, {"create_only", true}});
        send("mkdir", "fs.mkdir", {{"path", machine.path("late-folder")}});
        QTRY_COMPARE_WITH_TIMEOUT(errors_.size(), 10, 30'000);
        for (const QString& error : std::as_const(errors_))
            QVERIFY2(error.startsWith("The machine did not answer in time. Check the file there"),
                     qPrintable(error));

        for (const char* name :
             {"removed-again", "overwritten-again", "saved-again", "renamed-again"}) {
            QVERIFY(QFile::remove(machine.path(name)));
            QVERIFY(machine.put(name, "new work"));
        }
        const QStringList before = machine.state();
        link_->holdRequests(false);
        // Answered after all of them, so the daemon has read them.
        send("read", "fs.list", {{"path", machine.root}});
        QTRY_VERIFY_WITH_TIMEOUT(errors_.contains("read"), 20'000);
        QCOMPARE(errors_.value("read"), QString());
        QCOMPARE(machine.state().join('\n'), before.join('\n'));

        // The connection serves again at once.
        send("again", "fs.write",
             {{"path", machine.path("removed")}, {"content_base64", encoded("sent again")}});
        QTRY_VERIFY_WITH_TIMEOUT(errors_.contains("again"), 20'000);
        QCOMPARE(errors_.value("again"), QString());
        QVERIFY(machine.state().contains("removed: sent again"));
    }

    void whatWasOnItsWayForAMomentRuns() {
        const Machine& machine = *machine_;
        for (const char* name : {"removed", "overwritten", "saved", "renamed", "large"})
            QVERIFY(machine.put(name, "old"));
        QVERIFY(connectWindow());
        const QByteArray large(part + 1'000, 'l');
        const QString upload = begin("begin", "large", large);
        QVERIFY(!upload.isEmpty());
        errors_.clear();
        link_->holdRequests(true);
        send("remove", "fs.remove", {{"path", machine.path("removed")}});
        send("overwrite", "fs.write",
             {{"path", machine.path("overwritten")}, {"content_base64", encoded("late")}});
        send("save", "fs.write",
             {{"path", machine.path("saved")},
              {"content_base64", encoded("late")},
              {"expected_sha256", digest("old")}});
        send("rename", "fs.rename",
             {{"path", machine.path("renamed")}, {"to", machine.path("name")}});
        send("mkdir", "fs.mkdir", {{"path", machine.path("folder")}});
        sendPart("first", "large", upload, large, 0);
        sendPart("second", "large", upload, large, part);
        send("commit", "fs.write_commit", {{"path", machine.path("large")}, {"upload_id", upload}});
        const QStringList before = machine.state();
        QTest::qWait(5'000);
        QVERIFY(errors_.isEmpty());
        QCOMPARE(machine.state(), before);
        link_->holdRequests(false);
        QTRY_COMPARE_WITH_TIMEOUT(errors_.size(), 8, 14'000);
        for (auto it = errors_.cbegin(); it != errors_.cend(); ++it)
            QVERIFY2(it.value().isEmpty(), qPrintable(it.key() + ": " + it.value()));
        QCOMPARE(machine.state().join('\n'),
                 QStringList({"folder: folder", "large: " + digest(large), "name: old",
                              "overwritten: late", "saved: late"})
                     .join('\n'));
    }

    // As after 19.5 seconds on the way: too late to run, and in time to say so.
    void aRefusalInTimeSaysThatNothingChanged() {
        const Machine& machine = *machine_;
        for (const char* name : {"removed", "overwritten", "renamed", "large"})
            QVERIFY(machine.put(name, "old"));
        QVERIFY(connectWindow());
        const QByteArray large(part + 1'000, 'l');
        const QString upload = begin("begin", "large", large);
        QVERIFY(!upload.isEmpty());
        errors_.clear();
        const QStringList before = machine.state();
        // The window takes its clock back, so what it sends next seems to have left earlier. The
        // first answer corrects its estimate.
        faifocode::remote::DaemonClientTestAccess::useClock(*client_, [] {
            return faifocode::sleepClockNow() - std::chrono::milliseconds(19'500);
        });
        const auto change = [&] {
            send("remove", "fs.remove", {{"path", machine.path("removed")}});
            send("overwrite", "fs.write",
                 {{"path", machine.path("overwritten")}, {"content_base64", encoded("new")}});
            send("rename", "fs.rename",
                 {{"path", machine.path("renamed")}, {"to", machine.path("name")}});
            send("mkdir", "fs.mkdir", {{"path", machine.path("folder")}});
        };
        change();
        sendPart("part", "large", upload, large, 0);
        sendBegin("begin", "large", large);
        // A read is never too late.
        send("list", "fs.list", {{"path", machine.root}});
        QTRY_COMPARE_WITH_TIMEOUT(errors_.size(), 7, 10'000);
        QCOMPARE(errors_.take("list"), QString());
        for (const QString& error : std::as_const(errors_))
            QCOMPARE(error, QString("This change reached the machine too late, so nothing was "
                                    "changed. Try again."));
        QCOMPARE(machine.state().join('\n'), before.join('\n'));

        errors_.clear();
        change();
        QTRY_COMPARE_WITH_TIMEOUT(errors_.size(), 4, 10'000);
        for (const QString& error : std::as_const(errors_))
            QCOMPARE(error, QString());
        QCOMPARE(machine.state().join('\n'),
                 QString("folder: folder\nlarge: old\nname: old\noverwritten: new"));
    }

    // Every step of a large save, too late: none writes the file, and none keeps one of the few
    // places for uploads.
    void aLargeSaveThatIsTooLateLeavesNothing() {
        const Machine& machine = *machine_;
        const QByteArray large(part + 1'000, 'l');
        for (const char* name : {"part", "commit", "begin", "next"})
            QVERIFY(machine.put(name, "old"));
        QVERIFY(connectWindow());
        const QString first = begin("begin-part", "part", large);
        const QString second = begin("begin-commit", "commit", large);
        QVERIFY(!first.isEmpty() && !second.isEmpty());
        sendPart("commit-1", "commit", second, large, 0);
        sendPart("commit-2", "commit", second, large, part);
        QTRY_VERIFY_WITH_TIMEOUT(errors_.contains("commit-1") && errors_.contains("commit-2"),
                                 20'000);
        QVERIFY(errors_.value("commit-1").isEmpty() && errors_.value("commit-2").isEmpty());

        errors_.clear();
        const QStringList before = machine.state();
        link_->holdRequests(true);
        sendPart("part", "part", first, large, 0);
        send("commit", "fs.write_commit",
             {{"path", machine.path("commit")}, {"upload_id", second}});
        for (int index = 0; index < OwnerFileParts::maximumUploads; ++index)
            sendBegin("begin-" + QString::number(index), "begin", large);
        QTRY_COMPARE_WITH_TIMEOUT(errors_.size(), 2 + OwnerFileParts::maximumUploads, 30'000);
        link_->holdRequests(false);
        send("read", "fs.list", {{"path", machine.root}});
        QTRY_VERIFY_WITH_TIMEOUT(errors_.contains("read"), 20'000);
        QCOMPARE(machine.state().join('\n'), before.join('\n'));

        // All places are free, and a large file saves in one of them.
        QStringList uploads;
        for (int index = 0; index < OwnerFileParts::maximumUploads; ++index) {
            const QString name = "next-" + QString::number(index);
            uploads.append(begin(name, "next", large));
            QCOMPARE(errors_.value(name), QString());
        }
        sendPart("next-part-1", "next", uploads.constFirst(), large, 0);
        sendPart("next-part-2", "next", uploads.constFirst(), large, part);
        send("next-commit", "fs.write_commit",
             {{"path", machine.path("next")}, {"upload_id", uploads.constFirst()}});
        QTRY_VERIFY_WITH_TIMEOUT(errors_.contains("next-commit"), 20'000);
        QCOMPARE(errors_.value("next-commit"), QString());
        QVERIFY(machine.state().contains("next: " + digest(large)));
    }

  private:
    void send(const QString& name, const QString& type, const QJsonObject& payload) {
        client_->call(type, payload, {}, -1,
                      [this, name](const QJsonObject& answer, const QString& error) {
                          answers_.insert(name, answer);
                          errors_.insert(name, error);
                      });
    }
    void sendBegin(const QString& name, const QString& file, const QByteArray& bytes) {
        send(name, "fs.write_begin",
             {{"path", machine_->path(file)}, {"size", bytes.size()}, {"sha256", digest(bytes)}});
    }
    void sendPart(const QString& name, const QString& file, const QString& upload,
                  const QByteArray& bytes, const qsizetype offset) {
        send(name, "fs.write_part",
             {{"path", machine_->path(file)},
              {"upload_id", upload},
              {"offset", offset},
              {"content_base64", encoded(bytes.mid(offset, part))}});
    }
    // The upload's id, once the machine has answered; empty when it refused.
    QString begin(const QString& name, const QString& file, const QByteArray& bytes) {
        sendBegin(name, file, bytes);
        if (!QTest::qWaitFor([&] { return errors_.contains(name); }, 20'000))
            return {};
        return answers_.value(name).value("upload_id").toString();
    }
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

    std::unique_ptr<Machine> machine_;
    std::unique_ptr<Link> link_;
    std::unique_ptr<DaemonClient> client_;
    QHash<QString, QJsonObject> answers_;
    QHash<QString, QString> errors_;
};

QTEST_GUILESS_MAIN(LateFileChangesTest)
#include "LateFileChangesTest.moc"
