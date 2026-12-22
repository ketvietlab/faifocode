// Source Control of a machine window after a change whose status fails: the real daemon, its
// socket, DaemonClient and GitService, joined as MainWindowMachineWindow.cpp joins them. The `git`
// on PATH fails or hangs for a set number of status commands sent after the change.
#include "DaemonClient.h"
#include "git/GitService.h"
#include "ipc/LocalIpcServer.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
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

} // namespace

class MachineGitRefreshTest final : public QObject {
    Q_OBJECT

  private slots:
    void theListShowsAStagedFileAfterItsStatusFailed_data() {
        QTest::addColumn<QString>("failure");
        QTest::addColumn<int>("count");
        // A change makes the window refresh twice, for the answer and for the machine's notice.
        QTest::newRow("one status is killed") << "kill -9 $$" << 1;
        QTest::newRow("both statuses are killed") << "kill -9 $$" << 2;
        // The machine stands still for longer than the daemon's 15 seconds.
        QTest::newRow("both statuses time out") << "exec sleep 60" << 2;
    }

    void theListShowsAStagedFileAfterItsStatusFailed() {
        QFETCH(QString, failure);
        QFETCH(int, count);
        QTemporaryDir directory(QDir::tempPath() + "/fc-refresh-XXXXXX");
        QVERIFY(directory.isValid());
        const QString base = QFileInfo(directory.path()).canonicalFilePath();
        const QString root = base + "/repo";
        const QString bin = base + "/bin";
        const QString git = QStandardPaths::findExecutable("git");
        QVERIFY(!git.isEmpty() && QDir().mkpath(root) && QDir().mkpath(bin));
        const auto run = [&](const QStringList& arguments) {
            return QProcess::execute(git, QStringList{"-C", root} + arguments) == 0;
        };
        QVERIFY(run({"init", "-q"}));
        QVERIFY(writeFile(root + "/notes.md", "one\n"));
        QVERIFY(run({"add", "notes.md"}));
        QVERIFY(run({"-c", "user.name=Test Author", "-c", "user.email=test@example.invalid",
                     "commit", "-q", "-m", "Add notes"}));
        QVERIFY(writeFile(root + "/notes.md", "one\ntwo\n"));

        // Each failure is a folder in `failures`, which only one command can remove.
        const QString failures = base + "/failures";
        QVERIFY(writeFile(bin + "/git", QStringLiteral("#!/bin/sh\n"
                                                       "case \" $* \" in *' status '*)\n"
                                                       "  echo status >> '%1/statuses'\n"
                                                       "  for failure in '%2'/*; do\n"
                                                       "    rmdir \"$failure\" 2>/dev/null && %3\n"
                                                       "  done\n"
                                                       "esac\n"
                                                       "exec '%4' \"$@\"\n")
                                            .arg(base, failures, failure, git)
                                            .toUtf8()));
        QVERIFY(QFile::setPermissions(bin + "/git", QFileDevice::ReadOwner |
                                                        QFileDevice::WriteOwner |
                                                        QFileDevice::ExeOwner));
        const auto statuses = [&] {
            QFile file(base + "/statuses");
            return file.open(QIODevice::ReadOnly) ? int(file.readAll().count('\n')) : 0;
        };

        const QByteArray token(43, 'k');
        QVERIFY(writeFile(base + "/local.token", token));
        QVERIFY(QFile::setPermissions(base + "/local.token",
                                      QFileDevice::ReadOwner | QFileDevice::WriteOwner));
        Environment environment;
        environment.set("PATH", bin.toUtf8() + ':' + qgetenv("PATH"));
        environment.set("FAIFOCODE_DAEMON_SOCKET", (base + "/ipc.sock").toUtf8());
        environment.set("FAIFOCODE_DAEMON_TOKEN_FILE", (base + "/local.token").toUtf8());
        environment.set("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");

        LocalJournal journal(base + "/journal.db");
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        LocalIpcServer server(&host, base + "/ipc.sock", token);
        QVERIFY2(server.listen(), qPrintable(server.errorString()));
        DaemonClient client;
        QTRY_VERIFY_WITH_TIMEOUT(client.isReady(), 10'000);
        bool registered = false;
        client.call("workspace.register", {{"path", root}}, {}, -1,
                    [&registered](const QJsonObject&, const QString& error) {
                        registered = error.isEmpty();
                    });
        QTRY_VERIFY(registered);

        GitService service;
        service.setRunner([&client](const QStringList& arguments, const QString& path,
                                    GitService::CommandCallback done) {
            client.call(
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
        connect(&client, &DaemonClient::noticeReceived, &service,
                [&service](const QString& type, const QJsonObject&) {
                    if (type == "workspace.git.changed")
                        service.scheduleRefresh();
                });
        const auto staged = [&service] {
            const auto& files = service.snapshot().files;
            return std::any_of(files.cbegin(), files.cend(), [](const auto& file) {
                return file.path == "notes.md" && file.hasStagedChange();
            });
        };
        service.setWorkspacePath(root);
        QTRY_COMPARE_WITH_TIMEOUT(service.snapshot().files.size(), 1, 10'000);
        QVERIFY(!staged());

        for (int index = 0; index < count; ++index)
            QVERIFY(QDir().mkpath(QStringLiteral("%1/%2").arg(failures).arg(index)));
        const int before = statuses();
        QSignalSpy mutations(&service, &GitService::mutationFinished);
        QSignalSpy errors(&service, &GitService::errorOccurred);
        service.stageFile(root + "/notes.md");
        QTRY_COMPARE_WITH_TIMEOUT(mutations.size(), 1, 10'000);
        QVERIFY2(mutations.first().at(1).toBool(), qPrintable(mutations.first().at(2).toString()));

        const bool caughtUp = QTest::qWaitFor(staged, 30'000);
        for (const auto& error : std::as_const(errors))
            qInfo().noquote() << "Refresh error:" << error.first().toString();
        QVERIFY2(caughtUp, qPrintable(QStringLiteral("The list still shows the old state after "
                                                     "%1 statuses.")
                                          .arg(statuses() - before)));

        // Nothing goes on refreshing once the list is right.
        QTest::qWait(600);
        const int settled = statuses();
        QVERIFY2(settled - before <= count + 2, qPrintable(QString::number(settled - before)));
        QTest::qWait(1200);
        QCOMPARE(statuses(), settled);
    }
};

QTEST_GUILESS_MAIN(MachineGitRefreshTest)
#include "MachineGitRefreshTest.moc"
