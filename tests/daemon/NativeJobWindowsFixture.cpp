// The programs the Windows job tests run: workloads, a stand-in FaifoEngine that dies abruptly,
// and a supervisor whose lease clock the test controls.
#include "platform/ProcessTree.h"
#include "runtime/executor/NativeJobClient.h"
#include "runtime/executor/NativeJobSupervisor.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QThread>
#include <cstdio>
#include <qt_windows.h>

namespace {
void print(const QString& line) {
    const auto bytes = line.toUtf8() + '\n';
    std::fwrite(bytes.constData(), 1, size_t(bytes.size()), stdout);
    std::fflush(stdout);
}

bool writeFile(const QString& path, const QByteArray& bytes) {
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

QByteArray readFile(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// Starts this program again with `flags`; returns the CreateProcess error, 0 for success.
DWORD spawn(const QStringList& arguments, DWORD flags, bool waitForExit) {
    QString command = '"' + QCoreApplication::applicationFilePath() + '"';
    for (const auto& argument : arguments)
        command += " \"" + argument + '"';
    auto text = command.toStdWString();
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!::CreateProcessW(nullptr, text.data(), nullptr, nullptr, FALSE, flags, nullptr, nullptr,
                          &startup, &process))
        return ::GetLastError();
    if (waitForExit)
        ::WaitForSingleObject(process.hProcess, 10000);
    ::CloseHandle(process.hThread);
    ::CloseHandle(process.hProcess);
    return 0;
}

bool waitForFile(const QString& path) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 10000) {
        if (QFile::exists(path))
            return true;
        QThread::msleep(20);
    }
    return false;
}

// Names every handle of this process that reaches into the job's own state.
QStringList leakedHandles(const QString& jobDirectory) {
    QStringList leaked;
    const auto directory = QString(jobDirectory).replace('/', '\\');
    for (quintptr value = 4; value < 0x4000; value += 4) {
        const auto handle = reinterpret_cast<HANDLE>(value);
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting{};
        if (::QueryInformationJobObject(handle, JobObjectBasicAccountingInformation, &accounting,
                                        sizeof(accounting), nullptr)) {
            leaked.append("job object");
            continue;
        }
        wchar_t path[1024]{};
        const auto type = ::GetFileType(handle);
        if (type == FILE_TYPE_DISK &&
            ::GetFinalPathNameByHandleW(handle, path, 1023, FILE_NAME_NORMALIZED) > 0) {
            const auto name = QString::fromWCharArray(path);
            if (name.contains(directory, Qt::CaseInsensitive))
                leaked.append(name);
        } else if (type == FILE_TYPE_PIPE) {
            alignas(FILE_NAME_INFO) char buffer[2048]{};
            if (::GetFileInformationByHandleEx(handle, FileNameInfo, buffer, sizeof(buffer) - 2)) {
                const auto* info = reinterpret_cast<const FILE_NAME_INFO*>(buffer);
                const auto name = QString::fromWCharArray(
                    info->FileName, int(info->FileNameLength / sizeof(wchar_t)));
                if (name.contains("faifocode-job-"))
                    leaked.append(name);
            }
        }
    }
    return leaked;
}

// Starts a job the way FaifoEngine does, reports once its tree is running, then dies without
// any cleanup.
int engine(const QStringList& arguments) {
    const auto directory = arguments.at(0);
    const auto workspace = arguments.at(3);
    const auto result = arguments.at(4);
    QString error;
    if (!faifocode::daemon::confineDaemonProcessTree(&error)) {
        print(error);
        return 2;
    }
    const auto deniedBefore = spawn({"exit", "0"}, CREATE_BREAKAWAY_FROM_JOB, true);
    faifocode::daemon::executor::NativeJobClient client(arguments.at(5), directory, arguments.at(1),
                                                        arguments.at(2));
    QJsonObject running;
    if (!client.start(
            {{"argv", QJsonArray{QCoreApplication::applicationFilePath(), "tree", workspace}},
             {"cwd", workspace},
             {"env_delta", QJsonObject{}}},
            60000, [](const QJsonObject&) { return true; },
            [&running](const QJsonObject& event) {
                if (event.value("event") == "running")
                    running = event;
            },
            &error)) {
        print(error);
        return 3;
    }
    QElapsedTimer timer;
    timer.start();
    while ((running.isEmpty() || !QFile::exists(workspace + "/root.pid")) &&
           timer.elapsed() < 20000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        QThread::msleep(10);
    }
    const auto deniedAfter = spawn({"exit", "0"}, CREATE_BREAKAWAY_FROM_JOB, true);
    writeFile(result, QJsonDocument(QJsonObject{{"running", running},
                                                {"breakaway_before", qint64(deniedBefore)},
                                                {"breakaway_after", qint64(deniedAfter)}})
                          .toJson(QJsonDocument::Compact));
    ::TerminateProcess(::GetCurrentProcess(), 0);
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    auto arguments = application.arguments().mid(1);
    if (arguments.isEmpty())
        return 64;
    const auto mode = arguments.takeFirst();
    if (mode == "echo") {
        for (const auto& argument : std::as_const(arguments))
            print('[' + argument + ']');
        return 0;
    }
    if (mode == "exit")
        return arguments.value(0).toInt();
    if (mode == "touch")
        return writeFile(arguments.value(0), "ran") ? 0 : 1;
    if (mode == "hold") {
        writeFile(arguments.value(0), QByteArray::number(::GetCurrentProcessId()));
        ::Sleep(120000);
        return 0;
    }
    if (mode == "tree" || mode == "orphan") {
        const auto workspace = arguments.value(0);
        const auto denied = spawn({"exit", "0"}, CREATE_BREAKAWAY_FROM_JOB, true);
        print("breakaway=" + QString::number(denied));
        if (spawn({"hold", workspace + "/grandchild.pid"},
                  DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP, false) != 0 ||
            !waitForFile(workspace + "/grandchild.pid"))
            return 1;
        print("started");
        writeFile(workspace + "/root.pid", QByteArray::number(::GetCurrentProcessId()));
        if (mode == "tree")
            ::Sleep(120000);
        return 0;
    }
    if (mode == "handles") {
        const auto leaked = leakedHandles(arguments.value(0));
        print(leaked.isEmpty() ? QString("clean") : "leaked: " + leaked.join(", "));
        return 0;
    }
    if (mode == "inherited") {
        // Signals the test's event only if the handle value really is that event here.
        const auto handle = reinterpret_cast<HANDLE>(quintptr(arguments.value(0).toULongLong()));
        print(::SetEvent(handle) ? "set" : "no handle");
        return 0;
    }
    if (mode == "engine")
        return arguments.size() == 6 ? engine(arguments) : 64;
    if (mode == "supervisor") {
        if (arguments.size() != 4)
            return 64;
        faifocode::daemon::executor::NativeJobSupervisor supervisor(
            arguments.at(0), arguments.at(1), arguments.at(2));
        const auto clockFile = arguments.at(3);
        qint64 last = 0;
        supervisor.setLeaseClock([clockFile, last]() mutable {
            bool ok = false;
            const auto value = readFile(clockFile).toLongLong(&ok);
            if (ok)
                last = value;
            return last;
        });
        QString error;
        if (!supervisor.initialize(&error)) {
            print(error);
            return 125;
        }
        return application.exec();
    }
    return 64;
}
