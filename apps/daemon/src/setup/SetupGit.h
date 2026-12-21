#pragma once

#include <QByteArray>
#include <QJsonObject>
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

[[nodiscard]] std::optional<QByteArray> runSetupGit(const QString& directory,
                                                    const QStringList& arguments,
                                                    qsizetype maximumBytes = 256 * 1024);

// nullopt when `path` is not the root of a Git worktree.
[[nodiscard]] std::optional<WorktreeFacts> readWorktree(const QString& path);
// The refs a configuration can be read from, best first; only those that resolve to a commit.
[[nodiscard]] QList<BaseRef> baseRefs(const WorktreeFacts& worktree);
// One branch by its full name, when it exists.
[[nodiscard]] std::optional<BaseRef> resolveBaseRef(const WorktreeFacts& worktree,
                                                    const QString& ref, const QString& reason);
[[nodiscard]] ConfigFile readConfigFile(const WorktreeFacts& worktree, const BaseRef& base);
// Those of `paths` (relative to the root) that Git ignores; nullopt when Git could not tell.
[[nodiscard]] std::optional<QStringList> ignoredPaths(const WorktreeFacts& worktree,
                                                      const QStringList& paths);
// Whether the worktree has a file at or below `path` that Git does not ignore, which is what a
// snapshot takes; nullopt when Git could not tell.
[[nodiscard]] std::optional<bool> hasOwnFiles(const WorktreeFacts& worktree, const QString& path);

// Every file of the worktree that Git does not ignore, as it is now, as one digest: the index, and
// the content (or where a link leads) of each file that differs from it or that Git does not
// track. What a command runs without naming it, such as a module it imports, is in it. `error`
// says why it could not be read; the digest is empty then.
struct WorktreeContent final {
    QString digest;
    // The same without what is at or below an output, and with the commit that is checked out.
    QString inputs;
    QString error;
};
[[nodiscard]] WorktreeContent worktreeContent(const WorktreeFacts& worktree,
                                              const QStringList& outputs);

} // namespace faifocode::daemon::setup
