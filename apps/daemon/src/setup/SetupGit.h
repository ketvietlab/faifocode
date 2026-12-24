#pragma once

#include "core/GitInspection.h"

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

// What a setup reads from Git: the worktree's identity, the ref its configuration comes from and
// the file at that ref. Every call is a bounded, read-only git that takes no lock, contacts no
// remote and runs no hook. Blocking; safe off the event loop.
namespace faifocode::daemon::setup {

struct WorktreeFacts final {
    QString root;       // canonical
    QString repository; // the canonical common git directory
    QString gitDirectory;
    // Changes when the worktree at this path is removed and made again.
    QString identity;
    QString branch; // short; empty when detached
};

// The base ref of a worktree, by full name, and why it is a candidate: recorded, remote_default
// or main_checkout.
struct BaseRef final {
    QString ref;
    QString label;
    QString reason;
    QString commit;
};

struct ConfigFile final {
    enum class State { Found, Missing, Refused };
    State state{State::Missing};
    QString blob;
    QByteArray bytes;
    QString error;
};

[[nodiscard]] std::optional<QByteArray>
runSetupGit(const QString& directory, const QStringList& arguments,
            qsizetype maximumBytes = 256 * 1024,
            git_inspection::Filters filters = git_inspection::Filters::Blocked);

// nullopt when `path` is not the root of a Git worktree.
[[nodiscard]] std::optional<WorktreeFacts> readWorktree(const QString& path);
// The refs a configuration can be read from, best first; only those that resolve to a commit.
[[nodiscard]] QList<BaseRef> baseRefs(const WorktreeFacts& worktree);
// One branch by its full name, when it exists.
[[nodiscard]] std::optional<BaseRef> resolveBaseRef(const WorktreeFacts& worktree,
                                                    const QString& ref, const QString& reason);
[[nodiscard]] ConfigFile readConfigFile(const WorktreeFacts& worktree, const BaseRef& base);
// Whether `path` is there and really below the worktree's root, outside its Git files, wherever
// its links lead.
[[nodiscard]] bool holds(const WorktreeFacts& worktree, const QString& path);
// Whether the worktree is still what `commit` holds: that commit, and no file changed or added
// that Git does not ignore. False as well when Git could not tell.
[[nodiscard]] bool untouchedSince(const QString& worktree, const QString& commit);
// What tells a worktree from one made again at the same path, from its own git directory.
[[nodiscard]] QString worktreeIdentity(const QString& gitDirectory);

} // namespace faifocode::daemon::setup
