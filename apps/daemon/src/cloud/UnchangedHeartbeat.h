#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QJsonValue>
#include <QString>

#include <optional>

namespace faifocode::daemon {

// Most heartbeats report the same sessions and worktrees as the one before. The relay answers a
// heartbeat it applied in full with a `snapshot` digest; while the snapshot stays the same, the
// next heartbeats send that digest as `unchanged` in place of `sessions` and `worktrees`, and the
// relay records only that the machine is present. When the relay no longer holds that snapshot
// (another heartbeat, a rotated key, the daily grant renewal) or predates the field, it refuses
// the heartbeat, and the daemon sends the full snapshot at once.
//
// Only a heartbeat of one batch with no deletions takes part: the relay keeps the digest of the
// last request alone, and deletions wait for their receipts in a full heartbeat.
class UnchangedHeartbeat final {
  public:
    // The digest to send in place of the snapshot, when the relay last applied this very
    // snapshot for this machine.
    [[nodiscard]] std::optional<QString> digest(const QString& machine, const QJsonArray& sessions,
                                                const QJsonArray& worktrees) const;
    // An accepted full heartbeat: keeps the answer's `snapshot`, or forgets when it has none.
    void remember(const QString& machine, const QJsonArray& sessions, const QJsonArray& worktrees,
                  const QJsonValue& answer);
    // An accepted unchanged heartbeat: keeps the digest while the answer names it again.
    void confirm(const QString& digest, const QJsonValue& answer);
    void forget();

  private:
    static QByteArray fingerprint(const QJsonArray& sessions, const QJsonArray& worktrees);

    QString machine_;
    QByteArray fingerprint_;
    QString digest_;
};

} // namespace faifocode::daemon
