#pragma once

#include <QString>
#include <QStringList>

namespace faifocode::daemon {

// What `git status` in a checkout depends on: its Git directory and every folder Git does not
// ignore. Ignored folders (build trees, node_modules) are left out, as are nested repositories
// and the targets of symbolic links.
struct WorktreeDirectories final {
    bool ok{false};
    // More folders than the limit; `directories` is then empty.
    bool tooMany{false};
    QString gitDirectory;
    QStringList directories;
};

// Runs Git and walks the checkout, so call it off the daemon's main thread. It only reads.
[[nodiscard]] WorktreeDirectories worktreeDirectories(const QString& root, int limit);

} // namespace faifocode::daemon
