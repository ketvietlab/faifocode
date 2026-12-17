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
                                                  const QJsonArray& sessions,
                                                  const QJsonArray& worktrees) const {
    if (digest_.isEmpty() || machine.isEmpty() || machine != machine_ ||
        fingerprint(sessions, worktrees) != fingerprint_)
        return std::nullopt;
    return digest_;
}

void UnchangedHeartbeat::remember(const QString& machine, const QJsonArray& sessions,
                                  const QJsonArray& worktrees, const QJsonValue& answer) {
    const QString digest = snapshotOf(answer);
    if (digest.isEmpty() || machine.isEmpty()) {
        forget();
        return;
    }
    machine_ = machine;
    fingerprint_ = fingerprint(sessions, worktrees);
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

QByteArray UnchangedHeartbeat::fingerprint(const QJsonArray& sessions,
                                           const QJsonArray& worktrees) {
    // Object keys serialize sorted, so the same snapshot always gives the same bytes.
    return QCryptographicHash::hash(
        QJsonDocument(QJsonArray{sessions, worktrees}).toJson(QJsonDocument::Compact),
        QCryptographicHash::Sha256);
}

} // namespace faifocode::daemon
