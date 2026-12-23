#pragma once

#include <QString>
#include <QStringList>

namespace faifocode {

// ADR 0144: where a link in a machine's transcript leads, decided from its text alone. Nothing
// here looks at a disk: the path names a file on the machine, and this computer may have another
// file with the same path.
struct MachineTranscriptLink {
    enum class Kind { File, Url, Refused };
    Kind kind{Kind::Refused};
    QString path;     // File: absolute and clean, inside `worktree`.
    int line{0};      // File: from 1, or 0 when the link names no line.
    QString worktree; // File: the innermost of the worktrees that holds the path.
    QString reason;   // Refused: what to tell the user.
};

// `executionRoot` is where the agent runs, which relative links start from. `worktrees` are the
// checkouts the machine listed.
[[nodiscard]] MachineTranscriptLink resolveMachineTranscriptLink(const QString& link,
                                                                 const QString& executionRoot,
                                                                 const QStringList& worktrees,
                                                                 const QString& machineName);

// The innermost of `worktrees` that holds `path`, compared as text.
[[nodiscard]] QString machineWorktreeOf(const QString& path, const QStringList& worktrees);

} // namespace faifocode
