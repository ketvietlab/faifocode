#include "cloud/OwnedElsewhereSessions.h"

#include <QJsonObject>

namespace faifocode::daemon {
namespace {
QString sessionIdOf(const QJsonValue& snapshot) {
    const QJsonObject object = snapshot.toObject();
    const QString id = object.value(QStringLiteral("id")).toString();
    return id.isEmpty() ? object.value(QStringLiteral("sessionId")).toString() : id;
}
} // namespace

QSet<QString> OwnedElsewhereSessions::heldBack(const qint64 now) const {
    QSet<QString> held;
    for (auto it = refusedAt_.cbegin(); it != refusedAt_.cend(); ++it)
        if (now - it.value() < retryMilliseconds)
            held.insert(it.key());
    return held;
}

QJsonArray OwnedElsewhereSessions::without(const QJsonArray& snapshots, const QSet<QString>& held) {
    if (held.isEmpty())
        return snapshots;
    QJsonArray kept;
    for (const QJsonValue& snapshot : snapshots)
        if (!held.contains(sessionIdOf(snapshot)))
            kept.append(snapshot);
    return kept;
}

void OwnedElsewhereSessions::note(const QJsonArray& sent, const QJsonValue& answer,
                                  const qint64 now) {
    QSet<QString> elsewhere;
    for (const QJsonValue& value :
         answer.toObject().value(QStringLiteral("rejectedSessions")).toArray()) {
        const QJsonObject rejection = value.toObject();
        if (rejection.value(QStringLiteral("code")).toString() ==
            QStringLiteral("session_owned_by_other_machine"))
            elsewhere.insert(rejection.value(QStringLiteral("sessionId")).toString());
    }
    for (const QJsonValue& snapshot : sent) {
        const QString id = sessionIdOf(snapshot);
        if (id.isEmpty())
            continue;
        if (elsewhere.contains(id))
            refusedAt_.insert(id, now);
        else
            refusedAt_.remove(id);
    }
}

void OwnedElsewhereSessions::retain(const QSet<QString>& sessions) {
    refusedAt_.removeIf([&](const QHash<QString, qint64>::iterator entry) {
        return !sessions.contains(entry.key());
    });
}

void OwnedElsewhereSessions::clear() { refusedAt_.clear(); }

} // namespace faifocode::daemon
