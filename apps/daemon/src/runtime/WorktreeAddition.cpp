#include "runtime/WorktreeAddition.h"

#include "cloud/WorktreeRepositories.h"

#include <QHash>
#include <QMutexLocker>

namespace faifocode::daemon {
namespace {

// One mutex per Git common directory. A directory that is no checkout (a bare repository)
// shares the one of the empty name.
std::shared_ptr<QMutex> repositoryMutex(const QString& checkout) {
    static QMutex guard;
    static QHash<QString, std::shared_ptr<QMutex>> repositories;
    const QString common = worktreeCommonDirectory(checkout);
    const QMutexLocker lock(&guard);
    auto& mutex = repositories[common];
    if (!mutex)
        mutex = std::make_shared<QMutex>();
    return mutex;
}

} // namespace

WorktreeAddition::WorktreeAddition(const QString& checkout, const QDeadlineTimer giveUp)
    : repository_(repositoryMutex(checkout)), held_(*repository_, std::defer_lock) {
    // -1, for a deadline that is forever, waits without a limit.
    if (repository_->tryLock(int(giveUp.remainingTime())))
        held_ = std::unique_lock(*repository_, std::adopt_lock);
}

} // namespace faifocode::daemon
