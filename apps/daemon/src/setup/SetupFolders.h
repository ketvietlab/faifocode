#pragma once

#include "setup/SetupCommand.h"
#include "setup/SetupGit.h"

#include <QList>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

// Where a command's relative paths start and lead, as the system resolves them.
namespace faifocode::daemon::setup {

// One name the system reads on the way of a path. No link stands before it: it is where it says.
struct PathPlace final {
    QString path; // below the root
    bool link{false};
};

class WorktreePaths final {
  public:
    explicit WorktreePaths(const WorktreeFacts& worktree) : worktree_(worktree) {}

    // Below the root and not in a Git directory. `path` is absolute.
    [[nodiscard]] bool holds(const QString& path) const;
    // `text` used in `folder`, by its name alone; empty when that is not below the root.
    [[nodiscard]] QString named(const QString& folder, const QString& text) const;
    // Where the system finds it: links are followed one by one, so `..` after a linked folder is
    // the parent of the folder it links to. What does not exist keeps its name. An absolute path;
    // nullopt behind a link that leads nowhere.
    [[nodiscard]] std::optional<QString> real(const QString& folder, const QString& text) const;
    [[nodiscard]] QString relative(const QString& path) const;
    // Every place below the root on the way of `path`, which is below the root too, in the order
    // the system reads them; the last is where it leads. A link that `follows` refuses counts as
    // not there, so what comes after it keeps its name.
    [[nodiscard]] QList<PathPlace>
    places(const QString& path, const std::function<bool(const QString&)>& follows = {}) const;
    // Where `path` leads, as the driver's `holds` says it: absolute, empty when nothing is there.
    [[nodiscard]] QString settled(const QString& path) const;

  private:
    WorktreeFacts worktree_;
};

struct CommandFolders final {
    // For each word, the folders it can be used in; empty for a mark.
    QList<QStringList> of;
    // Every folder of the command. A path is looked up in all of them.
    QStringList all;
    QString outside; // a folder that leads out of the worktree, as the command writes it
    bool tooMany{false};
};
// Follows a step's command through its folders. A shell of its own, such as ( … ), leaves the
// folder as it was; a loop or a condition may change to its folders in any order.
[[nodiscard]] CommandFolders foldersOf(const WorktreePaths& paths, const QString& start,
                                       const QList<CommandWord>& words);

} // namespace faifocode::daemon::setup
