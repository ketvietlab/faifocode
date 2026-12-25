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
    return read(repository).value_or(QString{});
}

std::optional<QString> TeamRepositoryOrigins::read(const QString& repository) {
    // Held through the read, so a second worker waits for the answer instead of asking too.
    const QMutexLocker lock(&mutex_);
    entries_.removeIf(
        [this](const auto& entry) { return clock_.elapsed() - entry.value().readAt >= keepMs_; });
    if (const auto known = entries_.constFind(repository); known != entries_.cend())
        return known->origin;
    const std::optional<QString> answer = read_(repository);
    if (answer)
        entries_.insert(repository, {.origin = *answer, .readAt = clock_.elapsed()});
    return answer;
}

} // namespace faifocode::daemon
