#include "runtime/WorktreeAddition.h"

#include "cloud/WorktreeRepositories.h"

#include <QHash>
#include <QMutexLocker>

namespace faifocode::daemon {
namespace {

// One mutex per Git common directory. A directory that is no checkout (a bare repository)
// shares the one of the empty name.
template <typename Mutex> std::shared_ptr<Mutex> repositoryMutex(const QString& checkout) {
    static QMutex guard;
    static QHash<QString, std::shared_ptr<Mutex>> repositories;
    const QString common = worktreeCommonDirectory(checkout);
    const QMutexLocker lock(&guard);
    auto& mutex = repositories[common];
    if (!mutex)
        mutex = std::make_shared<Mutex>();
    return mutex;
}

} // namespace

WorktreeAddition::WorktreeAddition(const QString& checkout, const QDeadlineTimer giveUp)
    : repository_(repositoryMutex<QMutex>(checkout)), held_(*repository_, std::defer_lock) {
    // -1, for a deadline that is forever, waits without a limit.
    if (repository_->tryLock(int(giveUp.remainingTime())))
        held_ = std::unique_lock(*repository_, std::adopt_lock);
}

RepositoryWrite::RepositoryWrite(const QString& checkout)
    : repository_(repositoryMutex<QRecursiveMutex>(checkout)) {
    repository_->lock();
    held_ = true;
}

RepositoryWrite::RepositoryWrite(const QString& checkout, const int waitMs)
    : repository_(repositoryMutex<QRecursiveMutex>(checkout)), held_(repository_->tryLock(waitMs)) {
}

RepositoryWrite::~RepositoryWrite() {
    if (held_)
        repository_->unlock();
}

} // namespace faifocode::daemon
