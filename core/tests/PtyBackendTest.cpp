// Backend-level checks for PtyProcess that hold on every platform: ConPTY on Windows, forkpty
// elsewhere. The shell is the platform default (SHELL is pinned to a known one for determinism).
#include "terminal/PtyProcess.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#if defined(Q_OS_WIN)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdio>
#endif

namespace faifocode {
namespace {

#if defined(Q_OS_WIN)
constexpr auto kNewline = "\r\n";
#else
constexpr auto kNewline = "\n";
#endif

class PtyBackendTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        // FAIFOCODE_TEST_SHELL runs the same checks against another shell, e.g. PowerShell.
        if (const QByteArray shell = qgetenv("FAIFOCODE_TEST_SHELL"); !shell.isEmpty()) {
            qputenv("SHELL", shell);
            return;
        }
#if defined(Q_OS_WIN)
        qputenv("SHELL", qEnvironmentVariable("COMSPEC").toLocal8Bit());
#else
        qputenv("SHELL", "/bin/sh");
#endif
    }

    void echoesOutputAndReportsExitCode() {
        PtyProcess process;
        QByteArray output;
        connect(&process, &PtyProcess::outputReceived, this,
                [&output](const QByteArray& bytes) { output.append(bytes); });
        QSignalSpy exitSpy(&process, &PtyProcess::exited);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());

        QVERIFY(process.start(directory.path(), 24, 80));
        QVERIFY(process.isRunning());
        QVERIFY(!process.shellPath().isEmpty());
        process.send(QByteArray("echo faifocode-pty-ok") + kNewline + "exit 7" + kNewline);

        QTRY_COMPARE_WITH_TIMEOUT(exitSpy.count(), 1, 15000);
        QCOMPARE(exitSpy.takeFirst().at(0).toInt(), 7);
        QVERIFY(!process.isRunning());
        QVERIFY2(output.contains("faifocode-pty-ok"), output.constData());
    }

    void startsInRequestedDirectory() {
        PtyProcess process;
        QByteArray output;
        connect(&process, &PtyProcess::outputReceived, this,
                [&output](const QByteArray& bytes) { output.append(bytes); });
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString marker = QFileInfo(directory.path()).fileName();

        QVERIFY(process.start(directory.path(), 24, 80));
#if defined(Q_OS_WIN)
        process.send(QByteArray("cd") + kNewline);
#else
        process.send(QByteArray("pwd") + kNewline);
#endif
        QTRY_VERIFY_WITH_TIMEOUT(output.contains(marker.toLocal8Bit()), 15000);
        process.stop();
    }

    void resizeIsReportedToTheShell() {
#if defined(Q_OS_WIN)
        constexpr auto query = "mode con";
#else
        constexpr auto query = "stty size";
#endif
        PtyProcess process;
        QByteArray output;
        connect(&process, &PtyProcess::outputReceived, this,
                [&output](const QByteArray& bytes) { output.append(bytes); });
        QVERIFY(process.start(QDir::tempPath(), 24, 80));
        process.resizeTerminal(31, 97);
        // A cold shell can take seconds to start, so ask again until it answers.
        const auto answered = [&output] {
#if defined(Q_OS_WIN)
            return QRegularExpression(QStringLiteral(R"(Lines:\s*31\s+Columns:\s*97)"))
                .match(QString::fromLocal8Bit(output))
                .hasMatch();
#else
            return output.contains("31 97");
#endif
        };
        QElapsedTimer waited;
        waited.start();
        while (!answered() && waited.elapsed() < 45000) {
            process.send(QByteArray(query) + kNewline);
            QTest::qWait(1000);
        }
        QVERIFY2(answered(), output.constData());
        process.stop();
    }

    void stopEndsTheChildAndIsIdempotent() {
        PtyProcess process;
        QSignalSpy exitSpy(&process, &PtyProcess::exited);
        QVERIFY(process.start(QDir::tempPath(), 24, 80));
        QVERIFY(process.isRunning());
        process.stop();
        QVERIFY(!process.isRunning());
        process.stop();
        process.send("ignored");
        QTest::qWait(300);
        QCOMPARE(exitSpy.count(), 0);
    }

#if defined(Q_OS_WIN)
    void controlCInterruptsTheForegroundCommand() {
        const QString shellName =
            QFileInfo(qEnvironmentVariable("SHELL")).completeBaseName().toLower();
        const bool powerShell =
            shellName == QLatin1String("powershell") || shellName == QLatin1String("pwsh");
        PtyProcess process;
        QByteArray output;
        connect(&process, &PtyProcess::outputReceived, this,
                [&output](const QByteArray& bytes) { output.append(bytes); });
        QVERIFY(process.start(QDir::tempPath(), 24, 80));
        // The marker is assembled by the shell, so the echoed command line cannot match it.
        process.send(QByteArray(powerShell ? "$a='KP_'" : "set A=KP_") + kNewline);
        process.send(powerShell ? QByteArray("echo \"${a}READY\"; Start-Sleep 60")
                                : QByteArray("echo %A%READY& ping -n 60 127.0.0.1 >nul"));
        process.send(kNewline);
        QTRY_VERIFY_WITH_TIMEOUT(output.contains("KP_READY"), 30000);
        QTest::qWait(1500);
        output.clear();
        process.send(QByteArray(1, '\x03'));
        QTest::qWait(500);
        process.send(powerShell ? QByteArray("echo \"${a}AFTER\"") : QByteArray("echo %A%AFTER"));
        process.send(kNewline);
        QTRY_VERIFY2_WITH_TIMEOUT(output.contains("KP_AFTER"), output.constData(), 15000);
        process.stop();
    }

    void stopEndsDescendantProcesses() {
        PtyProcess process;
        QByteArray output;
        connect(&process, &PtyProcess::outputReceived, this,
                [&output](const QByteArray& bytes) { output.append(bytes); });
        QVERIFY(process.start(QDir::tempPath(), 24, 80));
        // A detached grandchild of the shell; it must still die with the terminal.
        const QString shellName =
            QFileInfo(qEnvironmentVariable("SHELL")).completeBaseName().toLower();
        const bool powerShell =
            shellName == QLatin1String("powershell") || shellName == QLatin1String("pwsh");
        const QByteArray script =
            "$p = Start-Process ping -ArgumentList '-t','127.0.0.1' -PassThru -WindowStyle "
            "Hidden; Write-Output ('KP_CHILD=' + $p.Id + '=')";
        // cmd.exe needs a PowerShell child to run it; PowerShell runs it directly.
        process.send((powerShell ? script : "powershell -NoProfile -Command \"" + script + "\"") +
                     kNewline);
        static const QRegularExpression pidLine(QStringLiteral("KP_CHILD=(\\d+)="));
        QTRY_VERIFY_WITH_TIMEOUT(pidLine.match(QString::fromLocal8Bit(output)).hasMatch(), 30000);
        const DWORD pid = pidLine.match(QString::fromLocal8Bit(output)).captured(1).toULong();
        HANDLE child = ::OpenProcess(SYNCHRONIZE, FALSE, pid);
        QVERIFY(child != nullptr);
        QCOMPARE(::WaitForSingleObject(child, 0), static_cast<DWORD>(WAIT_TIMEOUT));
        process.stop();
        const DWORD waited = ::WaitForSingleObject(child, 10000);
        ::CloseHandle(child);
        QCOMPARE(waited, static_cast<DWORD>(WAIT_OBJECT_0));
    }
#endif

    void runsTheLaunchCommandWithItsEnvironment() {
        PtyProcess process;
        QByteArray output;
        connect(&process, &PtyProcess::outputReceived, this,
                [&output](const QByteArray& bytes) { output.append(bytes); });
        QSignalSpy exitSpy(&process, &PtyProcess::exited);
#if defined(Q_OS_WIN)
        const QString shellName =
            QFileInfo(qEnvironmentVariable("SHELL")).completeBaseName().toLower();
        const QString command =
            shellName == QLatin1String("cmd")
                ? QStringLiteral("echo [%KP_VALUE%] \"two words\"& exit 3")
                : QStringLiteral("echo \"[$env:KP_VALUE]\" '\"two words\"'; exit 3");
#else
        const QString command = QStringLiteral("echo \"[$KP_VALUE]\" '\"two words\"'; exit 3");
#endif
        // Everything after the first = is the value.
        process.setLaunch({command, {QStringLiteral("KP_VALUE=a=b c")}});
        QVERIFY(process.start(QDir::tempPath(), 24, 80));
        QTRY_COMPARE_WITH_TIMEOUT(exitSpy.count(), 1, 30000);
        QCOMPARE(exitSpy.takeFirst().at(0).toInt(), 3);
        QVERIFY2(output.contains("[a=b c]"), output.constData());
        QVERIFY2(output.contains("\"two words\""), output.constData());

        // The next start uses what was set last: the plain shell again.
        output.clear();
        process.setLaunch({});
        QVERIFY(process.start(QDir::tempPath(), 24, 80));
        process.send(QByteArray("exit 4") + kNewline);
        QTRY_COMPARE_WITH_TIMEOUT(exitSpy.count(), 1, 30000);
        QCOMPARE(exitSpy.takeFirst().at(0).toInt(), 4);
    }

#if !defined(Q_OS_WIN)
    void passesAccentedLettersUnchanged() {
        PtyProcess process;
        QByteArray output;
        connect(&process, &PtyProcess::outputReceived, this,
                [&output](const QByteArray& bytes) { output.append(bytes); });
        QSignalSpy exitSpy(&process, &PtyProcess::exited);
        // One code point for the letter with its accent (NFC), as a keyboard types it.
        const QString text = QStringLiteral("ch\u00e0o");
        process.setLaunch({QStringLiteral("printf '<%s>[%s]' '%1' \"$KP_VALUE\"").arg(text),
                           { QStringLiteral("KP_VALUE=") + text }});
        QVERIFY(process.start(QDir::tempPath(), 24, 80));
        QTRY_COMPARE_WITH_TIMEOUT(exitSpy.count(), 1, 30000);
        QCOMPARE(exitSpy.takeFirst().at(0).toInt(), 0);
        QVERIFY2(output.contains("<ch\xc3\xa0o>"), output.toHex(' ').constData());
        QVERIFY2(output.contains("[ch\xc3\xa0o]"), output.toHex(' ').constData());
    }
#endif

#if defined(Q_OS_WIN)
    void keepsQuotesAndBackslashesInTheLaunchCommand_data() {
        QTest::addColumn<QString>("shell");
        QTest::addColumn<QString>("command");
        QTest::addColumn<QString>("expected");

        // A quote after a backslash, a double backslash and a backslash before other text.
        const QString text = QStringLiteral(R"(["a\" b\\c C:\d\])");
        const QString cmd = qEnvironmentVariable("COMSPEC");
        QTest::newRow("cmd") << cmd << QStringLiteral("echo %1& echo [%KP_VALUE%]").arg(text)
                             << text;
        QTest::newRow("cmd, last backslash")
            << cmd << QStringLiteral("echo [%KP_VALUE%]& echo KP_END\\")
            << QStringLiteral("KP_END\\");

        const QString powerShell = QStandardPaths::findExecutable(QStringLiteral("powershell.exe"));
        QTest::newRow("PowerShell")
            << powerShell << QStringLiteral("Write-Output '%1' \"[$env:KP_VALUE]\"").arg(text)
            << text;
        QTest::newRow("PowerShell, last backslash")
            << powerShell << QStringLiteral("Write-Output \"[$env:KP_VALUE]\" KP_END\\")
            << QStringLiteral("KP_END\\");

        // Not the bash.exe in PATH, which can be the one that starts WSL.
        const QString bash =
            qEnvironmentVariable("ProgramFiles") + QStringLiteral("/Git/bin/bash.exe");
        QTest::newRow("Git Bash") << bash
                                  << QStringLiteral("printf '%s\\n' '%1' \"[$KP_VALUE]\"").arg(text)
                                  << text;
        QTest::newRow("Git Bash, last backslash")
            << bash << QStringLiteral("echo \"[$KP_VALUE]\"; echo KP_END\\\\")
            << QStringLiteral("KP_END\\");

        // This program as the shell: main() prints the command it was given.
        const QString probe = QCoreApplication::applicationFilePath();
        QTest::newRow("native shell") << probe << text << text;
        QTest::newRow("native shell, last backslash")
            << probe << QStringLiteral("KP_END\\") << QStringLiteral("KP_END\\");
    }

    void keepsQuotesAndBackslashesInTheLaunchCommand() {
        QFETCH(QString, shell);
        QFETCH(QString, command);
        QFETCH(QString, expected);
        if (!QFileInfo(shell).isFile()) {
            QSKIP("This shell is not installed.");
        }
        const QByteArray previousShell = qgetenv("SHELL");
        const auto restoreShell = qScopeGuard([&] { qputenv("SHELL", previousShell); });
        qputenv("SHELL", shell.toLocal8Bit());

        PtyProcess process;
        QByteArray output;
        connect(&process, &PtyProcess::outputReceived, this,
                [&output](const QByteArray& bytes) { output.append(bytes); });
        QSignalSpy exitSpy(&process, &PtyProcess::exited);
        const QString value = QStringLiteral(R"(v "q\" \w)");
        const QString entry = QStringLiteral("KP_VALUE=") + value;
        process.setLaunch({command, { entry }});
        QVERIFY(process.start(QDir::tempPath(), 24, 200));
        QTRY_COMPARE_WITH_TIMEOUT(exitSpy.count(), 1, 60000);

        // A window title can name the command, so only the text the shell printed counts.
        static const QRegularExpression title(QStringLiteral("\x1b\\][^\x07\x1b]*(\x07|\x1b\\\\)"));
        const QString printed = QString::fromLocal8Bit(output).remove(title);
        QVERIFY2(printed.contains(expected), output.constData());
        QVERIFY2(printed.contains(QLatin1Char('[') + value + QLatin1Char(']')), output.constData());
        QCOMPARE(exitSpy.takeFirst().at(0).toInt(), 0);
    }
#endif

    void rejectsMissingWorkingDirectory() {
        PtyProcess process;
        QSignalSpy errorSpy(&process, &PtyProcess::errorOccurred);
        QVERIFY(!process.start(QDir::tempPath() + QStringLiteral("/faifocode-no-such-dir-xyz"), 24,
                               80));
        QCOMPARE(errorSpy.count(), 1);
        QVERIFY(!process.isRunning());
    }
};

} // namespace
} // namespace faifocode

int main(int argc, char* argv[]) {
#if defined(Q_OS_WIN)
    // Started as a shell by keepsQuotesAndBackslashesInTheLaunchCommand().
    if (argc >= 3 && qstrcmp(argv[1], "-i") == 0 && qstrcmp(argv[2], "-c") == 0) {
        for (int index = 3; index < argc; ++index) {
            std::printf("%s\n", argv[index]);
        }
        std::printf("[%s]\n", qgetenv("KP_VALUE").constData());
        return 0;
    }
#endif
    QCoreApplication application(argc, argv);
    faifocode::PtyBackendTest test;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&test, argc, argv);
}

#include "PtyBackendTest.moc"
