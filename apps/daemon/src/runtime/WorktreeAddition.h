#pragma once

#include <QDeadlineTimer>
#include <QMutex>
#include <QString>

#include <memory>
#include <mutex>

namespace faifocode::daemon {

// Held while the daemon runs `git worktree add` in the repository `checkout` belongs to, so two
// of its threads never add to one repository at a time. Git registers a new worktree file by
// file, and every add reads the worktrees registered so far: one that meets another's
// half-written entry fails with "failed to read .git/worktrees/<name>/commondir". Other
// repositories do not wait. A git the daemon did not start is not held back.
class WorktreeAddition final {
  public:
    // Waits for the repository until `giveUp`. Check held() after that.
    explicit WorktreeAddition(const QString& checkout,
                              QDeadlineTimer giveUp = QDeadlineTimer(QDeadlineTimer::Forever));

    [[nodiscard]] bool held() const { return held_.owns_lock(); }

  private:
    std::shared_ptr<QMutex> repository_;
    std::unique_lock<QMutex> held_;
};

} // namespace faifocode::daemon
