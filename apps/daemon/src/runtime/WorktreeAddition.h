#pragma once

#include <QMutex>
#include <QMutexLocker>
#include <QString>

#include <memory>

namespace faifocode::daemon {

// Held while the daemon runs `git worktree add` in the repository `checkout` belongs to, so two
// of its threads never add to one repository at a time. Git registers a new worktree file by
// file, and every add reads the worktrees registered so far: one that meets another's
// half-written entry fails with "failed to read .git/worktrees/<name>/commondir". Other
// repositories do not wait. A git the daemon did not start is not held back.
class WorktreeAddition final {
  public:
    explicit WorktreeAddition(const QString& checkout);

  private:
    std::shared_ptr<QMutex> repository_;
    QMutexLocker<QMutex> held_;
};

} // namespace faifocode::daemon
