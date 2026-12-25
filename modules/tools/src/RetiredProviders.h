#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace faifocode::retired_providers {

// The one record of the agents this version no longer offers (ADR 2026-12-25). It is not a
// setting. The engine refuses their turns, new conversations and team members and does not run
// their CLI; the app leaves them out of every choice. Their stored conversations and teams stay
// readable. Tests that drive a retired agent's code clear the list.
inline QStringList& list() {
    static QStringList retired{QStringLiteral("cursor")};
    return retired;
}

inline bool contains(const QString& provider) { return list().contains(provider); }

inline QString errorCode() { return QStringLiteral("provider_retired"); }

// `hasConversation`: whether there is a history for another agent to take over.
inline QString message(const QString& provider, const bool hasConversation) {
    const QString name = provider.left(1).toUpper() + provider.mid(1);
    const QString gone = QStringLiteral("%1 is no longer supported in this version. ").arg(name);
    return gone + (hasConversation ? QStringLiteral("Choose another agent to continue; this "
                                                    "conversation's history goes with it.")
                                   : QStringLiteral("Choose another agent."));
}

inline QJsonObject refusal(const QString& provider, const bool hasConversation) {
    return {{QStringLiteral("ok"), false},
            {QStringLiteral("error_code"), errorCode()},
            {QStringLiteral("error_message"), message(provider, hasConversation)}};
}

} // namespace faifocode::retired_providers
