// Source Control of a machine window whose status commands fail or wait: the real daemon, its
// socket, DaemonClient and GitService, joined as MainWindowMachineWindow.cpp joins them. A script
// stands in for `git` on PATH and decides how status commands go.
#include "DaemonClient.h"
#include "git/GitService.h"
#include "ipc/LocalIpcServer.h"
#include "protocol/DaemonProtocol.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

#include <algorithm>
#include <memory>
#include <utility>

using faifocode::GitService;
using faifocode::remote::DaemonClient;
using namespace faifocode::daemon;

namespace {

bool writeFile(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

class Environment final {
  public:
    void set(const char* name, const QByteArray& value) {
        if (!saved_.contains(name))
            saved_.insert(name, qgetenv(name));
        qputenv(name, value);
    }
    ~Environment() {
        for (auto it = saved_.cbegin(); it != saved_.cend(); ++it)
            it.value().isNull() ? qunsetenv(it.key().constData())
                                : qputenv(it.key().constData(), it.value());
    }

  private:
    QMap<QByteArray, QByteArray> saved_;
};

// A repository with a changed notes.md on a "machine", and the window that shows it.
class Machine final {
  public:
    // `onStatus` is shell code that runs before a status command, with the real git as $GIT and
    // the folder above the repository as $BASE. Returns what went wrong.
    [[nodiscard]] QString open(const QString& onStatus) {
        base = QFileInfo(directory_.path()).canonicalFilePath();
        root = base + "/repo";
        const QString bin = base + "/bin";
        const QString git = QStandardPaths::findExecutable("git");
        const auto run = [&](const QStringList& arguments) {
            return QProcess::execute(git, QStringList{"-C", root} + arguments) == 0;
        };
        if (!directory_.isValid() || git.isEmpty() || !QDir().mkpath(root) || !QDir().mkpath(bin) ||
            !run({"init", "-q"}) || !writeFile(root + "/notes.md", "one\n") ||
            !run({"add", "notes.md"}) ||
            !run({"-c", "user.name=Test Author", "-c", "user.email=test@example.invalid", "commit",
                  "-q", "-m", "Add notes"}) ||
            !writeFile(root + "/notes.md", "one\ntwo\n"))
            return "Unable to create the repository.";
        const QString script = QStringLiteral("#!/bin/sh\n"
                                              "BASE='%1'\n"
                                              "GIT='%2'\n"
                                              "case \" $* \" in *' status '*)\n"
                                              "  echo status >> \"$BASE/statuses\"\n"
                                              "%3"
                                              "esac\n"
                                              "exec \"$GIT\" \"$@\"\n")
                                   .arg(base, git, onStatus);
        const QByteArray token(43, 'k');
        if (!writeFile(bin + "/git", script.toUtf8()) ||
            !QFile::setPermissions(bin + "/git", QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                                     QFileDevice::ExeOwner) ||
            !writeFile(base + "/local.token", token) ||
            !QFile::setPermissions(base + "/local.token",
                                   QFileDevice::ReadOwner | QFileDevice::WriteOwner))
            return "Unable to write the machine's files.";
        environment_.set("PATH", bin.toUtf8() + ':' + qgetenv("PATH"));
        environment_.set("FAIFOCODE_DAEMON_SOCKET", (base + "/ipc.sock").toUtf8());
        environment_.set("FAIFOCODE_DAEMON_TOKEN_FILE", (base + "/local.token").toUtf8());
        environment_.set("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");

        journal_ = std::make_unique<LocalJournal>(base + "/journal.db");
        host = std::make_unique<SessionHost>(journal_.get(), &adapter_);
        server_ = std::make_unique<LocalIpcServer>(host.get(), base + "/ipc.sock", token);
        if (!server_->listen())
            return server_->errorString();
        client = std::make_unique<DaemonClient>();
        if (!QTest::qWaitFor([this] { return client->isReady(); }, 10'000))
            return "The window did not connect.";
        if (!call("workspace.register", {{"path", root}}))
            return "The repository was not registered.";

        service.setRunner([this](const QStringList& arguments, const QString& path,
                                 GitService::CommandCallback done) {
            statusesSent += arguments.contains("status") ? 1 : 0;
            client->call(
                "git.run", {{"path", path}, {"arguments", QJsonArray::fromStringList(arguments)}},
                {}, -1, [done = std::move(done)](const QJsonObject& result, const QString& error) {
                    if (!error.isEmpty()) {
                        done(-1, {}, error.toUtf8(), false);
                        return;
                    }
                    const auto bytes = [&result](const char* key) {
                        return QByteArray::fromBase64(
                            result.value(QLatin1StringView(key)).toString().toLatin1());
                    };
                    done(result.value("exit_code").toInt(-1), bytes("stdout_base64"),
                         bytes("stderr_base64"), true);
                });
        });
        QObject::connect(client.get(), &DaemonClient::noticeReceived, &service,
                         [this](const QString& type, const QJsonObject& payload) {
                             if (type == "workspace.git.changed")
                                 service.scheduleRefresh();
                             if (type == "fs.changed" && payload.value("git").toBool()) {
                                 ++changesReported;
                                 service.scheduleRefresh(0);
                             }
                         });
        service.setWorkspacePath(root);
        if (!QTest::qWaitFor([this] { return service.snapshot().files.size() == 1; }, 10'000))
            return "The window does not show the changed file.";
        return {};
    }

    // Whether the machine accepted the request.
    bool call(const QString& type, const QJsonObject& payload) {
        bool answered = false;
        bool accepted = false;
        client->call(type, payload, {}, -1, [&](const QJsonObject&, const QString& error) {
            answered = true;
            accepted = error.isEmpty();
        });
        return QTest::qWaitFor([&answered] { return answered; }, 10'000) && accepted;
    }

    // Status commands that started, from any window.
    [[nodiscard]] int statuses() const {
        QFile file(base + "/statuses");
        return file.open(QIODevice::ReadOnly) ? int(file.readAll().count('\n')) : 0;
    }

  private:
    QTemporaryDir directory_{QDir::tempPath() + "/fc-refresh-XXXXXX"};
    Environment environment_;
    CodexAdapter adapter_{"/nonexistent/faifocode-test-codex"};
    std::unique_ptr<LocalJournal> journal_;

  public:
    QString base;
    QString root;
    std::unique_ptr<SessionHost> host;

  private:
    std::unique_ptr<LocalIpcServer> server_;

  public:
    std::unique_ptr<DaemonClient> client;
    int statusesSent{0};
    int changesReported{0};
    GitService service;
};

} // namespace

class MachineGitRefreshTest final : public QObject {
    Q_OBJECT

  private slots:
    void theListShowsAStagedFileAfterItsStatusFailed_data() {
        QTest::addColumn<QString>("failure");
        QTest::addColumn<int>("count");
        QTest::newRow("one status is killed") << "kill -9 $$" << 1;
        QTest::newRow("two statuses are killed") << "kill -9 $$" << 2;
        // The machine stands still for longer than the daemon's 15 seconds.
        QTest::newRow("one status times out") << "exec sleep 60" << 1;
    }

    void theListShowsAStagedFileAfterItsStatusFailed() {
        QFETCH(QString, failure);
        QFETCH(int, count);
        // Each failure is a folder in `failures`, which only one command can remove.
        Machine machine;
        const QString problem =
            machine.open(QStringLiteral("  for failure in \"$BASE\"/failures/*; do\n"
                                        "    rmdir \"$failure\" 2>/dev/null && %1\n"
                                        "  done\n")
                             .arg(failure));
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
        GitService& service = machine.service;
        const auto staged = [&service] {
            const auto& files = service.snapshot().files;
            return std::any_of(files.cbegin(), files.cend(), [](const auto& file) {
                return file.path == "notes.md" && file.hasStagedChange();
            });
        };
        QVERIFY(!staged());

        for (int index = 0; index < count; ++index)
            QVERIFY(QDir().mkpath(QStringLiteral("%1/failures/%2").arg(machine.base).arg(index)));
        const int before = machine.statuses();
        QSignalSpy mutations(&service, &GitService::mutationFinished);
        QSignalSpy errors(&service, &GitService::errorOccurred);
        service.stageFile(machine.root + "/notes.md");
        QTRY_COMPARE_WITH_TIMEOUT(mutations.size(), 1, 10'000);
        QVERIFY2(mutations.first().at(1).toBool(), qPrintable(mutations.first().at(2).toString()));

        const bool caughtUp = QTest::qWaitFor(staged, 30'000);
        for (const auto& error : std::as_const(errors))
            qInfo().noquote() << "Refresh error:" << error.first().toString();
        QVERIFY2(caughtUp, qPrintable(QStringLiteral("The list still shows the old state after "
                                                     "%1 statuses.")
                                          .arg(machine.statuses() - before)));

        // Nothing goes on refreshing once the list is right.
        QTest::qWait(600);
        const int settled = machine.statuses();
        QVERIFY2(settled - before <= count + 2, qPrintable(QString::number(settled - before)));
        QTest::qWait(1200);
        QCOMPARE(machine.statuses(), settled);
    }

    void changesMadeWhileAStatusWaitsAreShown_data() {
        QTest::addColumn<bool>("busy");
        QTest::newRow("it waits for its turn") << true;
        // It has read the checkout, so its answer lacks what changes from here on.
        QTest::newRow("it is running") << false;
    }

    // The machine reports every change (fs.watch/1), also while Git is slow or busy. The window
    // sends no second status beside the waiting one, and still shows all changes afterwards.
    void changesMadeWhileAStatusWaitsAreShown() {
        QFETCH(bool, busy);
        // While `held` exists, a status keeps what it read to itself.
        Machine machine;
        const QString problem =
            machine.open("  if [ -e \"$BASE/held\" ]; then\n"
                         "    \"$GIT\" \"$@\" > \"$BASE/answer-$$\"\n"
                         "    echo read >> \"$BASE/reads\"\n"
                         "    while [ -e \"$BASE/held\" ]; do sleep 0.02; done\n"
                         "    exec cat \"$BASE/answer-$$\"\n"
                         "  fi\n");
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
        const auto release = qScopeGuard([&] { QFile::remove(machine.base + "/held"); });
        QVERIFY(machine.call("fs.watch", {{"path", machine.root},
                                          {"directories", QJsonArray{machine.root}},
                                          {"files", QJsonArray{}},
                                          {"git", true}}));
        const auto quiet = [&machine] {
            // No change reported for half a second.
            int seen = -1;
            return QTest::qWaitFor(
                [&] {
                    if (std::exchange(seen, machine.changesReported) == machine.changesReported)
                        return true;
                    QTest::qWait(500);
                    return false;
                },
                10'000);
        };
        QVERIFY(quiet());
        const auto readsHeld = [&machine] {
            QFile file(machine.base + "/reads");
            return file.open(QIODevice::ReadOnly) ? int(file.readAll().count('\n')) : 0;
        };

        QVERIFY(writeFile(machine.base + "/held", {}));
        int othersAnswered = 0;
        const int others = busy ? OwnerWorkspaceGitQueue::maximumRunning : 0;
        for (int index = 0; index < others; ++index) {
            const QJsonObject status{
                {"path", machine.root},
                {"arguments", QJsonArray{"--git-dir", machine.root + "/.git", "--work-tree",
                                         machine.root, "status", "--porcelain=v2", "-z", "--branch",
                                         "--untracked-files=all"}}};
            machine.host->handleCommandDeferred(
                {{"protocol_version", protocol::currentVersion},
                 {"message_id", QUuid::createUuid().toString()},
                 {"message_type", "git.run"},
                 {"sent_at", protocol::timestamp()},
                 {"payload", status}},
                "another-window", [&othersAnswered](const QJsonObject&) { ++othersAnswered; });
        }
        QTRY_COMPARE_WITH_TIMEOUT(readsHeld(), others, 5'000);

        const int before = machine.statusesSent;
        QVERIFY(writeFile(machine.root + "/change-0.md", "new\n"));
        QTRY_COMPARE_WITH_TIMEOUT(machine.statusesSent - before, 1, 5'000);
        if (!busy)
            QTRY_COMPARE_WITH_TIMEOUT(readsHeld(), 1, 5'000);
        const int reported = machine.changesReported;
        for (int index = 1; index < 4; ++index) {
            QVERIFY(
                writeFile(QStringLiteral("%1/change-%2.md").arg(machine.root).arg(index), "new\n"));
            QTest::qWait(150);
        }
        QTRY_VERIFY_WITH_TIMEOUT(machine.changesReported > reported, 5'000);
        QVERIFY(quiet());
        QCOMPARE(machine.statusesSent - before, 1);
        QCOMPARE(readsHeld(), busy ? others : 1);

        QVERIFY(QFile::remove(machine.base + "/held"));
        // notes.md and the four new files.
        QTRY_COMPARE_WITH_TIMEOUT(machine.service.snapshot().files.size(), 5, 10'000);
        QTRY_COMPARE(othersAnswered, others);
        // One status for all the changes made meanwhile, and none that sets off the next.
        QTest::qWait(1'000);
        const int settled = machine.statusesSent;
        QCOMPARE(settled - before, 2);
        QTest::qWait(1'000);
        QCOMPARE(machine.statusesSent, settled);
        QVERIFY(!machine.service.statusOutdated());
    }
};

QTEST_GUILESS_MAIN(MachineGitRefreshTest)
#include "MachineGitRefreshTest.moc"
