#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

// Helpers shared by the CloudControlClient translation units.
namespace faifocode::daemon::cloud_control {

// The most worktrees one catalogue lists.
inline constexpr qsizetype maximumCatalogWorktrees = 100;

inline QJsonObject object(const QJsonValue& value) {
    return value.isObject() ? value.toObject() : QJsonObject{};
}

inline QString responseCode(const QJsonValue& value, const QString& fallback) {
    return object(value).value(QStringLiteral("code")).toString(fallback);
}

// Scoped to a catalog worktree rather than a conversation: these name no session, through the
// relay or over a peer link.
// The hosted service does not take Grok Build conversations yet: nothing of one leaves this Mac,
// and it is never sent under another provider's name.
inline bool relayAcceptsAdapter(const QString& adapter) {
    return adapter != QStringLiteral("grok");
}

inline bool isWorktreeCommand(const QJsonObject& command) {
    const QString kind = command.value(QStringLiteral("kind")).toString();
    return kind == QStringLiteral("session.create") || kind == QStringLiteral("session.prepare") ||
           kind == QStringLiteral("worktree.branches.read") ||
           kind == QStringLiteral("worktree.configuration.read");
}

// The capabilities this daemon lists in each heartbeat. `events.forward_only/1` tells the service
// that the daemon follows its answer: while the answer lists it, events reach clients only as
// frames and the daemon uploads none. `worktrees.sealed/1`: the daemon seals the names of its
// worktree catalogue once the answer lists it too.
inline QJsonArray daemonCapabilities() {
    return QJsonArray{"transport.webrtc/1", "teams.remote/1",        "session.prepare/1",
                      "runner.relay/1",     "events.forward_only/1", "worktrees.sealed/1"};
}

// Keyed with a per-installation random salt so the relay cannot confirm guessed paths.
// An empty salt (unreadable credential store) yields an empty id, which never matches a scope.
[[nodiscard]] QString opaquePathId(const QByteArray& kind, const QString& path,
                                   const QByteArray& salt);

// Host-sealed display identity. The routing id continues to come from sourceContext.
[[nodiscard]] QString sidebarRepositoryId(const QString& repositoryKey, const QByteArray& salt);

// A deleted worktree keeps the repository recorded for it, so its conversations and any
// command naming them keep the scope they were published under.
[[nodiscard]] QJsonObject sourceContext(const QString& worktreePath, const QByteArray& salt,
                                        const QString& recordedRepository = {});

} // namespace faifocode::daemon::cloud_control
