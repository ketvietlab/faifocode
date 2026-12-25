#include "ipc/LocalIpcServer.h"

#include "protocol/DaemonProtocol.h"
#include "providers/downloads/ToolFailure.h"
#include "providers/downloads/ToolManager.h"

#include <QJsonArray>
#include <QLocalSocket>
#include <QUuid>

namespace faifocode::daemon {
namespace {

QJsonObject toolsNotice(const downloads::ToolStatus& status) {
    return {{QStringLiteral("protocol_version"), protocol::currentVersion},
            {QStringLiteral("message_id"), QUuid::createUuid().toString(QUuid::WithoutBraces)},
            {QStringLiteral("message_type"), QStringLiteral("tools.changed")},
            {QStringLiteral("sent_at"), protocol::timestamp()},
            {QStringLiteral("payload"), QJsonObject{{QStringLiteral("tool"), status.toJson()}}}};
}

} // namespace

void LocalIpcServer::setAgentTools(downloads::ToolManager* tools) {
    tools_ = tools;
    connect(tools_, &downloads::ToolManager::changed, this, [this](const QString& agent) {
        const QJsonObject envelope = toolsNotice(tools_->status(agent));
        const QList<QLocalSocket*> sockets = connections_.keys();
        for (QLocalSocket* socket : sockets) {
            const auto it = connections_.constFind(socket);
            if (it != connections_.cend() && it->toolNotices)
                send(socket, envelope);
        }
    });
}

bool LocalIpcServer::handleTools(QLocalSocket* socket, const QJsonObject& request,
                                 const QString& type) {
    const bool status = type == QStringLiteral("tools.status");
    const bool install = type == QStringLiteral("tools.install");
    const bool rollback = type == QStringLiteral("tools.rollback");
    const bool remove = type == QStringLiteral("tools.remove");
    if (tools_ == nullptr || !(status || install || rollback || remove))
        return false;
    const QJsonObject payload = request.value(QStringLiteral("payload")).toObject();
    if (status) {
        // Progress goes only to a client that asked for it.
        if (payload.value(QStringLiteral("subscribe")).toBool())
            connections_[socket].toolNotices = true;
        QJsonArray tools;
        for (const QString& agent : tools_->agents())
            tools.append(tools_->status(agent).toJson());
        send(socket,
             protocol::response(request, {{QStringLiteral("ok"), true},
                                          {QStringLiteral("tools"), tools},
                                          {QStringLiteral("bytes_used"), tools_->bytesUsed()}}));
        return true;
    }
    const QString agent = payload.value(QStringLiteral("agent")).toString();
    if (!tools_->agents().contains(agent)) {
        send(socket,
             protocol::failure(request, QStringLiteral("unknown_tool"),
                               QStringLiteral("FaifoEngine does not download %1.")
                                   .arg(agent.isEmpty() ? QStringLiteral("that agent") : agent)));
        return true;
    }
    const downloads::Outcome outcome =
        install    ? tools_->install(agent)
        : rollback ? tools_->rollback(agent)
                   : tools_->remove(agent, payload.value(QStringLiteral("previous_only")).toBool());
    send(socket, outcome.ok() ? protocol::response(request, {{QStringLiteral("ok"), true},
                                                             {QStringLiteral("tool"),
                                                              tools_->status(agent).toJson()}})
                              : protocol::failure(request, downloads::failureCode(outcome.failure),
                                                  outcome.message));
    return true;
}

} // namespace faifocode::daemon
