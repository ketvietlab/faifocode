#pragma once

#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

#include <optional>

namespace faifocode::tool_locations {

// Directories where developer tools usually live although a GUI app started from the
// Finder or the Start menu does not have them on PATH.
[[nodiscard]] QStringList commonToolDirectories();

// Global bin directories of Node version managers (nvm, fnm, Volta) and of npm's own prefix
// under `home`, as a login shell would put them on PATH, which a GUI app started from the
// Finder or a desktop launcher does not have. The default version of each manager comes
// first, then every other installed version, newest first, so a CLI installed under a
// version that is not the default is still found. Only directories that exist; empty on
// Windows, where npm's global directory is in commonToolDirectories().
[[nodiscard]] QStringList nodeToolDirectories(const QString& home,
                                              const QProcessEnvironment& environment);

// The directories where Windows installers and package managers put the CLIs FaifoCode
// drives, from the variables of `environment`: Git and Node.js, npm's global directory, the
// Claude Code, Cursor and Antigravity installers' folders, and WinGet's (GitHub Copilot).
// Directories that do not exist yet are listed too, so a CLI installed while a terminal or
// FaifoEngine runs is found. A variable that is empty or not an absolute path adds nothing.
// Judged the same on every host, so it is testable anywhere.
[[nodiscard]] QStringList windowsToolDirectories(const QProcessEnvironment& environment);

// `path` (a Windows PATH value) with windowsToolDirectories() appended where missing,
// compared without case or a trailing backslash. `path` itself is kept as it is.
[[nodiscard]] QString windowsPathWithToolDirectories(const QString& path,
                                                     const QProcessEnvironment& environment);

// `path` (a PATH value) with the default Node version managers' bin directories, then
// ~/.local/bin and commonToolDirectories(), then the other Node versions' bin directories,
// appended where missing. Directories already on `path` keep their place. On Windows it is
// windowsPathWithToolDirectories() and `home` is not read.
[[nodiscard]] QString pathWithToolDirectories(const QString& path, const QString& home,
                                              const QProcessEnvironment& environment);

// Applies pathWithToolDirectories() to this process's PATH, so lookups find the CLIs a
// terminal would, and the CLIs it starts find `node` for their `#!/usr/bin/env node` line.
// Call once at startup, before any thread starts. Only this process and its children see the
// change; the user's and the machine's PATH are never written.
void addToolDirectoriesToPath();

// `name` on PATH, else in commonToolDirectories(); empty when it is not installed.
[[nodiscard]] QString findTool(const QString& name);

// The Codex CLI: `codex` on PATH, else where npm or an installer put it, which a process
// started before the install does not have on PATH. Empty when it is not installed.
[[nodiscard]] QString findCodexExecutable();

// True for a `.cmd`, `.bat` or `.ps1` path: a script cmd.exe or PowerShell would interpret,
// never a program to start directly.
[[nodiscard]] bool isScriptWrapper(const QString& path);

struct Command final {
    QString program;
    QStringList leadingArguments;
};

// How to start an npm-installed CLI found at `executable`, whose package is `package` and
// whose bin entry is `binName` (for example "@openai/codex" and "codex").
//
// A plain executable starts as itself. An npm `.cmd` or `.bat` shim (how Windows installs
// global packages) always runs through cmd.exe, which reinterprets quotes and `& | % ^` in
// the arguments (BatBadBut), so it is never started: the shim is replaced by
// `node <package bin script>`, read from the package's package.json next to the shim.
// nullopt when that cannot be resolved (no package.json, no bin entry, a script outside the
// package, or no node.exe: a `node.cmd` or `node.bat` found through PATHEXT is not accepted);
// callers report an error and do not fall back to the shim.
[[nodiscard]] std::optional<Command> npmCliCommand(const QString& executable,
                                                   const QString& package, const QString& binName);

} // namespace faifocode::tool_locations
