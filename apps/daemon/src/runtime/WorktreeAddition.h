#pragma once

#include <QDeadlineTimer>
#include <QMutex>
#include <QRecursiveMutex>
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

// Held while the daemon writes to the repository `checkout` belongs to: a fetch, a branch, a
// worktree added or removed, or a fast-forward. Its Git runs on several threads (ADR 0114), and
// two such commands never run in one repository at a time. Other repositories do not wait, reads do
// not take it, and one thread may take it again. Taken before a WorktreeAddition, never after.
class RepositoryWrite final {
  public:
    // Waits for the repository.
    explicit RepositoryWrite(const QString& checkout);
    // Gives up after `waitMs`: held() then says no. A negative wait has no limit.
    RepositoryWrite(const QString& checkout, int waitMs);
    ~RepositoryWrite();
    RepositoryWrite(const RepositoryWrite&) = delete;
    RepositoryWrite& operator=(const RepositoryWrite&) = delete;

    [[nodiscard]] bool held() const { return held_; }

  private:
    std::shared_ptr<QRecursiveMutex> repository_;
    bool held_{false};
};

} // namespace faifocode::daemon
