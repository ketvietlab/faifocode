// browser_tab.view/1 over the local socket: who may call what, and where its events go.
#include "ipc/LocalIpcServer.h"

#include "browser/BrowserTabHost.h"
#include "protocol/DaemonProtocol.h"
#include "runtime/SessionHost.h"

#include <QLocalSocket>
#include <QPointer>
#include <QUuid>

namespace faifocode::daemon {
namespace {

// A picture is queued only behind little else, so that answers and events still arrive.
constexpr qint64 pictureBacklogBytes = 192 * 1024;

} // namespace

browser_tab::Host* LocalIpcServer::browserTabs() const {
    return host_ != nullptr ? host_->browserTabs() : nullptr;
}

void LocalIpcServer::connectBrowserTabs() {
    browser_tab::Host* tabs = browserTabs();
    if (tabs == nullptr)
        return;
    connect(tabs, &browser_tab::Host::outgoing, this, &LocalIpcServer::sendConnectionEvent);
    connect(tabs, &browser_tab::Host::revoked, this, [this](const quint64 connection) {
        if (QLocalSocket* socket = socketOf(connection))
            socket->abort();
    });
    tabs->setConnectionRoom([this](const quint64 connection) {
        QLocalSocket* socket = socketOf(connection);
        if (socket == nullptr)
            return false;
        const auto it = connections_.constFind(socket);
        return it != connections_.cend() && it->held.isEmpty() &&
               socket->bytesToWrite() <= pictureBacklogBytes;
    });
}

void LocalIpcServer::greetBrowser(QLocalSocket* socket, const QJsonObject& request) {
    const QString token =
        request.value(QStringLiteral("payload")).toObject().value("browser_token").toString();
    browser_tab::Host* tabs = browserTabs();
    if (tabs == nullptr || !tabs->isToken(token)) {
        send(socket, protocol::failure(request, QStringLiteral("authentication_failed"),
                                       QStringLiteral("The browser credential is invalid.")));
        socket->disconnectFromServer();
        return;
    }
    Connection& connection = connections_[socket];
    connection.authenticated = true;
    connection.browser = true;
    connection.clientId =
        QStringLiteral("browser:") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    const quint64 id = connection.id;
    send(socket, protocol::response(
                     request, {{QStringLiteral("ok"), true},
                               {QStringLiteral("browser"), true},
                               {QStringLiteral("protocol_version"), protocol::currentVersion}}));
    tabs->workerConnected(id, token);
}

bool LocalIpcServer::answerBrowserTab(QLocalSocket* socket, const QJsonObject& request,
                                      const QString& type) {
    const auto it = connections_.constFind(socket);
    if (it == connections_.cend())
        return true;
    const quint64 id = it->id;
    const QJsonObject payload = request.value(QStringLiteral("payload")).toObject();
    browser_tab::Host* tabs = browserTabs();
    if (it->browser) {
        if (tabs == nullptr || !tabs->workerMessage(id, type, payload))
            send(socket, protocol::failure(request, QStringLiteral("forbidden"),
                                           QStringLiteral("Browser connections may only report "
                                                          "pages and send their pictures.")));
        return true;
    }
    // Agent connections are refused by their own rule; other routes by SessionHost.
    if (tabs == nullptr || !it->agentToken.isEmpty() || !browser_tab::Host::handles(type) ||
        !host_->isLocalClient(it->clientId))
        return false;
    const QPointer<QLocalSocket> guarded(socket);
    QJsonObject answer = tabs->request(id, type, payload);
    if (!guarded || !connections_.contains(socket))
        return true;
    if (const QString code = answer.value(QStringLiteral("error_code")).toString();
        !code.isEmpty()) {
        send(socket, protocol::failure(request, code,
                                       answer.value(QStringLiteral("error_message")).toString()));
        return true;
    }
    answer.insert(QStringLiteral("ok"), true);
    send(socket, protocol::response(request, answer));
    // A new watch's first picture, after the answer that names it.
    if (guarded && connections_.contains(socket))
        tabs->connectionDrained(id);
    return true;
}

} // namespace faifocode::daemon
