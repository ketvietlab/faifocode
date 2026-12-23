// SPDX-License-Identifier: MPL-2.0
// What is left of SshFixture and LoopbackDaemon when the test that runs them dies. This program
// runs itself under a real ctest, as a test that ends the way FAIFOCODE_FIXTURE_ENDING says.
#include "SshFixture.h"
#include "LoopbackDaemon.h"

#include <QElapsedTimer>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>

#include <csignal>
#include <cstdlib>
#include <unistd.h>

using namespace faifocode::remote::ssh::testing;

namespace {

constexpr int innerTimeoutSeconds = 45;
constexpr int promptMilliseconds = 20000;

// "<pid> <start time>" for a process that runs, so a reused PID is not mistaken for it.
QByteArray identity(qint64 pid) {
    const QByteArray line =
        runTool("ps", {"-o", "stat=", "-o", "lstart=", "-p", QString::number(pid)}).simplified();
    const qsizetype space = line.indexOf(' ');
    if (space < 0 || line.startsWith('Z'))
        return {};
    return QByteArray::number(pid) + line.mid(space);
}

bool runs(const QByteArray& process) {
    return identity(process.left(process.indexOf(' ')).toLongLong()) == process;
}

QByteArray commandOf(const QByteArray& process) {
    return runTool("ps", {"-o", "command=", "-p", process.left(process.indexOf(' '))});
}

QList<qint64> withDescendants(qint64 root) {
    QList<qint64> found{root};
    const auto lines = runTool("ps", {"-ax", "-o", "pid=", "-o", "ppid="}).split('\n');
    for (qsizetype index = 0; index < found.size(); ++index) {
        for (const QByteArray& line : lines) {
            const auto fields = line.simplified().split(' ');
            if (fields.size() == 2 && fields.at(1).toLongLong() == found.at(index))
                found.append(fields.at(0).toLongLong());
        }
    }
    return found;
}

// The test that ends early: a daemon, an sshd and one open connection.
int endEarly(const QByteArray& ending) {
    // Declared first, so the connection is still open when the fixture ends by itself.
    QProcess client;
    SshFixture fixture;
    // sshd keeps the first value it reads, so this one wins over the fixture's own level.
    fixture.extraServerEnvironment = "\nLogLevel VERBOSE";
    if (!fixture.start(true, false))
        return 90;
    fixture.trust(fixture.hostKey);
    LoopbackDaemon daemon(fixture);
    if (!daemon.start())
        return 91;
    // On Linux the session also leaves a detached process, as installing a daemon does.
    QByteArray command = "echo ready; exec sleep 600";
#ifdef Q_OS_LINUX
    command.prepend("(setsid sleep 600 < /dev/null > /dev/null 2>&1 & echo detached $!); ");
#endif
    client.start("ssh", {"-F", fixture.path("ssh_config"), "-o", "BatchMode=yes", "-o",
                         "RemoteCommand=none", "-o", "ClearAllForwardings=yes", "-o",
                         "PermitLocalCommand=no", "-o", "ControlMaster=no", "-o",
                         "ControlPath=none", "fixture", command});
    QByteArray output;
    while (!output.contains("ready")) {
        if (!client.waitForReadyRead(20000))
            return 92;
        output += client.readAllStandardOutput();
    }
    qint64 detached = 0;
    for (const QByteArray& line : output.split('\n'))
        if (line.startsWith("detached "))
            detached = line.mid(9).trimmed().toLongLong();
    // Everything this process started except the fixture's watcher.
    QByteArray report = fixture.dir.path().toUtf8() + '\n';
    const QList<qint64> connection = withDescendants(fixture.sshd.processId());
    if (connection.size() < 3) // sshd, the connection's own sshd, and the remote command
        return 93;
    const auto watcher = fixture.watcher.processId();
    for (const qint64 pid : withDescendants(getpid())) {
        const QByteArray process = identity(pid);
        if (pid != getpid() && pid != watcher && !process.isEmpty())
            report += process + '\n';
    }
#ifdef Q_OS_LINUX
    const QByteArray process = identity(detached);
    if (process.isEmpty() || withDescendants(getpid()).contains(detached))
        return 96;
    report += process + '\n';
#else
    Q_UNUSED(detached)
#endif
    // The report appears whole, and this test ends once the other side has read it.
    const QString reportPath = qEnvironmentVariable("FAIFOCODE_FIXTURE_REPORT");
    if (!writeFile(reportPath + ".part", report) ||
        !QFile::rename(reportPath + ".part", reportPath))
        return 94;
    if (!QTest::qWaitFor([&] { return QFile::exists(reportPath + ".read"); }, 20000))
        return 95;
    if (ending == "killed")
        raise(SIGKILL);
    if (ending == "exits")
        _exit(3);
    return 1;
}

} // namespace

class SshFixtureTest : public QObject {
    Q_OBJECT

  private slots:
    void aTestThatEndsEarlyLeavesNothingBehind_data() {
        QTest::addColumn<QString>("ending");
        QTest::newRow("killed") << "killed";
        QTest::newRow("exits") << "exits";
        QTest::newRow("fails") << "fails";
    }

    void aTestThatEndsEarlyLeavesNothingBehind() {
        QFETCH(QString, ending);
        // Another test's fixture, which must not be touched.
        SshFixture other;
        if (!other.start())
            QSKIP(qPrintable(other.skip));
        const QByteArray otherServer = identity(other.sshd.processId());
        QVERIFY(!otherServer.isEmpty());

        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString report = directory.filePath("report");
        QVERIFY(writeFile(directory.filePath("CTestTestfile.cmake"),
                          QStringLiteral("add_test(ends_early [==[%1]==])\n"
                                         "set_tests_properties(ends_early PROPERTIES TIMEOUT %2)\n")
                              .arg(QCoreApplication::applicationFilePath())
                              .arg(innerTimeoutSeconds)
                              .toUtf8()));
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert("FAIFOCODE_FIXTURE_ENDING", ending);
        environment.insert("FAIFOCODE_FIXTURE_REPORT", report);
        // The daemon's first line is an info message.
        environment.insert("QT_FORCE_STDERR_LOGGING", "1");

        QProcess ctest;
        ctest.setProcessEnvironment(environment);
        ctest.setWorkingDirectory(directory.path());
        ctest.setProcessChannelMode(QProcess::MergedChannels);
        ctest.start(FAIFOCODE_TEST_CTEST, {"--output-on-failure"});
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(report) || ctest.state() == QProcess::NotRunning,
                                 patience);
        QFile file(report);
        QVERIFY2(file.open(QIODevice::ReadOnly), ctest.readAll().constData());
        QList<QByteArray> processes = file.readAll().trimmed().split('\n');
        const QString fixtureDirectory = QString::fromUtf8(processes.takeFirst());

        // Somebody else's process that names a file of the fixture, and its child.
        QProcess outsider;
        QList<QByteArray> outsiders;
        // Do not leave any behind when this test fails either.
        const auto cleanup = qScopeGuard([&processes, &outsiders] {
            for (const QByteArray& process : processes + outsiders)
                if (runs(process))
                    ::kill(pid_t(process.left(process.indexOf(' ')).toInt()), SIGKILL);
        });
        outsider.start("/bin/sh", {"-c", "sleep 600 & echo $!; wait", "outsider",
                                   fixtureDirectory + "/sshd_config"});
        QVERIFY(outsider.waitForReadyRead(5000));
        outsiders = {identity(outsider.processId()),
                     identity(outsider.readLine().trimmed().toLongLong())};
        QVERIFY(!outsiders.at(0).isEmpty() && !outsiders.at(1).isEmpty());
        QVERIFY(commandOf(outsiders.at(0)).contains(fixtureDirectory.toUtf8() + '/'));

        QElapsedTimer elapsed;
        elapsed.start();
        QVERIFY(writeFile(report + ".read", {}));
        const bool finished = ctest.waitForFinished((innerTimeoutSeconds + 30) * 1000);
        const qint64 milliseconds = elapsed.elapsed();
        const QByteArray output = ctest.readAll();

        QVERIFY(processes.size() >= 5); // the daemon, the ssh client and the three behind sshd

        QVERIFY(finished);
        QVERIFY2(milliseconds < promptMilliseconds,
                 qPrintable(QStringLiteral("ctest took %1 ms").arg(milliseconds)));
        QVERIFY2(output.contains("1 tests failed out of 1"), output.constData());
        // The logs of both are in what ctest prints.
        QVERIFY2(output.contains("Accepted publickey"), output.constData());
        QVERIFY2(output.contains("faifoengine "), output.constData());
        for (const QByteArray& process : processes)
            QTRY_VERIFY2_WITH_TIMEOUT(!runs(process), commandOf(process).constData(), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(fixtureDirectory), 5000);

        for (const QByteArray& process : outsiders)
            QVERIFY2(runs(process), process.constData());
        QVERIFY(runs(otherServer));
        QVERIFY(QFile::exists(other.path("sshd_config")));
    }
};

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    const QByteArray ending = qgetenv("FAIFOCODE_FIXTURE_ENDING");
    if (!ending.isEmpty())
        return endEarly(ending);
    SshFixtureTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "SshFixtureTest.moc"
