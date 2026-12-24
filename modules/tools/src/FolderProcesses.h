#pragma once

#include <QList>
#include <QString>
#include <QStringList>

namespace faifocode::git {

// The working directories of the processes that could be using a folder, read once for any number
// of folders. On Windows it is empty: Windows itself refuses to remove a folder a process works in.
struct ProcessFolders final {
    struct Process {
        QString folder; // A canonical path.
        QString named;  // "name (PID n)", never the arguments.
    };
    bool readable{false};
    QList<Process> processes;
};
[[nodiscard]] ProcessFolders processFolders();

struct FolderProcesses {
    QStringList named; // "name (PID n)", never the arguments.
    bool checked = true;
};

// Those of `processes` that stand in `path` (a canonical path).
[[nodiscard]] FolderProcesses processesIn(const QString& path, const ProcessFolders& processes);

// The account's processes that use `path` (a canonical path) in any way that shows: standing in it,
// running from it, an open file in it, or its path among the arguments. Always none on Windows. Run
// off the UI or daemon event loop.
[[nodiscard]] FolderProcesses processesUsing(const QString& path);

// Up to three of them and how many more.
[[nodiscard]] QString namedProcesses(const FolderProcesses& processes);

} // namespace faifocode::git
