#pragma once

#include <QString>
#include <QStringList>

namespace faifocode::git {

// How a process uses a folder: standing in it, or in any way that shows: standing in it, running
// from it, an open file in it, or its path among the arguments.
enum class FolderUse { WorkingDirectory, Any };

struct FolderProcesses {
    QStringList named; // "name (PID n)", never the arguments.
    bool checked = true;
};

// The account's processes that use `path` (a canonical path). Always none on Windows, which
// prevents removing a folder a process holds. Run off the UI or daemon event loop.
[[nodiscard]] FolderProcesses processesUsing(const QString& path, FolderUse use);

// Up to three of them and how many more.
[[nodiscard]] QString namedProcesses(const FolderProcesses& processes);

} // namespace faifocode::git
