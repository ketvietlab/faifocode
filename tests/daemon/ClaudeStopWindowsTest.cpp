// Stop on Windows: what a turn's commands started is gone when the turn reports stopped, also
// after the shell between the CLI and a command has exited. The real adapter, sidecar and Job
// Objects; the SDK and the CLI are stand-ins, so no account and no model are used.
#include "platform/ChildProcessJobs.h"
#include "providers/ClaudeAdapter.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonObject>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <qt_windows.h>

using faifocode::daemon::ChildProcessJobs;
using faifocode::daemon::ClaudeAdapter;

namespace {
// Like the SDK: the CLI starts through the sidecar's spawn hook, or by the SDK itself when the
// sidecar gives none, and aborting the query ends the CLI only. Its query ends with the CLI.
const char* const sdkSource = R"JS(
import { spawn } from 'node:child_process';
import { once } from 'node:events';
import { fileURLToPath } from 'node:url';
export function query({ prompt, options }) {
  const launch = options.spawnClaudeCodeProcess ?? (({ command, args, cwd, env }) =>
    spawn(command, args, { cwd, env, stdio: ['pipe', 'pipe', 'ignore'], windowsHide: true }));
  const child = launch({ command: process.execPath,
    args: [fileURLToPath(new URL('./cli.mjs', import.meta.url))],
    cwd: options.cwd, env: process.env, signal: new AbortController().signal });
  options.abortController.signal.addEventListener('abort', () => child.kill());
  const exited = once(child, 'exit');
  return {
    async interrupt() {},
    close() { child.stdin.end(); },
    async *[Symbol.asyncIterator]() {
      for await (const message of prompt) {
        const text = message.message.content;
        child.stdin.write(text + '\n');
        yield { type: 'system', subtype: 'init', session_id: 'history' };
        if (text === 'run') { await exited; throw new Error('Claude Code process exited'); }
        yield { type: 'result', subtype: 'success', session_id: 'history',
          user_message_uuid: message.uuid, result: 'ok' };
      }
    },
  };
}
)JS";

// "run" starts two commands as Claude Code's Bash tool does, through cmd.exe: one whose shell
// waits for it, and one whose shell exits at once and leaves it without a parent.
const char* const cliSource = R"JS(
import { spawn } from 'node:child_process';
import { createInterface } from 'node:readline';
import path from 'node:path';
createInterface({ input: process.stdin }).on('line', line => {
  if (line !== 'run') return;
  const script = path.join(process.cwd(), 'command.ps1');
  for (const [name, start] of [['chain', []], ['orphan', ['start', '""', '/b']]]) {
    const command = [...start, 'powershell.exe', '-NoProfile', '-ExecutionPolicy', 'Bypass',
      '-File', `"${script}"`, '-Name', name].join(' ');
    spawn('cmd.exe', ['/d', '/s', '/c', `"${command}"`],
      { stdio: 'ignore', windowsHide: true, windowsVerbatimArguments: true });
  }
});
process.stdin.on('end', () => process.exit(0));
)JS";

const char* const commandSource = R"PS(
param([string]$Name)
Set-Content -LiteralPath (Join-Path $PSScriptRoot "$Name.pid") -Value $PID
Start-Sleep -Seconds 120
)PS";

bool write(const QString& path, const QByteArray& content) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
}

bool isRunning(qint64 pid) {
    const HANDLE process = ::OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
    if (process == nullptr)
        return false;
    const bool running = ::WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    ::CloseHandle(process);
    return running;
}

// Ends a command the test expected to be gone, so a failure leaves nothing behind.
void endProcess(qint64 pid) {
    const HANDLE process = ::OpenProcess(PROCESS_TERMINATE, FALSE, static_cast<DWORD>(pid));
    if (process == nullptr)
        return;
    ::TerminateProcess(process, 1);
    ::CloseHandle(process);
}
} // namespace

class ClaudeStopWindowsTest final : public QObject {
    Q_OBJECT

  private slots:
    void stopEndsTheCommandsAndTheNextTurnRuns() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QDir root(directory.path());
        const QDir source(QStringLiteral(FAIFOCODE_SIDECAR_SOURCE));
        const auto sources = source.entryList({QStringLiteral("*.mjs")}, QDir::Files);
        QVERIFY(!sources.isEmpty());
        for (const QString& name : sources)
            QVERIFY(QFile::copy(source.filePath(name), root.filePath(name)));
        const QString package = root.filePath("node_modules/@anthropic-ai/claude-agent-sdk");
        QVERIFY(QDir().mkpath(package));
        QVERIFY(write(package + "/package.json", R"({"type":"module","exports":"./sdk.mjs"})"));
        QVERIFY(write(package + "/sdk.mjs", sdkSource));
        QVERIFY(write(package + "/cli.mjs", cliSource));
        QVERIFY(write(root.filePath("command.ps1"), commandSource));

        ClaudeAdapter adapter(root.filePath("index.mjs"));
        QSignalSpy events(&adapter, &ClaudeAdapter::canonicalEvent);
        const auto count = [&events](const QString& type) {
            int found = 0;
            for (const auto& event : std::as_const(events))
                found += event.at(1).toString() == type;
            return found;
        };
        const auto lastPayload = [&events](const QString& type) {
            for (auto event = events.crbegin(); event != events.crend(); ++event)
                if (event->at(1).toString() == type)
                    return event->at(2).toJsonObject();
            return QJsonObject{};
        };
        const auto pidIn = [&root](const QString& name) {
            QFile file(root.filePath(name + ".pid"));
            return file.open(QIODevice::ReadOnly) ? file.readAll().trimmed().toLongLong() : 0;
        };
        const auto call = [&adapter](const QString& method, QJsonObject params) {
            params.insert("sessionId", "stop");
            adapter.call(method, params, [](const QJsonObject&, const QString& error) {
                QVERIFY2(error.isEmpty(), qPrintable(error));
            });
        };

        QElapsedTimer timer;
        call("turn/start", {{"prompt", "run"}, {"cwd", directory.path()}});
        QTRY_VERIFY_WITH_TIMEOUT(pidIn("chain") > 0 && pidIn("orphan") > 0, 60000);
        const qint64 chain = pidIn("chain");
        const qint64 orphan = pidIn("orphan");
        const auto cleanup = qScopeGuard([&] {
            endProcess(chain);
            endProcess(orphan);
            adapter.stop();
        });
        QVERIFY(isRunning(chain));
        QVERIFY(isRunning(orphan));

        timer.start();
        call("turn/interrupt", {});
        QTRY_COMPARE_WITH_TIMEOUT(count("turn.completed"), 1, 20000);
        // Nothing of the turn is left the moment it reports stopped.
        QVERIFY2(!isRunning(chain), "the command behind a waiting shell survived Stop");
        QVERIFY2(!isRunning(orphan), "the command whose shell had exited survived Stop");
        qInfo("Stop to turn.completed: %lld ms", timer.elapsed());
        QCOMPARE(lastPayload("turn.completed").value("status").toString(),
                 QStringLiteral("interrupted"));
        QCOMPARE(count("provider.runtime"), 0);
        QCOMPARE(count("runtime.error"), 0);

        timer.start();
        call("turn/start", {{"prompt", "plain"}, {"cwd", directory.path()}, {"resume", "history"}});
        QTRY_COMPARE_WITH_TIMEOUT(count("turn.completed"), 2, 20000);
        qInfo("Next turn: %lld ms", timer.elapsed());
        QCOMPARE(lastPayload("turn.completed").value("status").toString(),
                 QStringLiteral("completed"));
    }

    // A PID that is not the sidecar's own is never put in a job.
    void onlyDescendantsAreAttached() {
        QProcess other;
        other.start("cmd.exe", {"/d", "/c", "ping", "-n", "30", "127.0.0.1"});
        QVERIFY(other.waitForStarted());
        const auto cleanup = qScopeGuard([&other] {
            other.kill();
            other.waitForFinished();
        });
        ChildProcessJobs jobs;
        QVERIFY(!jobs.attach(QCoreApplication::applicationPid(), other.processId()));
        QVERIFY(!jobs.attach(other.processId(), other.processId()));
        QVERIFY(jobs.attach(other.processId(), QCoreApplication::applicationPid()));

        bool done = false;
        bool ended = false;
        jobs.terminate(other.processId(), [&](const bool terminated) {
            done = true;
            ended = terminated;
        });
        QTRY_VERIFY(done);
        QVERIFY(ended);
        QVERIFY(other.waitForFinished(5000));
    }
};

QTEST_GUILESS_MAIN(ClaudeStopWindowsTest)
#include "ClaudeStopWindowsTest.moc"
