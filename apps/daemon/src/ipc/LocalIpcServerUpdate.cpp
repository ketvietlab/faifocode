// How FaifoEngine stands still while Windows replaces FaifoCode's package (ADR 2026-12-08). The
// engine keeps running and answering reads while held, so a failed install costs nothing: the
// hold is released, or released by itself when the connection that asked for it is gone.
#include "ipc/LocalIpcServer.h"

#include "cloud/CloudControlClient.h"
#include "protocol/DaemonProtocol.h"
#include "runtime/SessionHost.h"
#include "terminal/TerminalHost.h"

#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>

#include <algorithm>

namespace faifocode::daemon {

QStringList LocalIpcServer::updateBlockers() const {
    QStringList blockers = host_->updateBlockers();
    const int terminals = terminals_ != nullptr ? terminals_->openCount() : 0;
    if (terminals == 1)
        blockers.append(QStringLiteral("1 terminal is open."));
    else if (terminals > 1)
        blockers.append(QStringLiteral("%1 terminals are open.").arg(terminals));
    if (cloud_ != nullptr && (cloud_->openPeerSessions() > 0 || cloud_->openAtlasViews() > 0))
        blockers.append(QStringLiteral("A paired device is connected."));
    return blockers;
}

bool LocalIpcServer::holdForUpdate() { return takeUpdateHold(engineItself); }

// One installer at a time: whoever holds the engine is the only one who can let it go.
bool LocalIpcServer::takeUpdateHold(const quint64 holder) {
    if ((updateHolder_ != 0 && updateHolder_ != holder) || !updateBlockers().isEmpty() ||
        !host_->holdForUpdate())
        return false;
    updateHolder_ = holder;
    return true;
}

void LocalIpcServer::releaseUpdateHold() {
    updateHolder_ = 0;
    host_->releaseUpdateHold();
}

void LocalIpcServer::finishUpdate() {
    shuttingDown_ = true;
    server_->close();
    emit shutdownRequested();
}

int LocalIpcServer::ownerConnectionCount() const {
    return int(std::count_if(connections_.cbegin(), connections_.cend(), [](const Connection& it) {
        return it.authenticated && it.agentToken.isEmpty();
    }));
}

bool LocalIpcServer::handleUpdate(QLocalSocket* socket, const QJsonObject& request,
                                  const QString& type) {
    const bool stop = type == QStringLiteral("daemon.stop_for_update");
    const bool finish = type == QStringLiteral("daemon.finish_update");
    if (!stop && !finish && type != QStringLiteral("daemon.release_update_hold"))
        return false;
    const quint64 connection = connections_.value(socket).id;
    const auto reply = [this, socket, &request](const QJsonObject& result) {
        send(socket, protocol::response(request, result));
    };
    const auto refuse = [&reply](const QString& code, const QString& message) {
        reply({{QStringLiteral("ok"), false},
               {QStringLiteral("error_code"), code},
               {QStringLiteral("error_message"), message}});
    };
    const QJsonObject done{{QStringLiteral("ok"), true}};
    if (stop) {
        // `probe` asks what would block without holding anything.
        const bool probe = request.value(QStringLiteral("payload"))
                               .toObject()
                               .value(QStringLiteral("probe"))
                               .toBool();
        const QStringList blockers = updateBlockers();
        if (!blockers.isEmpty())
            refuse(QStringLiteral("daemon_busy"), blockers.join(u' '));
        else if (updateHolder_ != 0 && updateHolder_ != connection)
            refuse(QStringLiteral("update_in_progress"),
                   updateHolder_ == engineItself
                       ? QStringLiteral("FaifoEngine is installing the update.")
                       : QStringLiteral("Another window is installing the update."));
        else if (probe)
            reply(done);
        else if (takeUpdateHold(connection))
            reply(done);
        else
            refuse(QStringLiteral("daemon_busy"), QStringLiteral("FaifoEngine is busy."));
        return true;
    }
    if (connection != updateHolder_ || !host_->heldForUpdate()) {
        refuse(QStringLiteral("not_held"),
               QStringLiteral("This connection does not hold FaifoEngine for an update."));
        return true;
    }
    if (finish) {
        reply(done);
        socket->flush();
        finishUpdate();
    } else {
        releaseUpdateHold();
        reply(done);
    }
    return true;
}

} // namespace faifocode::daemon
