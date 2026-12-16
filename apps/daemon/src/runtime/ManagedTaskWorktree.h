#pragma once

#include <QJsonObject>
#include <QString>

// ADR 0143 §3: the checkout an agent job with isolation "worktree" works in. Free functions
// that run git, so a thread other than the session runtime's can call them.
namespace faifocode::daemon::agent_worktree {

// "Review the parser!" -> "review-the-parser"; at most 40 characters, "job" when nothing is left.
[[nodiscard]] QString slug(const QString& title);

struct Created final {
    // {path, branch, base_commit, repository}; empty with `error` set.
    QJsonObject worktree;
    QString error;
};
// Branch agent/<slug>-<short task id> at the HEAD of `checkout`, in a linked worktree beside
// the repository. Uncommitted changes in `checkout` are not carried.
[[nodiscard]] Created create(const QString& checkout, const QString& title, const QString& taskId);

struct Settled final {
    bool removed{false};
    // {path, branch, head_commit} of a checkout that holds work; empty when it was removed.
    QJsonObject kept;
};
// At the end of a job: a checkout that is clean and still at its base is removed with its
// branch (never forced); any other is kept and described.
[[nodiscard]] Settled settle(const QJsonObject& worktree);

} // namespace faifocode::daemon::agent_worktree
