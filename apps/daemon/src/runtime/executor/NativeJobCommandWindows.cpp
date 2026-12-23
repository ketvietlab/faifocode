#include "runtime/executor/NativeJobCommandWindows.h"

#include "providers/WindowsScriptLaunch.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <qt_windows.h>
#include <string>

namespace faifocode::daemon::executor {
namespace {
bool launchable(const QString& path) {
    static const QStringList suffixes{"exe", "com", "cmd", "bat", "ps1"};
    const QFileInfo file(path);
    return file.isFile() && suffixes.contains(file.suffix(), Qt::CaseInsensitive);
}

QString resolve(const QString& name, const QString& cwd, const QProcessEnvironment& environment) {
    if (name.contains('/') || name.contains('\\') || name.contains(':')) {
        const auto path = QFileInfo(QDir(cwd), name).absoluteFilePath();
        return launchable(path) ? path : QStandardPaths::findExecutable(path);
    }
    QStringList directories;
    const auto entries = environment.value("PATH").split(';', Qt::SkipEmptyParts);
    for (auto entry : entries) {
        entry.remove('"');
        // A relative entry would search the workspace, or the executor's working directory.
        if (QDir::isAbsolutePath(entry))
            directories.append(entry);
    }
    // An empty list would make Qt search the executor's own PATH instead.
    if (directories.isEmpty())
        return {};
    if (!QFileInfo(name).suffix().isEmpty())
        for (const auto& directory : std::as_const(directories))
            if (const auto path = QDir(directory).filePath(name); launchable(path))
                return path;
    return QStandardPaths::findExecutable(name, directories);
}
} // namespace

std::optional<NativeJobCommand> windowsJobCommand(const QJsonArray& argv, const QString& shell,
                                                  const QString& cwd,
                                                  const QProcessEnvironment& environment) {
    if (argv.isEmpty()) {
        // cmd.exe runs one line: it would silently drop the rest.
        if (shell.isEmpty() || shell.contains('\n') || shell.contains('\r') ||
            shell.contains(QChar::Null))
            return {};
        // /s strips the outer quotes only; /d skips AutoRun.
        return NativeJobCommand{QCoreApplication::applicationFilePath(),
                                {},
                                QStringLiteral(R"(%1 /d /s /c "%2")")
                                    .arg(QString::fromWCharArray(utf8ShellMode), shell)};
    }
    QStringList arguments;
    for (const auto& value : argv) {
        if (!value.isString() || value.toString().contains(QChar::Null))
            return {};
        arguments.append(value.toString());
    }
    const auto name = arguments.takeFirst();
    const auto program = name.isEmpty() ? QString() : resolve(name, cwd, environment);
    if (program.isEmpty())
        return {};
    const auto systemRoot = QDir::fromNativeSeparators(qEnvironmentVariable("SystemRoot"));
    const auto launch =
        scriptLaunch(QDir::toNativeSeparators(program), arguments, true, systemRoot);
    if (!launch.error.isEmpty())
        return {};
    return NativeJobCommand{launch.program, launch.arguments, launch.nativeArguments};
}

int runUtf8Shell() {
    constexpr int cannotLaunch = 125;
    const std::wstring own = ::GetCommandLineW();
    const auto marker = std::wstring(L" ") + utf8ShellMode + L" ";
    const auto at = own.find(marker);
    wchar_t system[MAX_PATH]{};
    const auto length = ::GetSystemDirectoryW(system, MAX_PATH);
    if (at == std::wstring::npos || length == 0 || length >= MAX_PATH)
        return cannotLaunch;
    const auto program = std::wstring(system) + L"\\cmd.exe";
    auto command = L'"' + program + L"\" " + own.substr(at + marker.size());
    // A console of this job alone: the supervisor has none.
    if (!::SetConsoleOutputCP(CP_UTF8) || !::SetConsoleCP(CP_UTF8))
        return cannotLaunch;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = ::GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = ::GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = ::GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION process{};
    // The only inheritable handles here are the three the supervisor listed for this process.
    if (!::CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, TRUE, 0, nullptr,
                          nullptr, &startup, &process))
        return cannotLaunch;
    ::CloseHandle(process.hThread);
    DWORD code = cannotLaunch;
    if (::WaitForSingleObject(process.hProcess, INFINITE) != WAIT_OBJECT_0 ||
        !::GetExitCodeProcess(process.hProcess, &code))
        code = cannotLaunch;
    ::CloseHandle(process.hProcess);
    return int(code);
}
} // namespace faifocode::daemon::executor
