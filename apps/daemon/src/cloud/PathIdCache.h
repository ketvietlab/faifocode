#pragma once

#include <QByteArray>
#include <QHash>
#include <QMutex>
#include <QString>

#include <utility>

namespace faifocode::daemon {

// The keyed ids of paths, remembered between heartbeats: every heartbeat names the repository and
// worktree of every stored conversation, and those paths hardly ever change. Used from the
// heartbeat thread and the main thread at once.
class PathIdCache final {
  public:
    // Far above the paths one computer publishes; the cache starts over when it is full.
    static constexpr qsizetype maximumEntries = 16'384;

    // HMAC-SHA-256 of the kind and the path, keyed with the salt, in hexadecimal. A new salt
    // forgets the ids made with the previous one. An empty salt yields an empty id.
    [[nodiscard]] QString id(const QByteArray& kind, const QString& path, const QByteArray& salt);

    // For tests: the ids held, and how many were computed rather than remembered.
    [[nodiscard]] qsizetype size() const;
    [[nodiscard]] qint64 computed() const;

  private:
    mutable QMutex mutex_;
    QByteArray salt_;
    QHash<std::pair<QByteArray, QString>, QString> ids_;
    qint64 computed_{0};
};

} // namespace faifocode::daemon
