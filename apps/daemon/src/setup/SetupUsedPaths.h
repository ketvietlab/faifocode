#pragma once

#include "setup/SetupFolders.h"
#include "setup/SetupPlan.h"

#include <QList>
#include <QString>
#include <QStringList>

// Every path a plan's commands name: the links on its way, whether Git ignores it, and what a
// Runner that gets only the snapshot has in its place.
namespace faifocode::daemon::setup {

[[nodiscard]] bool isInside(const QString& folder, const QString& path);
[[nodiscard]] QString joinedPath(const QString& directory, const QString& path);
[[nodiscard]] bool hasControlCharacter(const QString& path);

// Fills the plan's links, unsent, unsentOutputs and crossed.
class UsedPaths final {
  public:
    UsedPaths(SetupPlan& plan, const WorktreePaths& paths) : plan_(plan), paths_(paths) {}

    // A path named in any way by a step; -1 is the setup's own list. What its links lead to
    // counts, whether or not its content does.
    void use(const QString& path, int step);
    // Not here, but a Runner may have one from an earlier run.
    void miss(const QString& path);

    // Asks Git about the plan's files and links; false when it could not tell. What follows needs
    // the answer.
    [[nodiscard]] bool readIgnored();
    // Ignored by Git or below an output: the setup may make it.
    [[nodiscard]] bool isProduct(const QString& path) const;
    // Whether the snapshot has every link on the way of `path` and what they lead to.
    [[nodiscard]] bool isSent(const QString& path) const;
    // What a Runner has at `path` is of an earlier run. Its place there.
    QString leaveOut(const QString& path);
    // Everything else once the files are read; false when Git could not tell.
    [[nodiscard]] bool finish();

  private:
    [[nodiscard]] QString asGitNames(const QString& path) const;
    [[nodiscard]] QList<PathPlace> placesThere(const QString& path) const;
    [[nodiscard]] bool readOutputs();
    [[nodiscard]] bool readLinks();

    SetupPlan& plan_;
    const WorktreePaths& paths_;
    QStringList used_;
    QStringList missing_;
    QStringList ignored_;
};

} // namespace faifocode::daemon::setup
