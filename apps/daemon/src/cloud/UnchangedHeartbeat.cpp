#include "cloud/UnchangedHeartbeat.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>

namespace faifocode::daemon {
namespace {
// The relay's digests are well under this; anything longer is not one of them.
constexpr qsizetype maximumDigestLength = 128;

QString snapshotOf(const QJsonValue& answer) {
    const QString digest = answer.toObject().value(QStringLiteral("snapshot")).toString();
    return digest.size() <= maximumDigestLength ? digest : QString();
}
} // namespace

std::optional<QString> UnchangedHeartbeat::digest(const QString& machine,
                                                  const QList<QJsonArray>& batches,
                                                  const QJsonArray& worktrees) const {
    if (digest_.isEmpty() || machine.isEmpty() || machine != machine_ ||
        fingerprint(batches, worktrees) != fingerprint_)
        return std::nullopt;
    return digest_;
}

void UnchangedHeartbeat::remember(const QString& machine, const QList<QJsonArray>& batches,
                                  const QJsonArray& worktrees, const QJsonValue& answer) {
    const QString digest = snapshotOf(answer);
    const qint64 covered = answer.toObject().value(QStringLiteral("snapshotBatches")).toInteger(1);
    if (digest.isEmpty() || machine.isEmpty() || covered != batches.size()) {
        forget();
        return;
    }
    machine_ = machine;
    fingerprint_ = fingerprint(batches, worktrees);
    digest_ = digest;
}

void UnchangedHeartbeat::confirm(const QString& digest, const QJsonValue& answer) {
    if (snapshotOf(answer) != digest)
        forget();
}

void UnchangedHeartbeat::forget() {
    machine_.clear();
    fingerprint_.clear();
    digest_.clear();
}

QByteArray UnchangedHeartbeat::fingerprint(const QList<QJsonArray>& batches,
                                           const QJsonArray& worktrees) {
    // Object keys serialize sorted, so the same snapshot always gives the same bytes. Each batch
    // stays its own array: the same sessions split another way are another snapshot.
    QJsonArray split;
    for (const QJsonArray& batch : batches)
        split.append(batch);
    return QCryptographicHash::hash(
        QJsonDocument(QJsonArray{split, worktrees}).toJson(QJsonDocument::Compact),
        QCryptographicHash::Sha256);
}

} // namespace faifocode::daemon
