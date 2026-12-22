// Managed process jobs on Windows: the executor, its job objects, the daemon-side client and the
// runtime. Every process these tests stop is one they started, matched by PID and creation time.
#include "runtime/executor/NativeJobWindows.h"
#include "OwnerOnlyAccess.h"
#include "platform/ProcessTree.h"
#include "runtime/ManagedTaskRuntime.h"
#include "runtime/executor/NativeJobClient.h"
#include "runtime/executor/NativeJobControlAddress.h"
#include "runtime/executor/NativeProcessIdentity.h"
#include "storage/BackgroundTaskLedger.h"
#include "storage/BackgroundTaskOutput.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QProcess>
#include <QScopeGuard>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>
#include <aclapi.h>
#include <sddl.h>

using namespace faifocode::daemon;
using namespace faifocode::daemon::executor;

namespace {
const QString executorPath = QStringLiteral(FAIFOCODE_JOB_EXECUTOR_PATH);
const QString fixturePath = QStringLiteral(FAIFOCODE_JOB_FIXTURE_PATH);

QString uniqueId() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }

QByteArray readFile(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QJsonObject receiptIn(const QString& directory) {
    return QJsonDocument::fromJson(readFile(directory + "/executor.json")).object();
}

bool exited(const NativeProcessIdentity& identity) {
    const auto current = inspect(identity.pid);
    return !current || current->zombie || current->birth != identity.birth;
}

NativeProcessIdentity identityFrom(const QJsonObject& value) {
    return {value.value("pid").toInteger(), 0, 0, value.value("birth").toString()};
}

// The identity of the process whose PID a workload wrote to `path`.
std::optional<NativeProcessIdentity> identityInFile(const QString& path) {
    return inspect(readFile(path).toLongLong());
}

// A job directory the executor accepts, and a separate working directory for the workload.
struct Directories {
    QTemporaryDir base;
    QString job;
    QString workspace;
    Directories() {
        const auto root = QFileInfo(base.path()).canonicalFilePath();
        job = root + "/job";
        workspace = root + "/work";
        QDir().mkdir(job);
        QDir().mkdir(workspace);
        remoteRestricted = faifocode::remote::restrictToCurrentUser(job, true);
    }
    bool remoteRestricted{false};
};

struct Job {
    Directories directories;
    QString taskId{uniqueId()};
    QString lease{uniqueId()};
    std::unique_ptr<NativeJobClient> client;
    QJsonObject running;
    QJsonObject done;
    bool commit{true};
    QString error;

    ~Job() {
        if (client && done.isEmpty()) {
            client->stop("cancelled");
            waitForDone(8000);
        }
        finish();
    }

    NativeJobClient::Event sink() {
        return [this](const QJsonObject& event) {
            if (event.value("event") == "running")
                running = event;
            if (event.value("event") == "done")
                done = event;
        };
    }
    bool start(const QJsonObject& command, qint64 timeout = 60000) {
        auto execution = command;
        if (!execution.contains("cwd"))
            execution.insert("cwd", directories.workspace);
        if (!execution.contains("env_delta"))
            execution.insert("env_delta", QJsonObject{});
        client = std::make_unique<NativeJobClient>(executorPath, directories.job, taskId, lease);
        return client->start(
            execution, timeout, [this](const QJsonObject&) { return commit; }, sink(), &error);
    }
    bool run(const QStringList& arguments, qint64 timeout = 60000) {
        return start({{"argv", QJsonArray::fromStringList(QStringList{fixturePath} + arguments)}},
                     timeout);
    }
    bool waitForDone(int milliseconds = 30000) {
        QElapsedTimer timer;
        timer.start();
        while (done.isEmpty() && timer.elapsed() < milliseconds)
            QTest::qWait(20);
        return !done.isEmpty();
    }
    // Lets the supervisor leave, so that its directory can be removed.
    void finish() {
        if (!client)
            return;
        const auto supervisor =
            identityFrom(receiptIn(directories.job).value("supervisor_identity").toObject());
        if (!done.isEmpty())
            client->acknowledge();
        QElapsedTimer timer;
        timer.start();
        while (supervisor.pid > 0 && !exited(supervisor) && timer.elapsed() < 8000)
            QTest::qWait(20);
        if (supervisor.pid > 0 && !exited(supervisor)) {
            // Test-owned: the identity is from this job's own receipt, birth checked.
            QString ignored;
            signalIdentity(supervisor, 0, &ignored);
        }
        client.reset();
    }
    QByteArray output() const {
        QByteArray bytes;
        const auto name = uniqueId();
        {
            auto database = QSqlDatabase::addDatabase("QSQLITE", name);
            database.setDatabaseName(directories.job + "/output.sqlite");
            if (database.open()) {
                BackgroundTaskOutput reader(database);
                bytes = reader.read(taskId).bytes;
            }
        }
        QSqlDatabase::removeDatabase(name);
        return bytes.replace("\r\n", "\n");
    }
};

// Every allow entry of a kernel object's access list, as SID strings.
bool onlyCurrentUser(HANDLE object) {
    HANDLE token = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    DWORD needed = 0;
    ::GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
    QByteArray buffer(qsizetype(needed), '\0');
    const bool read = ::GetTokenInformation(token, TokenUser, buffer.data(), needed, &needed);
    ::CloseHandle(token);
    if (!read)
        return false;
    const PSID user = reinterpret_cast<const TOKEN_USER*>(buffer.constData())->User.Sid;
    PACL acl = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (::GetSecurityInfo(object, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr,
                          &acl, nullptr, &descriptor) != ERROR_SUCCESS)
        return false;
    bool only = acl != nullptr && acl->AceCount > 0;
    for (WORD index = 0; only && index < acl->AceCount; ++index) {
        void* entry = nullptr;
        only = ::GetAce(acl, index, &entry);
        if (!only)
            break;
        auto* ace = static_cast<ACCESS_ALLOWED_ACE*>(entry);
        if (ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE &&
            !::EqualSid(reinterpret_cast<PSID>(&ace->SidStart), user)) {
            LPWSTR text = nullptr;
            if (::ConvertSidToStringSidW(reinterpret_cast<PSID>(&ace->SidStart), &text)) {
                qWarning() << "also allowed:" << QString::fromWCharArray(text) << ace->Mask;
                ::LocalFree(text);
            }
            only = false;
        }
    }
    ::LocalFree(descriptor);
    return only;
}
} // namespace

class NativeJobWindowsTest final : public QObject {
    Q_OBJECT
  private slots:
    void argvRunsWithLiteralArgumentsOutputAndExitCode() {
        Job job;
        QVERIFY(job.directories.remoteRestricted);
        QVERIFY2(job.run({"echo", "xin chào", "a b", "\"quoted\"", "100%", "a&b"}),
                 qPrintable(job.error));
        QVERIFY(job.waitForDone());
        QCOMPARE(job.done.value("state").toString(), "completed");
        QCOMPARE(job.done.value("exit_code").toInt(-1), 0);
        QCOMPARE(job.done.value("containment_mode").toString(), "native_best_effort");
        QCOMPARE(job.done.value("cleanup_status").toString(), "verified");
        QCOMPARE(job.done.value("cleanup_verification").toString(), "job_object_empty");
        QCOMPARE(job.output(), QByteArray("[xin chào]\n[a b]\n[\"quoted\"]\n[100%]\n[a&b]\n"));
    }

    void nonzeroExitIsAFailureThatKeepsItsCode() {
        Job job;
        QVERIFY2(job.run({"exit", "7"}), qPrintable(job.error));
        QVERIFY(job.waitForDone());
        QCOMPARE(job.done.value("state").toString(), "failed");
        QCOMPARE(job.done.value("exit_code").toInt(-1), 7);
    }

    void shellCommandRunsOneLineOfCmdInUtf8() {
        Job job;
        const auto line = "echo \"tiếng Việt\" \"a&b\" %T6_VALUE%&& echo second& exit /b 3";
        QVERIFY2(job.start({{"shell_command", line},
                            {"env_delta", QJsonObject{{"T6_VALUE", "expanded"}}}}),
                 qPrintable(job.error));
        QVERIFY(job.waitForDone());
        QCOMPARE(job.done.value("exit_code").toInt(-1), 3);
        QVERIFY2(job.output().contains("\"tiếng Việt\" \"a&b\" expanded"),
                 job.output().constData());
        QVERIFY(job.output().contains("second"));
    }

    void commandWrapperRunsFromTheWorkingDirectory() {
        Job job;
        QFile wrapper(job.directories.workspace + "/hello.cmd");
        QVERIFY(wrapper.open(QIODevice::WriteOnly));
        wrapper.write("@echo off\r\necho hello %~1\r\n");
        wrapper.close();
        QVERIFY2(job.start({{"argv", QJsonArray{"./hello.cmd", "two words"}}}),
                 qPrintable(job.error));
        QVERIFY(job.waitForDone());
        QCOMPARE(job.done.value("state").toString(), "completed");
        QVERIFY2(job.output().contains("hello two words"), job.output().constData());
    }

    void bareNamesAreSearchedOnTheJobsPathOnly() {
        const auto name = QFileInfo(fixturePath).fileName();
        {
            Job job;
            QVERIFY(QFile::copy(fixturePath, job.directories.workspace + "/only-here.exe"));
            QVERIFY2(job.start({{"argv", QJsonArray{"only-here", "exit", "0"}}}),
                     qPrintable(job.error));
            QVERIFY(job.waitForDone());
            // A program that cannot be found is a failed spawn, not a lost job.
            QCOMPARE(job.done.value("state").toString(), "failed");
            QCOMPARE(job.done.value("error").toString(), "spawn_failed");
            QCOMPARE(job.done.value("cleanup_status").toString(), "not_required");
            QVERIFY(!job.done.value("root_started").toBool());
        }
        Job job;
        const auto path = QDir::toNativeSeparators(QFileInfo(fixturePath).absolutePath()) + ';' +
                          qEnvironmentVariable("PATH");
        QVERIFY2(job.start({{"argv", QJsonArray{name, "exit", "0"}},
                            {"env_delta", QJsonObject{{"PATH", path}}}}),
                 qPrintable(job.error));
        QVERIFY(job.waitForDone());
        QCOMPARE(job.done.value("state").toString(), "completed");
    }

    void workloadDoesNotRunUntilTheHandshakeIsCommitted() {
        Job job;
        job.commit = false;
        const auto marker = job.directories.workspace + "/must-not-run";
        QVERIFY2(job.run({"touch", marker}), qPrintable(job.error));
        QVERIFY(job.waitForDone());
        QVERIFY(!job.done.value("root_started").toBool());
        QCOMPARE(job.done.value("state").toString(), "interrupted");
        QVERIFY(!QFileInfo::exists(marker));
    }

    void stopEndsTheWholeTree() {
        Job job;
        QVERIFY2(job.run({"tree", job.directories.workspace}), qPrintable(job.error));
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(job.directories.workspace + "/root.pid"), 20000);
        const auto root = identityInFile(job.directories.workspace + "/root.pid");
        const auto grandchild = identityInFile(job.directories.workspace + "/grandchild.pid");
        QVERIFY(root && grandchild);
        job.client->stop("cancelled");
        QVERIFY(job.waitForDone());
        QCOMPARE(job.done.value("state").toString(), "cancelled");
        QCOMPARE(job.done.value("cleanup_verification").toString(), "job_object_empty");
        QVERIFY(exited(*root));
        QVERIFY(exited(*grandchild));
        // The workload asked for breakaway from its job and was refused.
        QVERIFY2(job.output().contains("breakaway=5\n"), job.output().constData());
    }

    void timeoutEndsTheWholeTree() {
        Job job;
        QVERIFY2(job.run({"tree", job.directories.workspace}, 5000), qPrintable(job.error));
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(job.directories.workspace + "/root.pid"), 4000);
        const auto grandchild = identityInFile(job.directories.workspace + "/grandchild.pid");
        QVERIFY(grandchild);
        QVERIFY(job.waitForDone());
        QCOMPARE(job.done.value("state").toString(), "timed_out");
        QVERIFY(exited(*grandchild));
    }

    void leftoversEndWithTheRootAndItsExitCodeStands() {
        Job job;
        QVERIFY2(job.run({"orphan", job.directories.workspace}), qPrintable(job.error));
        QVERIFY(job.waitForDone());
        QCOMPARE(job.done.value("state").toString(), "completed");
        QCOMPARE(job.done.value("exit_code").toInt(-1), 0);
        QCOMPARE(job.done.value("cleanup_verification").toString(), "job_object_empty");
        const auto grandchild = identityInFile(job.directories.workspace + "/grandchild.pid");
        QVERIFY(!grandchild || grandchild->zombie);
    }

    void workloadHoldsNoneOfTheExecutorsHandles() {
        Job job;
        QVERIFY2(job.run({"handles", job.directories.job}), qPrintable(job.error));
        QVERIFY(job.waitForDone());
        QCOMPARE(job.output(), QByteArray("clean\n"));
    }

    void onlyStandardHandlesAreInherited() {
        SECURITY_ATTRIBUTES inheritable{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        const HANDLE event = ::CreateEventW(&inheritable, TRUE, FALSE, nullptr);
        QVERIFY(event != nullptr);
        const QStringList arguments{"inherited", QString::number(quintptr(event))};
        {
            // Without the restriction the handle does arrive, so the check below can fail.
            QProcess process;
            process.start(fixturePath, arguments);
            QVERIFY(process.waitForFinished(10000));
            QCOMPARE(process.readAllStandardOutput().trimmed(), QByteArray("set"));
        }
        QVERIFY(::ResetEvent(event));
        QProcess process;
        const auto inheritance = NativeJobInheritance::apply(process, 0);
        process.start(fixturePath, arguments);
        QVERIFY(process.waitForFinished(10000));
        QVERIFY(inheritance->restricted());
        QCOMPARE(process.readAllStandardOutput().trimmed(), QByteArray("no handle"));
        QCOMPARE(::WaitForSingleObject(event, 0), DWORD(WAIT_TIMEOUT));
        ::CloseHandle(event);
    }

    void jobDirectoryAndControlPipeAllowTheCurrentUserOnly() {
        QTemporaryDir open;
        QVERIFY(!privateToCurrentUser(open.path()));
        NativeJobClient refused(executorPath, QFileInfo(open.path()).canonicalFilePath(),
                                uniqueId(), uniqueId());
        QString error;
        QVERIFY(!refused.start(
            {{"argv", QJsonArray{fixturePath, "exit", "0"}}}, 10000,
            [](const QJsonObject&) { return true; }, [](const QJsonObject&) {}, &error));

        Job job;
        QVERIFY(privateToCurrentUser(job.directories.job));
        QVERIFY2(job.run({"tree", job.directories.workspace}), qPrintable(job.error));
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(job.directories.workspace + "/root.pid"), 20000);
        QLocalSocket other;
        other.connectToServer(controlAddress(job.directories.job, job.lease));
        QVERIFY(other.waitForConnected(5000));
        QVERIFY(onlyCurrentUser(reinterpret_cast<HANDLE>(other.socketDescriptor())));
        other.abort();
    }

    void supervisorEscapesTheEngineJobAndTheJobOutlivesTheEngine() {
        Directories directories;
        const auto taskId = uniqueId();
        const auto lease = uniqueId();
        const auto result = directories.workspace + "/engine.json";
        QProcess engine;
        engine.start(fixturePath, {"engine", directories.job, taskId, lease, directories.workspace,
                                   result, executorPath});
        QVERIFY(engine.waitForFinished(40000));
        const auto report = QJsonDocument::fromJson(readFile(result)).object();
        QVERIFY2(!report.isEmpty(), engine.readAllStandardOutput().constData());
        // An ordinary child of the Engine cannot leave its job, before or after a job launch.
        QCOMPARE(report.value("breakaway_before").toInt(), int(ERROR_ACCESS_DENIED));
        QCOMPARE(report.value("breakaway_after").toInt(), int(ERROR_ACCESS_DENIED));
        const auto running = report.value("running").toObject();
        const auto root = identityFrom(running.value("root_identity").toObject());
        const auto supervisor = identityFrom(running.value("supervisor_identity").toObject());
        QVERIFY(root.pid > 0 && supervisor.pid > 0);
        QVERIFY(!exited(supervisor));
        QVERIFY(!exited(root));

        Job job;
        job.directories.job = directories.job;
        job.directories.workspace = directories.workspace;
        job.taskId = taskId;
        job.lease = lease;
        job.client =
            std::make_unique<NativeJobClient>(executorPath, directories.job, taskId, lease);
        job.client->setRecoveryIdentity(
            {{"directory", directories.job}, {"executor_lease_identity", lease}});
        QVERIFY2(job.client->reconnect(job.sink(), &job.error), qPrintable(job.error));
        QTest::qWait(2000);
        QVERIFY(job.done.isEmpty());
        QVERIFY(!exited(root));
        // The same process, not a second run.
        QCOMPARE(receiptIn(directories.job).value("root_identity").toObject().value("birth"),
                 running.value("root_identity").toObject().value("birth"));
        const auto grandchild = identityInFile(directories.workspace + "/grandchild.pid");
        QVERIFY(grandchild);
        job.client->stop("cancelled");
        QVERIFY(job.waitForDone());
        QCOMPARE(job.done.value("state").toString(), "cancelled");
        QVERIFY(exited(root));
        QVERIFY(exited(*grandchild));
        job.finish();
    }

    void losingTheSupervisorEndsTheTreeAndTheJobIsInterrupted() {
        Job job;
        QVERIFY2(job.run({"tree", job.directories.workspace}), qPrintable(job.error));
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(job.directories.workspace + "/root.pid"), 20000);
        QTRY_VERIFY(!job.running.isEmpty());
        const auto root = identityInFile(job.directories.workspace + "/root.pid");
        const auto grandchild = identityInFile(job.directories.workspace + "/grandchild.pid");
        const auto supervisor = identityFrom(job.running.value("supervisor_identity").toObject());
        QVERIFY(root && grandchild);
        QString error;
        QVERIFY2(signalIdentity(supervisor, 0, &error), qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(exited(*root) && exited(*grandchild), 10000);
        QVERIFY(job.waitForDone());
        QCOMPARE(job.done.value("state").toString(), "interrupted");
        QCOMPARE(job.done.value("cleanup_status").toString(), "verified");
        QCOMPARE(job.done.value("cleanup_verification").toString(), "job_object_empty");
    }

    // A machine that sleeps: real time passes but the lease clock does not, and the job stays.
    void leaseFollowsItsOwnClockNotRealTime() {
        Directories directories;
        const auto taskId = uniqueId();
        const auto lease = uniqueId();
        const auto clockFile = directories.workspace + "/clock";
        const auto setClock = [&clockFile](const char* milliseconds) {
            QFile file(clockFile);
            return file.open(QIODevice::WriteOnly) && file.write(milliseconds) > 0;
        };
        QVERIFY(setClock("0"));
        QProcess supervisor;
        supervisor.start(fixturePath, {"supervisor", directories.job, taskId, lease, clockFile});
        QVERIFY(supervisor.waitForStarted());
        QLocalSocket socket;
        const auto connected = [&] {
            if (socket.state() == QLocalSocket::UnconnectedState)
                socket.connectToServer(controlAddress(directories.job, lease));
            return socket.waitForConnected(200);
        };
        QTRY_VERIFY_WITH_TIMEOUT(connected(), 10000);
        const auto send = [&socket](const QJsonObject& message) {
            socket.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
            socket.flush();
        };
        send({{"op", "auth"}, {"lease_id", lease}});
        send({{"op", "start"},
              {"execution", QJsonObject{{"argv", QJsonArray{fixturePath, "hold",
                                                            directories.workspace + "/held.pid"}},
                                        {"cwd", directories.workspace},
                                        {"env_delta", QJsonObject{}}}},
              {"remaining_timeout_ms", 90000}});
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(directories.workspace + "/held.pid"), 10000);
        const auto held = identityInFile(directories.workspace + "/held.pid");
        QVERIFY(held);
        socket.abort(); // No more pings.
        QTest::qWait(int(NativeJobLeaseMs) + 2000);
        QVERIFY(!exited(*held));
        QVERIFY(receiptIn(directories.job).value("state").toString().isEmpty());

        QVERIFY(setClock("20000"));
        QTRY_COMPARE_WITH_TIMEOUT(receiptIn(directories.job).value("state").toString(),
                                  QString("interrupted"), 10000);
        QVERIFY(exited(*held));
        // Its last ping is a lease old by the same clock, so it leaves as well.
        QTRY_COMPARE_WITH_TIMEOUT(supervisor.state(), QProcess::NotRunning, 10000);
    }

    void breakawayThatCannotBeWithdrawnEndsTheNewProcess() {
        const auto marker = QTemporaryDir();
        HANDLE observed = nullptr;
        const auto cleanup = qScopeGuard([&observed] {
            if (observed == nullptr)
                return;
            ::TerminateProcess(observed, 1); // Test-owned, by its own handle.
            ::CloseHandle(observed);
        });
        int launches = 0;
        const auto launch = [&](quint32 flags) -> qintptr {
            ++launches;
            if (flags != CREATE_BREAKAWAY_FROM_JOB)
                return 0;
            // Without the flags: the test may run in a job that permits no breakaway.
            QString error;
            const HANDLE process = startDetachedProcess(
                fixturePath, {"hold", marker.filePath("held.pid")}, QDir::rootPath(), 0, &error);
            if (process != nullptr &&
                !::DuplicateHandle(::GetCurrentProcess(), process, ::GetCurrentProcess(), &observed,
                                   0, FALSE, DUPLICATE_SAME_ACCESS))
                observed = nullptr;
            return reinterpret_cast<qintptr>(process);
        };
        const auto grantOnly = [](bool permitted) { return permitted; };
        bool stuck = false;
        QString error;
        QVERIFY(!detail::launchWithBreakaway(grantOnly, stuck, launch, &error));
        QVERIFY(stuck);
        QVERIFY2(error.contains("withdraw"), qPrintable(error));
        QVERIFY(observed != nullptr);
        QCOMPARE(::WaitForSingleObject(observed, 10000), DWORD(WAIT_OBJECT_0));
        // Nothing more is launched while the permission stands.
        QVERIFY(!detail::launchWithBreakaway(grantOnly, stuck, launch, &error));
        QCOMPARE(launches, 1);
    }

    void aLaunchThatKeepsTheJobClosedLeavesTheProcessRunning() {
        const auto marker = QTemporaryDir();
        QVERIFY(QDir(marker.path()).mkdir("a b"));
        // A path with a space reaches the new process as one argument.
        const auto pidFile = marker.filePath("a b/held.pid");
        HANDLE observed = nullptr;
        const auto cleanup = qScopeGuard([&observed] {
            if (observed == nullptr)
                return;
            ::TerminateProcess(observed, 1);
            ::CloseHandle(observed);
        });
        bool stuck = false;
        QString error;
        QVERIFY2(detail::launchWithBreakaway(
                     [](bool) { return true; }, stuck,
                     [&](quint32) -> qintptr {
                         const HANDLE process = startDetachedProcess(fixturePath, {"hold", pidFile},
                                                                     QDir::rootPath(), 0, &error);
                         if (process != nullptr)
                             ::DuplicateHandle(::GetCurrentProcess(), process,
                                               ::GetCurrentProcess(), &observed, 0, FALSE,
                                               DUPLICATE_SAME_ACCESS);
                         return reinterpret_cast<qintptr>(process);
                     },
                     &error),
                 qPrintable(error));
        QVERIFY(!stuck);
        QVERIFY(observed != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(pidFile), 10000);
        QCOMPARE(::WaitForSingleObject(observed, 0), DWORD(WAIT_TIMEOUT));
    }

    void onlyAThreadOfTheExpectedProcessIsResumed() {
        const auto marker = QTemporaryDir();
        auto program = QDir::toNativeSeparators(fixturePath);
        auto command = QStringLiteral(R"("%1" hold "%2")")
                           .arg(program, QDir::toNativeSeparators(marker.filePath("held.pid")));
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        QVERIFY(::CreateProcessW(reinterpret_cast<LPCWSTR>(program.utf16()),
                                 reinterpret_cast<LPWSTR>(command.data()), nullptr, nullptr, FALSE,
                                 CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, nullptr, &startup,
                                 &process));
        const auto cleanup = qScopeGuard([&process] {
            ::TerminateProcess(process.hProcess, 1);
            ::CloseHandle(process.hThread);
            ::CloseHandle(process.hProcess);
        });
        // Named as another process's thread: left suspended.
        QVERIFY(!resumeThreadOf(process.dwThreadId, ::GetCurrentProcessId()));
        QCOMPARE(::SuspendThread(process.hThread), DWORD(1));
        QCOMPARE(::ResumeThread(process.hThread), DWORD(2));
        QVERIFY(resumeProcess(process.hProcess));
        QCOMPARE(::SuspendThread(process.hThread), DWORD(0));
        ::ResumeThread(process.hThread);
    }

    void leaseClockLeavesOutSleep() {
        const auto clock = startNativeJobLeaseClock();
        ULONGLONG before = 0;
        QVERIFY(::QueryUnbiasedInterruptTime(&before));
        QTest::qWait(300);
        ULONGLONG after = 0;
        QVERIFY(::QueryUnbiasedInterruptTime(&after));
        const auto expected = qint64((after - before) / 10000);
        QVERIFY(qAbs(clock() - expected) <= 100);
    }

    void runtimeAcceptsProcessJobs() {
        QTemporaryDir directory;
        const auto path = QFileInfo(directory.path()).canonicalFilePath();
        const auto connection = uniqueId();
        {
            auto database = QSqlDatabase::addDatabase("QSQLITE", connection);
            database.setDatabaseName(path + "/journal.sqlite");
            QVERIFY(database.open());
            BackgroundTaskLedger ledger{database};
            QString error;
            QVERIFY2(ledger.initialize(&error), qPrintable(error));
            QSqlQuery query(database);
            QVERIFY(query.exec("CREATE TABLE sessions(id TEXT PRIMARY KEY,generation INTEGER)"));
            QVERIFY(query.exec("INSERT INTO sessions VALUES('owner',1)"));
            ManagedTaskRuntime runtime(ledger, path + "/jobs", executorPath);
            runtime.setCallbacks({},
                                 [&runtime](const QJsonObject& task, const QJsonObject&) {
                                     runtime.permissionResolved(task.value("task_id").toString(),
                                                                true);
                                 },
                                 {}, {});
            QVERIFY2(runtime.initialize(&error), qPrintable(error));
            const auto start = [&runtime, &path](const QString& key, QJsonObject execution) {
                execution.insert("cwd", path);
                execution.insert("env_delta", QJsonObject{});
                QJsonObject reply;
                runtime.start({{"owner", 1, "turn"},
                               key,
                               "process",
                               "Fixture",
                               key.toUtf8(),
                               60000,
                               {{"cwd", path}}},
                              execution,
                              [&reply](QJsonObject result) { reply = std::move(result); });
                QElapsedTimer timer;
                timer.start();
                while (reply.isEmpty() && timer.elapsed() < 15000)
                    QTest::qWait(20);
                return reply;
            };
            const auto record = [&ledger](const QString& id) {
                return ledger.get(id, {"owner", 1, {}}).value("task").toObject();
            };

            const auto twoLines = start("lines", {{"shell_command", "echo one\necho two"}});
            QCOMPARE(twoLines.value("error_code").toString(), "invalid_execution");

            const auto missing = start("missing", {{"argv", QJsonArray{"no-such-program"}}});
            const auto missingId = missing.value("task").toObject().value("task_id").toString();
            QVERIFY(!missingId.isEmpty());
            QTRY_COMPARE_WITH_TIMEOUT(record(missingId).value("state").toString(), "failed", 30000);
            QCOMPARE(record(missingId).value("reason").toString(), "spawn_failed");
            QTRY_VERIFY_WITH_TIMEOUT(!runtime.isLive(missingId), 10000);

            const auto reply = start("run", {{"argv", QJsonArray{fixturePath, "exit", "0"}}});
            QVERIFY2(reply.value("ok").toBool(),
                     QJsonDocument(reply).toJson(QJsonDocument::Compact).constData());
            const auto id = reply.value("task").toObject().value("task_id").toString();
            QTRY_COMPARE_WITH_TIMEOUT(record(id).value("state").toString(), "completed", 30000);
            QCOMPARE(record(id).value("cleanup_status").toString(), "verified");
            QCOMPARE(record(id).value("containment_mode").toString(), "native_best_effort");
            QTRY_VERIFY_WITH_TIMEOUT(!runtime.isLive(id), 10000);
        }
        QSqlDatabase::removeDatabase(connection);
    }
};

QTEST_GUILESS_MAIN(NativeJobWindowsTest)
#include "NativeJobWindowsTest.moc"
