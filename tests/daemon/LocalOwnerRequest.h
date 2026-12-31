#pragma once

#include "ipc/LocalIpcServer.h"
#include "protocol/DaemonProtocol.h"
#include "runtime/SessionHost.h"

#include <QDir>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QUuid>
#include <QtEndian>
#include <QtTest>

namespace agent_test {

inline QJsonObject localOwnerRequest(faifocode::daemon::SessionHost* host,
                                     const QJsonObject& command) {
    using namespace faifocode::daemon;
    const auto endpoint =
        QDir::temp().filePath("fc-" + QUuid::createUuid().toString(QUuid::Id128).left(12));
    LocalIpcServer server(host, endpoint, "fixture-token");
    // The server keeps a plain pointer to the host: the daemon destroys the server first
    // (DaemonService). A test that drops the host from inside a request would leave the server
    // reading freed memory, which only sometimes crashes, so stop here instead. To drop the host
    // there, call SessionHost::handleCommand without IPC.
    QObject::connect(host, &QObject::destroyed, &server, [] {
        qFatal("localOwnerRequest: the SessionHost was destroyed while its IPC server was alive");
    });
    if (!server.listen())
        return {};
    QLocalSocket socket;
    QByteArray buffer;
    QJsonObject result;
    QString waitingFor;
    QObject::connect(&socket, &QLocalSocket::readyRead, &socket, [&] {
        buffer.append(socket.readAll());
        while (buffer.size() >= 4) {
            const auto length = qsizetype(qFromBigEndian<quint32>(buffer.constData()));
            if (buffer.size() - 4 < length)
                break;
            const auto frame = QJsonDocument::fromJson(buffer.mid(4, length)).object();
            buffer.remove(0, 4 + length);
            if (frame.value("correlation_id").toString() == waitingFor)
                result = frame.value("payload").toObject();
        }
    });
    socket.connectToServer(server.fullServerName());
    if (!QTest::qWaitFor([&] { return socket.state() == QLocalSocket::ConnectedState; }, 5000))
        return {};
    const auto call = [&](const QJsonObject& request) {
        result = {};
        waitingFor = request.value("message_id").toString();
        socket.write(protocol::encodeFrame(request));
        if (!QTest::qWaitFor([&] { return !result.isEmpty(); }, 10000))
            return QJsonObject{};
        return result;
    };
    if (!call({{"protocol_version", protocol::currentVersion},
               {"message_id", QUuid::createUuid().toString(QUuid::Id128)},
               {"message_type", "daemon.hello"},
               {"sent_at", protocol::timestamp()},
               {"payload", QJsonObject{{"token", "fixture-token"}, {"client_id", "desktop-test"}}}})
             .value("ok")
             .toBool())
        return {};
    return call(command);
}
} // namespace agent_test
