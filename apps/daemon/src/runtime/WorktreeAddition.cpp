#include "runtime/WorktreeAddition.h"

#include "cloud/WorktreeRepositories.h"

#include <QHash>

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

WorktreeAddition::WorktreeAddition(const QString& checkout)
    : repository_(repositoryMutex(checkout)), held_(repository_.get()) {}

} // namespace faifocode::daemon
