#include "ipc/LocalIpcServer.h"

#include "protocol/DaemonProtocol.h"
#include "runtime/SessionHost.h"

#include <QLocalSocket>
#include <QSysInfo>

namespace faifocode::daemon {

std::optional<repository_facts::LocalOwner>
LocalIpcServer::localRepositoryOwner(QLocalSocket* socket) const {
    const auto connection = connections_.constFind(socket);
    if (connection == connections_.cend() || !connection->owner() ||
        !host_->isLocalClient(connection->clientId) || connection->repositoryOwnerPeer.isEmpty())
        return {};
    const QByteArray peer = connection->repositoryOwnerPeer;
    const auto machineId = QSysInfo::machineUniqueId();
    if (machineId.isEmpty() || repository_facts::localOwnerPeer(*socket) != peer)
        return {};

    const auto id = connection->id;
    const QPointer<const LocalIpcServer> server(this);
    const QPointer<QLocalSocket> guarded(socket);
    return repository_facts::LocalOwner{
        QString::fromLatin1(peer.left(peer.indexOf(':'))), QString::fromLatin1(machineId.toHex()),
        [server, guarded, id, peer] {
            if (!server || !guarded || server->shuttingDown_)
                return false;
            const auto connection = server->connections_.constFind(guarded);
            return connection != server->connections_.cend() && connection->id == id &&
                   connection->owner() && connection->repositoryOwnerPeer == peer &&
                   repository_facts::localOwnerPeer(*guarded) == peer;
        }};
}

void LocalIpcServer::answerRepositoryFacts(QLocalSocket* socket, const QJsonObject& request,
                                           const QString& action) {
    const auto owner = localRepositoryOwner(socket);
    const auto deny = [this, socket, &request] {
        send(socket, protocol::failure(request, "repository_scope_unavailable",
                                       "The local repository scope is unavailable."));
    };
    if (!owner) {
        deny();
        return;
    }
    const auto payload = request.value("payload").toObject();
    const auto session = payload.value("session_id").toString();
    const auto pinned = session.isEmpty() ? std::nullopt : host_->localRepositorySession(session);
    const QString root = pinned ? pinned->first : payload.value("root").toString();
    const bool sessionOnly = action == "pause" || action == "resume";
    if (root.isEmpty() || !host_->ownerWorkspaceRoots().contains(root) ||
        (sessionOnly && !pinned) ||
        (!session.isEmpty() &&
         (!pinned || payload.value("context_revision").toInteger(-1) != pinned->second))) {
        deny();
        return;
    }
    auto access = *owner;
    access.current = [owner, host = QPointer<SessionHost>(host_), session, pinned, root] {
        return host && owner->current() && host->ownerWorkspaceRoots().contains(root) &&
               (session.isEmpty() || host->localRepositorySession(session) == pinned);
    };
    auto& scopes = host_->localRepositoryScope();
    if (action == "enroll") {
        const auto scope = scopes.enroll(access, root);
        if (!scope || !access.current()) {
            deny();
            return;
        }
        send(socket,
             protocol::response(request, {{"ok", true},
                                          {"repository", scope->repository},
                                          {"permission_revision", scope->permissionRevision}}));
        return;
    }
    const auto scope = scopes.resolve(access, root);
    if (!scope || !access.current()) {
        deny();
        return;
    }
    auto result =
        host_->repositoryFactApprovals().control(access, *scope, action, payload, session);
    if (result.value("ok").toBool() && (action == "status" || action == "preview"))
        result.insert("delivery_status", host_->repositoryFactsDeliveryStatus());
    if (!access.current()) {
        deny();
        return;
    }
    send(socket, protocol::response(request, result));
}

void LocalIpcServer::answerPrivateMemory(QLocalSocket* socket, const QJsonObject& request,
                                         const QString& action) {
    const auto owner = localRepositoryOwner(socket);
    if (!owner || !connections_.value(socket).privateMemory) {
        send(socket, protocol::failure(request, "private_memory_unavailable",
                                       "Private memory is unavailable."));
        return;
    }
    QJsonObject payload = request.value("payload").toObject();
    host_->privateMemoryCommand(*owner, action, payload,
                                [server = QPointer<LocalIpcServer>(this),
                                 guarded = QPointer<QLocalSocket>(socket),
                                 identity = owner->current, request](const QJsonObject& result) {
                                    if (!server || !guarded || !identity())
                                        return;
                                    server->send(guarded, protocol::response(request, result));
                                });
}

} // namespace faifocode::daemon
