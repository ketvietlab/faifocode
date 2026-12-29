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
inline bool isWorktreeCommand(const QJsonObject& command) {
    const QString kind = command.value(QStringLiteral("kind")).toString();
    return kind == QStringLiteral("session.create") || kind == QStringLiteral("session.prepare") ||
           kind == QStringLiteral("worktree.branches.read") ||
           kind == QStringLiteral("worktree.configuration.read");
}

// A heartbeat answer that lists this takes every adapter below. A service that does not refuses a
// whole heartbeat naming one it does not know.
inline constexpr QLatin1String sessionAdaptersCapability{"sessions.adapters/1"};

// The adapter a snapshot names, or empty when the conversation cannot be published. Without the
// capability only codex, claude and cursor are known: Antigravity keeps the codex name it has
// always had, so it stays on the phone; Copilot and Grok Build stay here.
inline QString relayAdapter(const QString& adapter, const bool everyAdapter) {
    if (adapter == QStringLiteral("claude") || adapter == QStringLiteral("cursor"))
        return adapter;
    if (adapter == QStringLiteral("copilot") || adapter == QStringLiteral("grok"))
        return everyAdapter ? adapter : QString();
    if (adapter == QStringLiteral("antigravity") && everyAdapter)
        return adapter;
    return QStringLiteral("codex");
}

// The capabilities this daemon lists in each heartbeat. `events.forward_only/1` tells the service
// that the daemon follows its answer: while the answer lists it, events reach clients only as
// frames and the daemon uploads none. `worktrees.sealed/1`: the daemon seals the names of its
// worktree catalogue once the answer lists it too. `sessions.adapters/1`: see relayAdapter().
inline QJsonArray daemonCapabilities() {
    return QJsonArray{"transport.webrtc/1",      "teams.remote/1",          "session.prepare/1",
                      "runner.relay/1",          "events.forward_only/1",   "worktrees.sealed/1",
                      "teams.refresh/1",         sessionAdaptersCapability, "teams.planning_view/1",
                      "teams.refresh_handover/1"};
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
