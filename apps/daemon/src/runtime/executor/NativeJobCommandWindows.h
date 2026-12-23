#pragma once

#include <QJsonArray>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>
#include <optional>

namespace faifocode::daemon::executor {
// What QProcess is given for a job on Windows.
struct NativeJobCommand final {
    QString program; // absolute
    QStringList arguments;
    QString nativeArguments; // appended verbatim, for cmd.exe's own parsing
};

// `argv`: the program is resolved against `cwd` (a path) or the job's PATH (a bare name), never
// the executor's own directory; script wrappers follow the provider launch policy, which
// refuses arguments cmd.exe would reinterpret. `shell`: one line for cmd.exe, which the executor
// starts through runUtf8Shell(). nullopt when neither can be launched as asked.
[[nodiscard]] std::optional<NativeJobCommand>
windowsJobCommand(const QJsonArray& argv, const QString& shell, const QString& cwd,
                  const QProcessEnvironment& environment);

// The executor's first argument when it is the shell's launcher.
inline constexpr wchar_t utf8ShellMode[] = L"--cmd-utf8";

// Sets this process's console to UTF-8, then runs cmd.exe with the rest of this command line,
// verbatim, and returns its exit code. cmd.exe keeps the code page it started with for its own
// output, so chcp on the same line would come too late.
[[nodiscard]] int runUtf8Shell();
} // namespace faifocode::daemon::executor
