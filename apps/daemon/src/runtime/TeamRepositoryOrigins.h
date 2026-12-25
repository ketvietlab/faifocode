#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QMutex>
#include <QString>

#include <functional>
#include <optional>

namespace faifocode::daemon {

// ADR 0118: the origins the pull request checks compare with, for their workers only: a read
// starts git and waits for it. The checks of every team that fall together read each repository
// once; the next check, a minute later at the earliest, reads it again.
class TeamRepositoryOrigins final {
  public:
    using Read = std::function<std::optional<QString>(const QString& repository)>;
    static constexpr qint64 defaultKeepMs = 30 * 1000;

    // Without `read`, team_git::completionOrigin.
    explicit TeamRepositoryOrigins(Read read = {}, qint64 keepMs = defaultKeepMs);

    // Empty without an origin, or when git could not tell, which is asked again next time.
    // Workers that ask at the same time share one read.
    [[nodiscard]] QString origin(const QString& repository);
    // The same, telling a repository without an origin (empty) from a git that did not tell
    // (nothing).
    [[nodiscard]] std::optional<QString> read(const QString& repository);

  private:
    struct Entry final {
        QString origin;
        qint64 readAt{};
    };

    Read read_;
    qint64 keepMs_;
    QElapsedTimer clock_;
    QMutex mutex_;
    QHash<QString, Entry> entries_;
};

} // namespace faifocode::daemon
