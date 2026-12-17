#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QJsonValue>
#include <QList>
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
// A heartbeat sent in several batches names each one; the relay chains them and answers only the
// last with a digest that stands for all of them, so one unchanged request replaces every batch.
// A heartbeat with deletions is always sent in full: they wait for their receipts.
class UnchangedHeartbeat final {
  public:
    // The digest to send in place of every batch, when the relay last applied these very batches
    // for this machine.
    [[nodiscard]] std::optional<QString> digest(const QString& machine,
                                                const QList<QJsonArray>& batches,
                                                const QJsonArray& worktrees) const;
    // The last batch of a full heartbeat was accepted: keeps the answer's `snapshot` when it
    // stands for all of the batches (`snapshotBatches`, one when missing), or forgets. A relay
    // that predates batch digests answers each batch for itself and never names more than one.
    void remember(const QString& machine, const QList<QJsonArray>& batches,
                  const QJsonArray& worktrees, const QJsonValue& answer);
    // An accepted unchanged heartbeat: keeps the digest while the answer names it again.
    void confirm(const QString& digest, const QJsonValue& answer);
    void forget();

  private:
    static QByteArray fingerprint(const QList<QJsonArray>& batches, const QJsonArray& worktrees);

    QString machine_;
    QByteArray fingerprint_;
    QString digest_;
};

} // namespace faifocode::daemon
