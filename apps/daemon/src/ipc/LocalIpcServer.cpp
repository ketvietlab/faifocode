#include "ipc/LocalIpcServer.h"
#include "ipc/SentClock.h"
#include "providers/ClaudeCredentials.h"

#include "browser/BrowserTabHost.h"
#include "browser/BrowserTabLaunch.h"

#include "cloud/CloudControlClient.h"
#include "protocol/DaemonProtocol.h"
#include "runner/RunnerService.h"
#include "runtime/SessionHost.h"
#include "terminal/TerminalHost.h"
#include "workspace/OwnerAtlasBundles.h"
#include "workspace/OwnerWorkspaceWatch.h"

#include "FaifoCodeProductVersion.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QPointer>
#include <QSet>
#include <QStandardPaths>
#include <QTimeZone>
#include <QTimer>
#include <QUuid>
#include <QVersionNumber>

#include <utility>

namespace faifocode::daemon {
namespace {

QString lockPathFor(const QString& serverName) {
    if (QFileInfo(serverName).isAbsolute()) {
        return serverName + QStringLiteral(".lock");
    }
    QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (runtime.isEmpty()) {
        runtime = QDir::tempPath();
    }
    const QString digest = QString::fromLatin1(
        QCryptographicHash::hash(serverName.toUtf8(), QCryptographicHash::Sha256).toHex());
    return QDir(runtime).filePath(QStringLiteral("faifoengine-%1.lock").arg(digest));
}

// Past this many unsent bytes a client's next request is not read until it reads what it was
// sent. The answer to one request is at most a frame, so it always fits under
// maximumQueuedBytes; only events broadcast meanwhile can still overrun the queue. Answers held
// back count as well, but then what terminals ask is still answered (mustWait).
constexpr qint64 readPauseBytes = protocol::maximumQueuedBytes - protocol::maximumFrameBytes - 4;
// Git commands, search pages and Atlas bundle reads are answered later, several at a time and each
// up to a frame. Those answers wait until this little is unsent (sendWhenRead). The largest diff
// then leaves room for an event of a whole frame, and Ctrl-C is still read.
constexpr qint64 heldSendBytes = 192 * 1024;
// While answers wait, terminals may write up to this much before each of them and nothing else:
// without the limit their output would keep the queue above heldSendBytes for good, and without
// the turn they would show nothing until the last answer is out.
constexpr qint64 terminalTurnBytes = 64 * 1024;
// Each is at most a frame, so a client that stopped reading holds up to 32 MiB here. A window has
// 16 calls under way; the rest is for those it gave up on, which are answered all the same.
constexpr qsizetype maximumHeldAnswers = 32;
// Nothing more is read, not even for terminals, once requests of this size wait.
constexpr qint64 maximumWaitingBytes = protocol::maximumFrameBytes;
// Terminal output leaves this much below the pause, so that Ctrl-C is always read, and is not
// sent in crumbs.
constexpr qint64 terminalSpareBytes = 64 * 1024;

QJsonObject noticeEnvelope(const QString& type, const QJsonObject& payload) {
    return {{QStringLiteral("protocol_version"), protocol::currentVersion},
            {QStringLiteral("message_id"), QUuid::createUuid().toString(QUuid::WithoutBraces)},
            {QStringLiteral("message_type"), type},
            {QStringLiteral("payload"), payload}};
}

} // namespace

LocalIpcServer::LocalIpcServer(SessionHost* host, const QString& serverName,
                               const QByteArray& token, CloudControlClient* cloud, QObject* parent)
    : QObject(parent), host_(host), cloud_(cloud), server_(new QLocalServer(this)),
      serverName_(serverName), token_(token) {
    server_->setSocketOptions(QLocalServer::UserAccessOption);
    connect(server_, &QLocalServer::newConnection, this, &LocalIpcServer::acceptConnections);
    connect(host_, &SessionHost::eventReady, this, &LocalIpcServer::broadcastEvent);
    connect(host_, &SessionHost::teamEvent, this, &LocalIpcServer::broadcastTeamEvent);
    connect(host_, &SessionHost::scheduleEvent, this, &LocalIpcServer::broadcastTeamEvent);
    connect(host_, &SessionHost::noticeReady, this, &LocalIpcServer::broadcastNotice);
    if (cloud_ != nullptr)
        connect(&cloud_->runners(), &runner::RunnerService::pairingChanged, this,
                [this](const QJsonObject& payload) {
                    broadcastNotice(QStringLiteral("runner.pairing.changed"), payload);
                });
    connectBrowserTabs();
}

LocalIpcServer::~LocalIpcServer() { close(); }

bool LocalIpcServer::listen() {
    if (serverName_.isEmpty() || token_.isEmpty()) {
        error_ = QStringLiteral("The local endpoint and credential are required.");
        return false;
    }
    lock_ = std::make_unique<QLockFile>(lockPathFor(serverName_));
    if (!lock_->tryLock()) {
        error_ = QStringLiteral("Another FaifoEngine owns the local endpoint.");
        lock_.reset();
        return false;
    }
    if (server_->listen(serverName_)) {
        return true;
    }
    QLocalServer::removeServer(serverName_);
    if (server_->listen(serverName_)) {
        return true;
    }
    error_ = server_->errorString();
    lock_->unlock();
    lock_.reset();
    return false;
}

QString LocalIpcServer::errorString() const {
    return error_.isEmpty() ? server_->errorString() : error_;
}

QString LocalIpcServer::serverName() const { return serverName_; }

QString LocalIpcServer::fullServerName() const {
    return server_->isListening() ? server_->fullServerName() : serverName_;
}

void LocalIpcServer::close() {
    for (QLocalSocket* socket : connections_.keys()) {
        socket->disconnect(this);
        socket->close();
        socket->deleteLater();
    }
    connections_.clear();
    if (server_->isListening()) {
        server_->close();
        QLocalServer::removeServer(serverName_);
    }
    if (lock_) {
        lock_->unlock();
        lock_.reset();
    }
}

void LocalIpcServer::setHelloTimeout(const int milliseconds) {
    helloTimeoutMs_ = qMax(1, milliseconds);
}

void LocalIpcServer::setMaximumConnections(const int count) {
    maximumConnections_ = qMax(1, count);
}

int LocalIpcServer::connectionCount() const { return static_cast<int>(connections_.size()); }

void LocalIpcServer::acceptConnections() {
    while (QLocalSocket* socket = server_->nextPendingConnection()) {
        // readClient may pause for outbound backpressure. Bound Qt's unread
        // transport buffer as well as the application's frame assembler.
        socket->setReadBufferSize(protocol::maximumFrameBytes + 4);
        if (connections_.size() >= maximumConnections_) {
            // Not tracked: reply once, then let the peer see EOF. A client that never reads
            // cannot hold the slot because the socket is aborted after a short grace period.
            const QJsonObject synthetic{
                {QStringLiteral("message_type"), QStringLiteral("daemon.connection")}};
            const QByteArray frame = protocol::encodeFrame(
                protocol::failure(synthetic, QStringLiteral("connection_limit"),
                                  QStringLiteral("Too many local connections to FaifoEngine.")));
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            socket->write(frame);
            socket->flush();
            socket->disconnectFromServer();
            const QPointer<QLocalSocket> guarded(socket);
            QTimer::singleShot(1'000, socket, [guarded] {
                if (guarded)
                    guarded->abort();
            });
            continue;
        }
        Connection connection;
        connection.id = ++lastConnectionId_;
        connection.arrivalChecks = new QTimer(socket);
        connection.arrivalChecks->setInterval(RequestArrivals::checkInterval);
        connect(connection.arrivalChecks, &QTimer::timeout, this,
                [this, socket] { checkArrivals(socket); });
        connections_.insert(socket, connection);
        connect(socket, &QLocalSocket::readyRead, this, [this, socket] { readClient(socket); });
        // Queued so a flush() while answering does not read the next request inside that one.
        const QPointer<QLocalSocket> writing(socket);
        connect(
            socket, &QLocalSocket::bytesWritten, this,
            [this, writing] {
                if (writing)
                    sendHeld(writing);
                if (writing)
                    answerWaiting(writing);
                if (writing && writing->bytesAvailable() > 0)
                    readClient(writing);
                if (browserTabs() != nullptr && writing) {
                    const auto it = connections_.constFind(writing.data());
                    if (it != connections_.cend() && it->owner())
                        browserTabs()->connectionDrained(it->id);
                }
                if (terminals_ != nullptr && writing &&
                    writing->bytesToWrite() <= readPauseBytes / 2) {
                    const auto it = connections_.constFind(writing.data());
                    if (it != connections_.cend())
                        terminals_->connectionDrained(it->id);
                }
            },
            Qt::QueuedConnection);
        connect(socket, &QLocalSocket::disconnected, this, [this, socket] {
            const quint64 id = connections_.take(socket).id;
            socket->deleteLater();
            if (host_ != nullptr)
                host_->connectionClosed(id);
            if (terminals_ != nullptr)
                terminals_->connectionClosed(id);
            if (browserTabs() != nullptr)
                browserTabs()->connectionClosed(id);
            if (id != 0 && id == updateHolder_)
                releaseUpdateHold();
        });
        const QPointer<QLocalSocket> guarded(socket);
        QTimer::singleShot(helloTimeoutMs_, this, [this, guarded] {
            if (!guarded)
                return;
            const auto it = connections_.constFind(guarded.data());
            if (it == connections_.cend() || it->authenticated)
                return;
            // abort() emits disconnected synchronously, which removes the entry.
            guarded->abort();
        });
    }
}

void LocalIpcServer::readClient(QLocalSocket* socket) {
    auto it = connections_.find(socket);
    if (it == connections_.end()) {
        return;
    }
    noteArrivals(socket, *it);
    while (socket->bytesAvailable() > 0) {
        // A client that sends many requests at once, as after a reconnect, is answered as
        // fast as it reads rather than disconnected for letting the answers pile up.
        if (socket->bytesToWrite() > readPauseBytes || it->waitingBytes > maximumWaitingBytes) {
            return;
        }
        if (it->expectedSize == 0) {
            if (socket->bytesAvailable() < 4) {
                return;
            }
            const QByteArray header = socket->read(4);
            it->bytesRead += header.size();
            it->expectedSize = (static_cast<quint32>(static_cast<uchar>(header[0])) << 24U) |
                               (static_cast<quint32>(static_cast<uchar>(header[1])) << 16U) |
                               (static_cast<quint32>(static_cast<uchar>(header[2])) << 8U) |
                               static_cast<quint32>(static_cast<uchar>(header[3]));
            if (it->expectedSize == 0 ||
                it->expectedSize > static_cast<quint32>(protocol::maximumFrameBytes)) {
                socket->abort();
                return;
            }
            it->frame.clear();
            it->frame.reserve(static_cast<qsizetype>(it->expectedSize));
        }
        const qsizetype remaining = static_cast<qsizetype>(it->expectedSize) - it->frame.size();
        const QByteArray part = socket->read(qMin(socket->bytesAvailable(), remaining));
        it->bytesRead += part.size();
        it->frame.append(part);
        if (it->frame.size() != static_cast<qsizetype>(it->expectedSize)) {
            return;
        }
        const QByteArray frame = std::exchange(it->frame, {});
        it->expectedSize = 0;
        consumeFrame(socket, frame, it->arrivals.arrival(it->bytesRead));
        it = connections_.find(socket);
        if (it == connections_.end()) {
            return;
        }
    }
}

void LocalIpcServer::noteArrivals(QLocalSocket* socket, Connection& connection) {
    connection.arrivals.received(connection.bytesRead + socket->bytesAvailable(),
                                 socket->bytesAvailable() >= socket->readBufferSize(),
                                 RequestArrivals::Clock::now());
}

void LocalIpcServer::checkArrivals(QLocalSocket* socket) {
    if (!connections_.contains(socket))
        return;
    const auto now = RequestArrivals::Clock::now();
    // Takes what the event loop has not come to yet. It can read requests, or close the connection.
    const bool came = socket->waitForReadyRead(0);
    const auto it = connections_.find(socket);
    if (it == connections_.end())
        return;
    noteArrivals(socket, *it);
    const bool full = socket->bytesAvailable() >= socket->readBufferSize();
    const bool reading = it->waiting.isEmpty() &&
                         socket->bytesToWrite() + it->heldBytes <= readPauseBytes &&
                         socket->bytesAvailable() == 0;
    it->arrivals.checked(!came && !full, reading, now);
    if (!it->arrivals.behind())
        it->arrivalChecks->stop();
}

void LocalIpcServer::consumeFrame(QLocalSocket* socket, const QByteArray& frame,
                                  const RequestArrivals::Clock::time_point arrived) {
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(frame, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        socket->abort();
        return;
    }
    const QJsonObject request = document.object();
    const protocol::ValidationResult validation = protocol::validateEnvelope(request);
    if (!validation.valid) {
        send(socket, protocol::failure(request, validation.errorCode, validation.message));
        socket->disconnectFromServer();
        return;
    }

    auto it = connections_.find(socket);
    if (it == connections_.end()) {
        return;
    }
    const QString type = request.value(QStringLiteral("message_type")).toString();
    if (!it->authenticated) {
        if (type != QStringLiteral("daemon.hello")) {
            send(socket, protocol::failure(request, QStringLiteral("authentication_required"),
                                           QStringLiteral("daemon.hello must be sent first.")));
            socket->disconnectFromServer();
            return;
        }
        const QJsonObject payload = request.value(QStringLiteral("payload")).toObject();
        if (payload.contains(QStringLiteral("agent_token"))) {
            const QString agentToken = payload.value(QStringLiteral("agent_token")).toString();
            if (!host_->isAgentToken(agentToken)) {
                send(socket, protocol::failure(request, QStringLiteral("authentication_failed"),
                                               QStringLiteral("The agent credential is invalid.")));
                socket->disconnectFromServer();
                return;
            }
            it->authenticated = true;
            it->agentToken = agentToken;
            it->clientId =
                QStringLiteral("agent:") + QUuid::createUuid().toString(QUuid::WithoutBraces);
            send(socket,
                 protocol::response(
                     request,
                     {{QStringLiteral("ok"), true},
                      {QStringLiteral("protocol_version"), protocol::currentVersion},
                      {QStringLiteral("agent"), true},
                      {QStringLiteral("managed_start_reply"), QStringLiteral("grace_v1")},
                      // ADR 0143: the delegation modes this Engine accepts.
                      {QStringLiteral("managed_agent"),
                       QJsonObject{{QStringLiteral("contexts"),
                                    QJsonArray{QStringLiteral("fresh"), QStringLiteral("fork")}},
                                   {QStringLiteral("isolation"),
                                    QJsonArray{QStringLiteral("none"), QStringLiteral("worktree")}},
                                   {QStringLiteral("continue"), true}}},
                      {QStringLiteral("daemon_version"),
                       QStringLiteral(FAIFOCODE_PRODUCT_VERSION)}}));
            return;
        }
        if (payload.contains(QStringLiteral("browser_token"))) {
            greetBrowser(socket, request);
            return;
        }
        if (!tokenMatches(payload.value(QStringLiteral("token")).toString().toUtf8())) {
            send(socket, protocol::failure(request, QStringLiteral("authentication_failed"),
                                           QStringLiteral("The local credential is invalid.")));
            socket->disconnectFromServer();
            return;
        }
        it->authenticated = true;
        it->clientId = payload.value(QStringLiteral("client_id")).toString();
        if (it->clientId.isEmpty() || it->clientId.size() > 128) {
            it->clientId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        }
        const int minor = protocol::negotiatedMinor(payload);
        it->activityGroups = minor >= 1 && payload.value("transcript_activity_groups").toBool();
        // ADR 0119: an SSH client names this machine by its host key (daemon.host_identity/1).
        QString hostKeyFingerprint;
        if (minor >= 1 && hostKeyFingerprint_)
            hostKeyFingerprint = hostKeyFingerprint_();
        QJsonArray features = protocol::features(minor);
        if (minor >= 1 && payload.value("local_repository_scope").toBool()) {
            it->repositoryOwnerPeer = repository_facts::localOwnerPeer(*socket);
            if (localRepositoryOwner(socket)) {
                features.append(QStringLiteral("local_repository_scope/1"));
                if (payload.value("private_memory").toBool()) {
                    it->privateMemory = true;
                    features.append(QStringLiteral("private_memory/1"));
                }
            }
        }
        if (minor >= 1 && terminals_ != nullptr) {
            features.append(QStringLiteral("pty/1"));
            // pty.close is refused while another client is attached. The first daemons with
            // pty/1 did not check.
            features.append(QStringLiteral("pty.close_checked/1"));
        }
        if (minor >= 1 && browserTabs() != nullptr && host_->isLocalClient(it->clientId))
            features.append(QLatin1String(browser_tab::feature));
        QJsonObject hello{
            {QStringLiteral("ok"), true},
            {QStringLiteral("protocol_version"), protocol::currentVersion},
            {QStringLiteral("protocol_minor"), minor},
            {QStringLiteral("features"), features},
            {QStringLiteral("daemon_version"), QStringLiteral(FAIFOCODE_PRODUCT_VERSION)},
            {QStringLiteral("client_id"), it->clientId},
            {QStringLiteral("maximum_frame_bytes"),
             static_cast<qint64>(protocol::maximumFrameBytes)},
            {QStringLiteral("capabilities"),
             QJsonArray{
                 QStringLiteral("storage.size.read"), QStringLiteral("storage.size.apply"),
                 QStringLiteral("storage.retention.read"),
                 QStringLiteral("storage.retention.apply"), QStringLiteral("storage.options.read"),
                 QStringLiteral("storage.options.apply"), QStringLiteral("agent.options.read"),
                 QStringLiteral("agent.options.apply"), QStringLiteral("storage.compaction.start"),
                 QStringLiteral("storage.compaction.read"),
                 QStringLiteral("storage.breakdown.read"), QStringLiteral("storage.export.start"),
                 QStringLiteral("storage.export.read"), QStringLiteral("session.read"),
                 QStringLiteral("session.control"), QStringLiteral("session.delete"),
                 QStringLiteral("transcript.read"), QStringLiteral("approval.resolve"),
                 QStringLiteral("session.agent_messages.read"),
                 QStringLiteral("session.agent_messages.release"),
                 QStringLiteral("session.reviewer.get"), QStringLiteral("session.reviewer.set"),
                 QStringLiteral("session.work_report.read"),
                 QStringLiteral("session.configuration.read"),
                 QStringLiteral("session.configuration.apply"),
                 QStringLiteral("session.execution_policy.apply"),
                 QStringLiteral("session.mode.apply"), QStringLiteral("attachment.stage.begin"),
                 QStringLiteral("attachment.stage.chunk"),
                 QStringLiteral("attachment.stage.commit"),
                 QStringLiteral("attachment.stage.cancel"), QStringLiteral("session.prepare/1"),
                 // MCP media is journaled as media_ref blocks resolved from the
                 // owner-only <state dir>/media store (same user; no IPC bytes).
                 QStringLiteral("media.local_store")}}};
        if (!hostKeyFingerprint.isEmpty())
            hello.insert(QStringLiteral("host_key_fingerprint"), hostKeyFingerprint);
        // ADR 0144: a machine window compares it with its own computer's zone.
        if (minor >= 1)
            hello.insert(QStringLiteral("time_zone"),
                         QString::fromUtf8(QTimeZone::systemTimeZoneId()));
        send(socket, protocol::response(request, hello));
        return;
    }
    if (mustWait(socket, *it, type)) {
        it->waiting.append({request, arrived, frame.size()});
        it->waitingBytes += frame.size();
        return;
    }
    answerRequest(socket, request, arrived);
}

bool LocalIpcServer::mustWait(const QLocalSocket* socket, const Connection& connection,
                              const QString& type) const {
    // Input, Ctrl-C first of all, and acknowledgements. A new terminal can need a folder that a
    // waiting request registers.
    if (terminals_ != nullptr && connection.owner() && terminal::TerminalHost::handles(type) &&
        type != QStringLiteral("pty.open"))
        return false;
    return !connection.waiting.isEmpty() ||
           socket->bytesToWrite() + connection.heldBytes > readPauseBytes;
}

void LocalIpcServer::answerWaiting(QLocalSocket* socket) {
    // Looked up each time: an answer may drop the client.
    for (auto it = connections_.find(socket);
         it != connections_.end() && !it->waiting.isEmpty() &&
         socket->bytesToWrite() + it->heldBytes <= readPauseBytes;
         it = connections_.find(socket)) {
        const Request request = it->waiting.takeFirst();
        it->waitingBytes -= request.bytes;
        answerRequest(socket, request.envelope, request.arrived);
    }
}

void LocalIpcServer::answerRequest(QLocalSocket* socket, const QJsonObject& request,
                                   const RequestArrivals::Clock::time_point arrived) {
    const auto it = connections_.find(socket);
    if (it == connections_.end())
        return;
    const QString type = request.value(QStringLiteral("message_type")).toString();
    if (type == QStringLiteral("daemon.hello")) {
        send(socket,
             protocol::failure(request, QStringLiteral("already_authenticated"),
                               QStringLiteral("This connection is already authenticated.")));
        return;
    }
    if (shuttingDown_) {
        send(socket,
             protocol::failure(request, QStringLiteral("daemon_restarting"),
                               QStringLiteral("FaifoEngine is restarting for an upgrade.")));
        return;
    }
    if ((it->browser || type.startsWith(QStringLiteral("browser_tab."))) &&
        answerBrowserTab(socket, request, type))
        return;
    if (!it->agentToken.isEmpty()) {
        if (!AgentBroker::isOperation(type) && !SessionHost::isManagedTaskCommand(type)) {
            send(socket, protocol::failure(request, QStringLiteral("forbidden"),
                                           QStringLiteral("Agent connections may only call "
                                                          "agents.* or managed task operations.")));
            return;
        }
        // A deferred tool reply must not keep the caller's socket alive.
        const QPointer<QLocalSocket> guardedSocket(socket);
        host_->handleAgentCommandDeferred(
            it->agentToken, type, request.value(QStringLiteral("payload")).toObject(),
            [server = QPointer<LocalIpcServer>(this), guardedSocket,
             request](const QJsonObject& result) {
                if (!server || guardedSocket.isNull() ||
                    !server->connections_.contains(guardedSocket))
                    return;
                server->send(guardedSocket, protocol::response(request, result));
            });
        return;
    }
    const QLatin1StringView privateMemoryPrefix("private_memory.");
    if (type.startsWith(privateMemoryPrefix)) {
        answerPrivateMemory(socket, request, type.mid(privateMemoryPrefix.size()));
        return;
    }
    const QLatin1StringView repositoryFactsPrefix("repository_facts.");
    if (type.startsWith(repositoryFactsPrefix)) {
        answerRepositoryFacts(socket, request, type.mid(repositoryFactsPrefix.size()));
        return;
    }
    if (type == QStringLiteral("daemon.clock")) {
        // The answer carries the clock, as every answer does.
        send(socket, protocol::response(request, {{QStringLiteral("ok"), true}}));
        return;
    }
    if (handleUpdate(socket, request, type))
        return;
    if (type == QStringLiteral("daemon.prepare_upgrade") ||
        type == QStringLiteral("daemon.stop_if_idle")) {
        const QVersionNumber current =
            QVersionNumber::fromString(QStringLiteral(FAIFOCODE_PRODUCT_VERSION));
        const QVersionNumber replacement =
            QVersionNumber::fromString(request.value(QStringLiteral("payload"))
                                           .toObject()
                                           .value(QStringLiteral("replacement_version"))
                                           .toString());
        if (type == QStringLiteral("daemon.prepare_upgrade") &&
            (replacement.isNull() || QVersionNumber::compare(replacement, current) <= 0)) {
            send(socket,
                 protocol::failure(
                     request, QStringLiteral("invalid_replacement_version"),
                     QStringLiteral("The replacement must be newer than this FaifoEngine.")));
            return;
        }
        if (const QJsonObject busy = busyReason(); !busy.isEmpty()) {
            send(socket, protocol::response(request, busy));
            return;
        }
        shuttingDown_ = true;
        server_->close();
        send(socket, protocol::response(request, {{QStringLiteral("ok"), true}}));
        socket->flush();
        emit shutdownRequested();
        return;
    }
    if (type.startsWith(QStringLiteral("provider.claude.credentials."))) {
        if (!credentials_) {
            send(socket,
                 protocol::failure(
                     request, QStringLiteral("unsupported"),
                     QStringLiteral(
                         "Claude credential settings are unavailable on this FaifoEngine.")));
            return;
        }
        const QPointer<QLocalSocket> guard(socket);
        const QPointer<LocalIpcServer> server(this);
        // Retain only correlation fields in the asynchronous callback, never its secret payload.
        auto envelope = request;
        envelope.remove(QStringLiteral("payload"));
        credentials_->handle(
            type.mid(QStringLiteral("provider.claude.credentials.").size()),
            request.value(QStringLiteral("payload")).toObject(),
            [server, guard, envelope](const QJsonObject& result, const QString& error) {
                if (!server || !guard || !server->connections_.contains(guard))
                    return;
                if (!error.isEmpty()) {
                    server->send(guard, protocol::failure(
                                            envelope, QStringLiteral("credential_error"), error));
                    return;
                }
                auto payload = result;
                payload.insert(QStringLiteral("ok"), true);
                server->send(guard, protocol::response(envelope, payload));
            });
        return;
    }
    if (type == QStringLiteral("provider.models") ||
        type == QStringLiteral("provider.rate_limits") ||
        type == QStringLiteral("provider.runtime_status")) {
        const QPointer<QLocalSocket> guardedSocket(socket);
        host_->handleProviderQuery(request, [this, guardedSocket,
                                             request](const QJsonObject& result,
                                                      const QString& providerError) {
            if (guardedSocket.isNull() || !connections_.contains(guardedSocket)) {
                return;
            }
            send(guardedSocket,
                 providerError.isEmpty()
                     ? protocol::response(request, result)
                     : protocol::failure(request, QStringLiteral("provider_error"), providerError));
        });
        return;
    }
    if (type == QStringLiteral("session.fork")) {
        const QPointer<QLocalSocket> guardedSocket(socket);
        host_->forkSession(request, [this, guardedSocket, request](const QJsonObject& result) {
            if (guardedSocket.isNull() || !connections_.contains(guardedSocket))
                return;
            send(guardedSocket, protocol::response(request, result));
        });
        return;
    }
    // These requests can answer later, including a leader turn waiting for its checkout.
    if (SessionHost::isManagedTaskCommand(type) || SessionHost::isBackgroundTaskCommand(type) ||
        type.startsWith(QStringLiteral("team.")) || type == QStringLiteral("session.worktrees") ||
        type.startsWith(QStringLiteral("session.setup.")) ||
        type == QStringLiteral("pull_requests.get") || type.startsWith(QStringLiteral("git.")) ||
        type.startsWith(QStringLiteral("search.")) || OwnerAtlasBundles::handles(type) ||
        type == QStringLiteral("workspace.repository.preview") ||
        type == QStringLiteral("workspace.repository.remove") ||
        type == QStringLiteral("session.start_turn") || type == QStringLiteral("session.compact") ||
        type == QStringLiteral("session.decision.answer")) {
        const QPointer<QLocalSocket> guardedSocket(socket);
        const bool git = type.startsWith(QStringLiteral("git."));
        const bool canBeLarge =
            git || type == QStringLiteral("search.next") || OwnerAtlasBundles::handles(type);
        // The time a Git command was on its way counts as well, for clients that say when it left.
        // Worked out only now, so that time asleep while it waited here counts too.
        const auto counted = git ? countedFrom(request.value(QStringLiteral("payload"))
                                                   .toObject()
                                                   .value(QStringLiteral("sent_clock_ms")),
                                               clock(), RequestArrivals::Clock::now(), arrived)
                                 : arrived;
        const auto answer = canBeLarge ? &LocalIpcServer::sendWhenRead : &LocalIpcServer::send;
        host_->handleCommandDeferred(
            request, it->clientId,
            [server = QPointer<LocalIpcServer>(this), guardedSocket, request,
             answer](const QJsonObject& result) {
                if (!server || guardedSocket.isNull() ||
                    !server->connections_.contains(guardedSocket))
                    return;
                (server.data()->*answer)(guardedSocket, protocol::response(request, result));
            },
            it->id, counted);
        return;
    }
    if (terminals_ != nullptr && terminal::TerminalHost::handles(type)) {
        // A new shell is new work, which an update in progress would cut off.
        if (type == QStringLiteral("pty.open") && host_->heldForUpdate()) {
            send(socket, protocol::response(request, SessionHost::heldForUpdateError()));
            return;
        }
        const QPointer<QLocalSocket> guardedSocket(socket);
        // Kept for the answer: which request it was, never the input it carried.
        auto envelope = request;
        envelope.remove(QStringLiteral("payload"));
        terminals_->handle(
            it->id, type, request.value(QStringLiteral("payload")).toObject(),
            [server = QPointer<LocalIpcServer>(this), guardedSocket,
             envelope](const QJsonObject& result) {
                if (server && guardedSocket && server->connections_.contains(guardedSocket))
                    server->send(guardedSocket, protocol::response(envelope, result));
            });
        return;
    }
    if (cloud_ != nullptr && cloud_->handles(type)) {
        const QPointer<QLocalSocket> guardedSocket(socket);
        cloud_->handleLocal(
            type, request.value(QStringLiteral("payload")).toObject(),
            [this, guardedSocket, request](const QJsonObject& result, const QString& remoteError) {
                if (guardedSocket.isNull() || !connections_.contains(guardedSocket))
                    return;
                send(guardedSocket,
                     remoteError.isEmpty()
                         ? protocol::response(request, result)
                         : protocol::failure(request, QStringLiteral("remote_error"), remoteError));
            },
            it->clientId);
        return;
    }
    if (OwnerWorkspaceWatch::handles(type) && host_->isLocalClient(it->clientId)) {
        watchWorkspace(socket, request);
        return;
    }
    const bool read = OwnerWorkspaceWatch::reads(type, request.value("payload").toObject()) &&
                      host_->isLocalClient(it->clientId);
    const QString readPath =
        read ? request.value("payload").toObject().value("path").toString() : QString{};
    const QByteArray stateBefore = read ? OwnerWorkspaceWatch::entryState(readPath) : QByteArray{};
    // The time on its way counts for changes to files too (fs.sent_clock/1).
    const auto counted = countedFrom(request.value("payload").toObject().value("sent_clock_ms"),
                                     clock(), RequestArrivals::Clock::now(), arrived);
    auto result = host_->handleCommand(request, it->clientId, counted);
    if (read && result.value("ok").toBool())
        workspaceWatch(socket)->rememberRead(readPath, stateBefore);
    if (it->activityGroups &&
        !request.value("payload").toObject().value("raw_activity_details").toBool() &&
        (type == "session.transcript_window" || type == "session.attach" ||
         type == "session.events_after" || type == "session.transcript_page")) {
        const auto events = result.value("events").toArray();
        const auto projected = host_->activitySummaryEvents(events);
        QSet<QPair<qint64, QString>> grouped;
        for (qsizetype index = 0; index < events.size(); ++index) {
            const auto event = events.at(index).toObject();
            const auto summary = projected.at(index).toObject();
            if (summary.value("event_type") == "activity.group.summary")
                grouped.insert({event.value("turn_sequence").toInteger(),
                                event.value("payload").toObject().value("item_id").toString(
                                    event.value("payload")
                                        .toObject()
                                        .value("item")
                                        .toObject()
                                        .value("id")
                                        .toString())});
        }
        result.insert("events", projected);
        QJsonArray partial;
        for (const auto& value : result.value("partial_items").toArray())
            if (!grouped.contains({value.toObject().value("turn_sequence").toInteger(),
                                   value.toObject().value("item_id").toString()}))
                partial.append(value);
        result.insert("partial_items", partial);
        result.insert("activity_groups_version", 1);
    }
    send(socket, protocol::response(request, result));
}

QByteArray LocalIpcServer::frameFor(QLocalSocket* socket, const QJsonObject& envelope) const {
    const auto client = connections_.constFind(socket);
    const bool owner = client != connections_.cend() && client->owner();
    // An answer kept back shows the clock of when it was ready. That is still between the request
    // and its arrival, which is all the client relies on (DaemonClock).
    const QByteArray frame = owner && envelope.contains(QStringLiteral("correlation_id"))
                                 ? protocol::encodeAnswer(envelope, clock())
                                 : protocol::encodeFrame(envelope);
    if (frame.size() <= protocol::maximumFrameBytes + 4)
        return frame;
    // ADR 0115: a message too large for one frame never costs the client its connection.
    qWarning("Replacing %s of %lld bytes: it exceeds the frame limit.",
             qUtf8Printable(envelope.value(QStringLiteral("message_type")).toString()),
             static_cast<long long>(frame.size()));
    return protocol::encodeFrame(protocol::oversizedReplacement(envelope, frame.size()));
}

void LocalIpcServer::send(QLocalSocket* socket, const QJsonObject& envelope) {
    write(socket, frameFor(socket, envelope));
}

void LocalIpcServer::write(QLocalSocket* socket, const QByteArray& frame) {
    if (socket->bytesToWrite() + frame.size() > protocol::maximumQueuedBytes) {
        // A client that stopped reading is dropped; it reconnects and reads the state again.
        qWarning("Dropping a client: %lld bytes already queued.",
                 static_cast<long long>(socket->bytesToWrite()));
        socket->abort();
        return;
    }
    socket->write(frame);
    const auto it = connections_.find(socket);
    if (it == connections_.end())
        return;
    if (!it->held.isEmpty())
        it->sentPastHeld += frame.size();
    noteBacklog(socket, *it);
}

void LocalIpcServer::noteBacklog(QLocalSocket* socket, Connection& connection) {
    if (socket->bytesToWrite() + connection.heldBytes <= readPauseBytes ||
        connection.arrivals.behind())
        return;
    // Requests wait until the client has read more.
    connection.arrivals.fallBehind(RequestArrivals::Clock::now());
    connection.arrivalChecks->start();
}

void LocalIpcServer::sendWhenRead(QLocalSocket* socket, const QJsonObject& envelope) {
    const auto it = connections_.find(socket);
    if (it == connections_.end())
        return;
    if (it->held.size() >= maximumHeldAnswers) {
        // As in write(): it reconnects and asks again.
        qWarning("Dropping a client: %lld answers already wait.",
                 static_cast<long long>(it->held.size()));
        socket->abort();
        return;
    }
    it->held.append(frameFor(socket, envelope));
    it->heldBytes += it->held.constLast().size();
    noteBacklog(socket, *it);
    sendHeld(socket);
}

void LocalIpcServer::sendHeld(QLocalSocket* socket) {
    // Looked up each time: send() may drop the client.
    for (auto it = connections_.find(socket); it != connections_.end() && !it->held.isEmpty();
         it = connections_.find(socket)) {
        // Answers sent at once, such as files, can keep the queue above heldSendBytes for as long
        // as the client asks for more. After a frame of them the next held answer goes with them.
        const bool passed = it->sentPastHeld > protocol::maximumFrameBytes;
        if (socket->bytesToWrite() > (passed ? readPauseBytes : heldSendBytes))
            return;
        if (terminals_ != nullptr) {
            const quint64 id = it->id;
            it->terminalTurn = true;
            terminals_->connectionDrained(id);
            it = connections_.find(socket);
            if (it == connections_.end())
                return;
            it->terminalTurn = false;
        }
        const QByteArray frame = it->held.takeFirst();
        it->heldBytes -= frame.size();
        write(socket, frame);
        it = connections_.find(socket);
        if (it != connections_.end())
            it->sentPastHeld = 0;
    }
}

// Team and schedule events reach every authenticated client, never an agent.
void LocalIpcServer::broadcastTeamEvent(const QString& type, const QJsonObject& payload) {
    const QJsonObject envelope{
        {QStringLiteral("protocol_version"), protocol::currentVersion},
        {QStringLiteral("message_id"), QUuid::createUuid().toString(QUuid::WithoutBraces)},
        {QStringLiteral("message_type"), type},
        {QStringLiteral("sent_at"), protocol::timestamp()},
        {QStringLiteral("payload"), payload}};
    const QList<QLocalSocket*> sockets = connections_.keys();
    for (QLocalSocket* socket : sockets) {
        const auto it = connections_.constFind(socket);
        if (it != connections_.cend() && it->owner())
            send(socket, envelope);
    }
}

void LocalIpcServer::broadcastEvent(const QJsonObject& journaled) {
    // This socket serves this machine and SSH only.
    const QJsonObject event = host_->localEvent(journaled);
    QJsonObject envelope{
        {QStringLiteral("protocol_version"), protocol::currentVersion},
        {QStringLiteral("message_id"), QUuid::createUuid().toString(QUuid::WithoutBraces)},
        {QStringLiteral("message_type"), QStringLiteral("session.event")},
        {QStringLiteral("session_id"), event.value(QStringLiteral("session_id"))},
        {QStringLiteral("session_generation"), event.value(QStringLiteral("session_generation"))},
        {QStringLiteral("cursor"), event.value(QStringLiteral("cursor"))},
        {QStringLiteral("turn_sequence"), event.value(QStringLiteral("turn_sequence"))},
        {QStringLiteral("sent_at"), event.value(QStringLiteral("sent_at"))},
        {QStringLiteral("payload"),
         QJsonObject{{QStringLiteral("event_type"), event.value(QStringLiteral("event_type"))},
                     {QStringLiteral("data"), event.value(QStringLiteral("payload"))}}}};
    // send() aborts a client whose queue is full, and abort() emits disconnected synchronously,
    // which removes that socket from connections_. Iterate a snapshot so the loop stays valid.
    const QList<QLocalSocket*> sockets = connections_.keys();
    for (QLocalSocket* socket : sockets) {
        const auto it = connections_.constFind(socket);
        if (it != connections_.cend() && it->owner()) {
            auto outgoing = envelope;
            if (it->activityGroups) {
                const auto projected = host_->activitySummaryEvent(event);
                outgoing.insert("payload",
                                QJsonObject{{"event_type", projected.value("event_type")},
                                            {"data", projected.value("payload")}});
            }
            send(socket, outgoing);
        }
    }
}

// The watch belongs to this connection: its notices go nowhere else and it ends with the socket.
OwnerWorkspaceWatch* LocalIpcServer::workspaceWatch(QLocalSocket* socket) {
    OwnerWorkspaceWatch* watch = connections_[socket].watch;
    if (watch == nullptr) {
        watch = new OwnerWorkspaceWatch(socket);
        connections_[socket].watch = watch;
        // Terminal output shares this queue and stays below the same mark (terminalSpareBytes).
        // A notice is at most a frame, so one sent below it never overruns the queue.
        watch->setReady([socket] { return socket->bytesToWrite() <= readPauseBytes; });
        connect(watch, &OwnerWorkspaceWatch::notice, this,
                [this, socket](const QString& type, const QJsonObject& payload) {
                    if (connections_.contains(socket))
                        send(socket, noticeEnvelope(type, payload));
                });
    }
    return watch;
}

void LocalIpcServer::watchWorkspace(QLocalSocket* socket, const QJsonObject& request) {
    const auto result = workspaceWatch(socket)->handle(
        request.value(QStringLiteral("message_type")).toString(),
        request.value(QStringLiteral("payload")).toObject(), host_->ownerWorkspaceRoots());
    send(socket, protocol::response(request, result));
}

// Not journaled and not replayed: a client that misses one reads the state again on connect.
void LocalIpcServer::broadcastNotice(const QString& type, const QJsonObject& payload) {
    const QJsonObject envelope = noticeEnvelope(type, payload);
    const QList<QLocalSocket*> sockets = connections_.keys();
    for (QLocalSocket* socket : sockets) {
        const auto it = connections_.constFind(socket);
        if (it != connections_.cend() && it->owner())
            send(socket, envelope);
    }
}

void LocalIpcServer::setTerminals(terminal::TerminalHost* terminals) {
    terminals_ = terminals;
    connect(terminals_, &terminal::TerminalHost::outgoing, this,
            &LocalIpcServer::sendConnectionEvent);
    terminals_->setConnectionRoom([this](const quint64 connection) -> qint64 {
        QLocalSocket* socket = socketOf(connection);
        if (socket == nullptr)
            return 0;
        const auto it = connections_.constFind(socket);
        const bool waiting = it != connections_.cend() && !it->held.isEmpty();
        if (waiting && !it->terminalTurn)
            return 0;
        const qint64 limit =
            waiting ? heldSendBytes + terminalTurnBytes : readPauseBytes - terminalSpareBytes;
        // Output travels as base64: four bytes for three.
        const qint64 room = (limit - socket->bytesToWrite()) / 4 * 3;
        return room >= (waiting ? terminalTurnBytes / 4 : terminalSpareBytes) ? room : 0;
    });
}

QLocalSocket* LocalIpcServer::socketOf(const quint64 connection) const {
    for (auto it = connections_.cbegin(); it != connections_.cend(); ++it)
        if (it->id == connection)
            return it.key();
    return nullptr;
}

// To the one connection it concerns, never broadcast.
void LocalIpcServer::sendConnectionEvent(const quint64 connection, const QString& type,
                                         const QJsonObject& payload) {
    if (QLocalSocket* socket = socketOf(connection))
        send(socket,
             {{QStringLiteral("protocol_version"), protocol::currentVersion},
              {QStringLiteral("message_id"), QUuid::createUuid().toString(QUuid::WithoutBraces)},
              {QStringLiteral("message_type"), type},
              {QStringLiteral("sent_at"), protocol::timestamp()},
              {QStringLiteral("payload"), payload}});
}

QJsonObject LocalIpcServer::busyReason() const {
    const int terminals = terminals_ != nullptr ? terminals_->openCount() : 0;
    const bool turns = host_->hasActiveSessions();
    if (terminals == 0 && !turns)
        return {};
    QStringList reasons;
    if (turns)
        reasons.append(QStringLiteral("An active turn prevents FaifoEngine replacement."));
    // The SSH installer reads the count from this sentence (ssh/install/transaction.py).
    if (terminals == 1)
        reasons.append(QStringLiteral("1 terminal is open on this machine. Close it before "
                                      "FaifoEngine is updated or stopped."));
    else if (terminals > 1)
        reasons.append(QStringLiteral("%1 terminals are open on this machine. Close them before "
                                      "FaifoEngine is updated or stopped.")
                           .arg(terminals));
    return {{QStringLiteral("ok"), false},
            {QStringLiteral("error_code"), QStringLiteral("daemon_busy")},
            {QStringLiteral("error_message"), reasons.join(u' ')},
            {QStringLiteral("open_terminals"), terminals}};
}

bool LocalIpcServer::tokenMatches(const QByteArray& candidate) const {
    if (candidate.size() != token_.size()) {
        return false;
    }
    uchar difference = 0;
    for (qsizetype index = 0; index < token_.size(); ++index) {
        difference |= static_cast<uchar>(candidate[index]) ^ static_cast<uchar>(token_[index]);
    }
    return difference == 0;
}

} // namespace faifocode::daemon
