#include "runtime/TeamRepositoryOrigins.h"

#include "runtime/TeamGit.h"

#include <QMutexLocker>

#include <utility>

namespace faifocode::daemon {

TeamRepositoryOrigins::TeamRepositoryOrigins(Read read, const qint64 keepMs)
    : read_(read ? std::move(read) : Read(&team_git::completionOrigin)), keepMs_(keepMs) {
    clock_.start();
}

QString TeamRepositoryOrigins::origin(const QString& repository) {
    // Held through the read, so a second worker waits for the answer instead of asking too.
    const QMutexLocker lock(&mutex_);
    entries_.removeIf(
        [this](const auto& entry) { return clock_.elapsed() - entry.value().readAt >= keepMs_; });
    if (const auto known = entries_.constFind(repository); known != entries_.cend())
        return known->origin;
    const std::optional<QString> read = read_(repository);
    if (read)
        entries_.insert(repository, {.origin = *read, .readAt = clock_.elapsed()});
    return read.value_or(QString{});
}

} // namespace faifocode::daemon
