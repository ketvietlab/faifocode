#include "DaemonClient.h"
#include "DaemonCredentialFile.h"
#include "DaemonPaths.h"
#include "OwnerOnlyAccess.h"
#include "SleepClock.h"

#include "FaifoCodeProductVersion.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRandomGenerator>
#include <QSet>
#include <QStandardPaths>
#include <QUuid>
#include <QVersionNumber>

#include <atomic>

#include <algorithm>
#include <utility>

namespace faifocode::remote {
namespace {

std::atomic_bool launchSuspended{false};
constexpr int protocolVersion = 0;
constexpr int supportedProtocolMinor = 1;
constexpr qsizetype maximumFrameBytes = 1024 * 1024;
constexpr int transcriptRequestTimeoutMs = 10'000;
// A reply to a team leader starts its turn only after the leader's integration checkout is
// fetched, which may take up to 20 seconds; the card already shows the reply as sent.
constexpr int decisionReplyTimeoutMs = 60'000;
// ADR 0144 phase 3: a machine window waits for fs.* replies, so they never wait unbounded.
constexpr int fileRequestTimeoutMs = 20'000;
// A Git command may run for 15 seconds, after waiting for its turn on the machine. The daemon is
// told how much of this is left, so it never starts a command this client has given up on.
constexpr int gitRequestTimeoutMs = 30'000;
// The daemon sets 34 seconds of this aside for `git worktree add`. The rest is for its turn, and
// for another worktree being added to the same repository.
constexpr int worktreeRequestTimeoutMs = 60'000;

// Daemon pushes that belong to no session; everything else without a session answers a call.
bool isNotice(const QString& type) {
    static const QSet<QString> notices{
        QStringLiteral("tags.changed"), QStringLiteral("runner.pairing.changed"),
        QStringLiteral("workspace.repository.changed"), QStringLiteral("workspace.git.changed"),
        QStringLiteral("pull_requests.changed"), QStringLiteral("session.compact_support"),
        // ADR 0144: only the connection that sent fs.watch gets these.
        QStringLiteral("fs.changed"), QStringLiteral("fs.watch.state"),
        // BrowserTabClient.
        QStringLiteral("browser_tab.pages"), QStringLiteral("browser_tab.activity"),
        QStringLiteral("browser_tab.frame"), QStringLiteral("browser_tab.watch_ended")};
    return notices.contains(type);
}

bool isTerminalType(const QString& type) { return type.startsWith(QLatin1String("pty.")); }

// Reads whose answer is the same for every copy sent together. Copies waiting to be sent are
// merged into one request; writes are never merged.
bool mergesWhileQueued(const QString& type) {
    static const QSet<QString> reads{QStringLiteral("session.list"),
                                     QStringLiteral("session.pending_approvals"),
                                     QStringLiteral("session.configuration.read"),
                                     QStringLiteral("provider.models"),
                                     QStringLiteral("provider.rate_limits"),
                                     QStringLiteral("provider.runtime_status"),
                                     QStringLiteral("remote.status"),
                                     QStringLiteral("remote.devices"),
                                     QStringLiteral("remote.pairing.status")};
    return reads.contains(type);
}

// Reads that are safe to send again when the connection dropped before their answer. A write in
// flight may already have happened, and the daemon's result cache is not written atomically with
// it, so its caller is told instead of having it repeated.
bool replaysAfterDisconnect(const QString& type) {
    static const QSet<QString> replayable{QStringLiteral("session.list"),
                                          QStringLiteral("session.attach"),
                                          QStringLiteral("session.events_after"),
                                          QStringLiteral("session.transcript_page"),
                                          QStringLiteral("session.transcript_window"),
                                          QStringLiteral("session.transcript_large_event"),
                                          QStringLiteral("session.activity_group_page"),
                                          QStringLiteral("session.pending_approvals"),
                                          QStringLiteral("session.configuration.read"),
                                          QStringLiteral("session.worktrees"),
                                          QStringLiteral("session.resource.resolve"),
                                          QStringLiteral("session.output.read"),
                                          QStringLiteral("session.media.read"),
                                          QStringLiteral("session.task.output"),
                                          QStringLiteral("workspace.list"),
                                          QStringLiteral("workspace.repository.preview"),
                                          QStringLiteral("provider.models"),
                                          QStringLiteral("provider.rate_limits"),
                                          QStringLiteral("provider.runtime_status"),
                                          QStringLiteral("remote.status"),
                                          QStringLiteral("remote.devices"),
                                          QStringLiteral("remote.pairing.status"),
                                          QStringLiteral("remote.audit")};
    return replayable.contains(type);
}

constexpr QLatin1StringView clockRequest("daemon.clock");

// Requests that change a machine's files, large saves included. fs.write_abort only drops one.
bool changesFiles(const QString& type) {
    static const QSet<QString> changes{
        QStringLiteral("fs.write"),      QStringLiteral("fs.write_begin"),
        QStringLiteral("fs.write_part"), QStringLiteral("fs.write_commit"),
        QStringLiteral("fs.mkdir"),      QStringLiteral("fs.rename"),
        QStringLiteral("fs.remove")};
    return changes.contains(type);
}

// The feature of a daemon that refuses a late `type` when told when it left; else empty.
QString sentClockFeature(const QString& type) {
    return type.startsWith(QStringLiteral("git.")) ? QStringLiteral("git.sent_clock/1")
           : changesFiles(type)                    ? QStringLiteral("fs.sent_clock/1")
                                                   : QString();
}

QString notConnectedReason() { return QStringLiteral("FaifoEngine is not connected."); }

QString gitNotAnsweredReason() {
    return QStringLiteral("Git did not answer in time. The command may have run, or may still run. "
                          "Refresh before retrying.");
}

// An engine that finds the journal in use waits 5 seconds for it and exits. A new launch comes
// after that, so a launch lost to an engine that was still closing is made up for.
constexpr qint64 relaunchAfterMs = 10'000;

QMutex launchMutex;

// When this app last started an engine, by socket, until a client connects to it.
QHash<QString, QElapsedTimer>& pendingLaunches() {
    static QHash<QString, QElapsedTimer> launches;
    return launches;
}

// An app has many clients of the one engine. Only the first to find it gone starts another.
bool claimLaunch(const QString& socketPath) {
    const QMutexLocker lock(&launchMutex);
    QElapsedTimer& launch = pendingLaunches()[socketPath];
    if (launch.isValid() && launch.elapsed() < relaunchAfterMs)
        return false;
    launch.start();
    return true;
}

void forgetLaunch(const QString& socketPath) {
    const QMutexLocker lock(&launchMutex);
    pendingLaunches().remove(socketPath);
}

} // namespace

DaemonClient::DaemonClient(QObject* parent)
    : QObject(parent), socketPath_(defaultSocketPath()), tokenPath_(defaultTokenPath()),
      statePath_(defaultStatePath()),
      clientId_(
          QStringLiteral("desktop-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces))) {
    initialiseTimers();
    QTimer::singleShot(0, this, &DaemonClient::connectToDaemon);
}

QLocalSocket* DaemonClient::newSocket() {
    auto* socket = new QLocalSocket(this);
    connect(socket, &QLocalSocket::connected, this, [this, socket] {
        if (socket == socket_.data())
            authenticate();
    });
    connect(socket, &QLocalSocket::errorOccurred, this,
            [this, socket](QLocalSocket::LocalSocketError error) {
                if (socket != socket_.data())
                    return;
                if (error == QLocalSocket::ServerNotFoundError ||
                    error == QLocalSocket::ConnectionRefusedError)
                    launchDaemon();
                scheduleReconnect();
            });
    attachSocket(socket);
    return socket;
}

DaemonClient::DaemonClient(CredentialSource credential, QObject* parent)
    : QObject(parent), credential_(std::move(credential)), adopted_(true),
      clientId_(
          QStringLiteral("desktop-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces))) {
    initialiseTimers();
}

void DaemonClient::initialiseTimers() {
    clockNow_ = sleepClockNow;
    reconnectTimer_.setSingleShot(true);
    connect(&reconnectTimer_, &QTimer::timeout, this, &DaemonClient::connectToDaemon);
    stableTimer_.setSingleShot(true);
    stableTimer_.setInterval(stableConnectionMs);
    connect(&stableTimer_, &QTimer::timeout, this, [this] { reconnectAttempt_ = 0; });
}

void DaemonClient::adoptConnection(QLocalSocket* socket) {
    if (!adopted_ || socket == socket_.data())
        return;
    if (socket_) {
        // The route replaced its connection: end the old one as a disconnect would.
        QObject::disconnect(socket_, nullptr, this, nullptr);
        socket_.clear();
        handleDisconnected();
    }
    if (!socket || socket->state() != QLocalSocket::ConnectedState)
        return;
    attachSocket(socket);
    if (!identityRejected_)
        authenticate();
}

void DaemonClient::attachSocket(QLocalSocket* socket) {
    socket_ = socket;
    // Another daemon may answer now, with a clock of its own.
    daemonClock_ = {};
    askingClock_ = false;
    // Keep transport backpressure active even while application dispatch is paused.
    socket->setReadBufferSize(maximumFrameBytes + 4);
    connect(socket, &QLocalSocket::readyRead, this, &DaemonClient::readFrames);
    connect(socket, &QLocalSocket::disconnected, this, [this, socket] {
        if (socket != socket_.data())
            return;
        if (adopted_) {
            QObject::disconnect(socket, nullptr, this, nullptr);
            socket_.clear();
        }
        handleDisconnected();
    });
}

void DaemonClient::abortConnection() {
    if (socket_)
        socket_->abort();
}

void DaemonClient::handleDisconnected() {
    {
        const bool wasReady = ready_;
        stableTimer_.stop();
        // Taken before anyone is told: a call made in answer connects at once, and its
        // daemon.hello must not be dropped with the calls of the old connection.
        auto lost = std::exchange(pending_, {});
        const auto lostTerminal = std::exchange(pendingTerminal_, {});
        setReady(false);
        buffer_.clear();
        expectedSize_ = 0;
        for (const QueuedCall& call : lostTerminal)
            if (call.callback)
                call.callback({}, notConnectedReason());
        QList<QueuedCall> interrupted;
        for (QueuedCall& call : lost) {
            if (call.type.startsWith(QStringLiteral("storage."))) {
                if (call.callback)
                    call.callback(
                        {},
                        QStringLiteral(
                            "FaifoEngine disconnected. Reload storage settings before retrying."));
            } else if (call.type.startsWith(QStringLiteral("provider.claude.credentials."))) {
                if (call.callback)
                    call.callback(
                        {},
                        QStringLiteral("FaifoEngine disconnected. Check the saved credential state "
                                       "before retrying."));
            } else if (replaysAfterDisconnect(call.type)) {
                interrupted.append(std::move(call));
            } else if (call.type != QStringLiteral("daemon.hello") &&
                       call.type != QStringLiteral("daemon.prepare_upgrade") && call.callback) {
                call.callback({}, QStringLiteral("FaifoEngine disconnected before confirming the "
                                                 "request. Check its result before retrying."));
            }
        }
        std::sort(interrupted.begin(), interrupted.end(),
                  [](const QueuedCall& left, const QueuedCall& right) {
                      return left.sequence < right.sequence;
                  });
        // Calls that were sent go first, in the order they were made; then the ones waiting.
        const QList<QueuedCall> waiting = std::exchange(queued_, {});
        for (QueuedCall& call : interrupted) {
            enqueue(std::move(call));
        }
        for (QueuedCall call : waiting) {
            if (call.type.startsWith(QStringLiteral("storage."))) {
                if (call.callback)
                    call.callback(
                        {},
                        QStringLiteral(
                            "FaifoEngine disconnected. Reload storage settings before retrying."));
                continue;
            }
            if (call.type.startsWith(QStringLiteral("provider.claude.credentials."))) {
                if (call.callback)
                    call.callback(
                        {},
                        QStringLiteral("FaifoEngine disconnected. Retry the credential operation "
                                       "after reconnecting."));
                continue;
            }
            enqueue(std::move(call));
        }
        if (wasReady) {
            emit disconnected(QStringLiteral("FaifoEngine disconnected."));
        }
        scheduleReconnect();
    }
}

DaemonClient::~DaemonClient() {
    reconnectTimer_.stop();
    stableTimer_.stop();
    if (socket_) {
        QObject::disconnect(socket_, nullptr, this, nullptr);
        // An adopted connection belongs to its route, which closes it.
        if (!adopted_)
            socket_->disconnectFromServer();
    }
    pending_.clear();
    pendingTerminal_.clear();
    queued_.clear();
}

// A remote client's daemon is installed on its host; whether it runs is the route's to report.
bool DaemonClient::isAvailable() const noexcept {
    return adopted_ || !daemonExecutable().isEmpty();
}

bool DaemonClient::isReady() const noexcept { return ready_; }

void DaemonClient::setTrustedHostKeyFingerprint(const QString& fingerprint) {
    trustedHostKeyFingerprint_ = fingerprint;
    if (!std::exchange(identityRejected_, false))
        return;
    // An explicit re-trust: connect again, as a first attempt.
    reconnectAttempt_ = 0;
    connectToDaemon();
}

QString DaemonClient::identityRejectedReason() {
    return QStringLiteral("This machine's identity changed. Check it in Connections before "
                          "trusting it again.");
}

void DaemonClient::call(const QString& type, const QJsonObject& payload, const QString& sessionId,
                        const qint64 generation, ResponseCallback callback,
                        const QString& messageId) {
    if (identityRejected_) {
        if (callback)
            callback({}, identityRejectedReason());
        return;
    }
    const auto sequence = ++nextSequence_;
    if (isTerminalType(type) && (ready_ || type != QStringLiteral("pty.close"))) {
        if (ready_)
            sendCall(
                {messageId, type, payload, sessionId, generation, std::move(callback), sequence});
        else if (callback)
            callback({}, notConnectedReason());
        return;
    }
    QueuedCall call{messageId, type, payload, sessionId, generation, std::move(callback), sequence};
    const bool fileOperation =
        type.startsWith(QStringLiteral("fs.")) || type.startsWith(QStringLiteral("search."));
    const bool git = type.startsWith(QStringLiteral("git."));
    const bool updateRequest = type == QStringLiteral("daemon.stop_for_update") ||
                               type == QStringLiteral("daemon.finish_update") ||
                               type == QStringLiteral("daemon.release_update_hold");
    if (type == QStringLiteral("session.transcript_window") ||
        type == QStringLiteral("session.transcript_large_event") ||
        type == QStringLiteral("session.decision.answer") || fileOperation || git ||
        updateRequest) {
        // Include time waiting for a connection or a slot, and keep the deadline across reconnects.
        const int timeoutMs =
            type == QStringLiteral("session.decision.answer") ? decisionReplyTimeoutMs
            : type == QStringLiteral("git.worktree.add")      ? worktreeRequestTimeoutMs
            : git                                             ? gitRequestTimeoutMs
            : fileOperation                                   ? fileRequestTimeoutMs
            : updateRequest                                   ? updateRequestTimeoutMs_
                                                              : transcriptRequestTimeoutMs;
        // The machine is told how long this client listens for these, so that has to be exact.
        const bool told = git || changesFiles(type);
        if (told)
            call.deadline.setRemainingTime(timeoutMs);
        QTimer::singleShot(timeoutMs, told ? Qt::PreciseTimer : Qt::CoarseTimer, this,
                           [this, sequence] { expireTranscriptCall(sequence); });
    }
    enqueue(std::move(call));
    if (!ready_) {
        // A reconnect already scheduled keeps its backoff; connecting now restarts the loop.
        if (!reconnectTimer_.isActive()) {
            connectToDaemon();
        }
        return;
    }
    sendQueued();
}

void DaemonClient::expireTranscriptCall(const quint64 sequence) {
    const auto matches = [sequence](const QueuedCall& call) { return call.sequence == sequence; };
    ResponseCallback callback;
    QString type;
    const auto inFlight = std::find_if(pending_.begin(), pending_.end(), matches);
    if (inFlight != pending_.end()) {
        type = inFlight->type;
        callback = std::move(inFlight->callback);
        pending_.erase(inFlight);
        sendQueued();
    } else {
        const auto waiting = std::find_if(queued_.begin(), queued_.end(), matches);
        if (waiting == queued_.end())
            return;
        type = waiting->type;
        callback = std::move(waiting->callback);
        queued_.erase(waiting);
    }
    if (callback)
        callback({}, type == "session.decision.answer"
                         ? QStringLiteral("No reply confirmation. Retry the same action.")
                     : type.startsWith(QStringLiteral("daemon."))
                         ? QStringLiteral("FaifoEngine did not answer in time.")
                     : type.startsWith(QStringLiteral("git.")) ? gitNotAnsweredReason()
                     : type.startsWith(QStringLiteral("search."))
                         ? QStringLiteral("The machine did not answer in time. Search again.")
                     : type.startsWith(QStringLiteral("fs."))
                         ? QStringLiteral("The machine did not answer in time. Check the file "
                                          "there before you try again.")
                         : QStringLiteral("History loading timed out. Please retry."));
}

void DaemonClient::enqueue(QueuedCall call) {
    if (mergesWhileQueued(call.type)) {
        for (QueuedCall& waiting : queued_) {
            if (waiting.type == call.type && waiting.sessionId == call.sessionId &&
                waiting.generation == call.generation && waiting.payload == call.payload) {
                waiting.callback = [first = std::move(waiting.callback),
                                    second = std::move(call.callback)](const QJsonObject& result,
                                                                       const QString& error) {
                    if (first) {
                        first(result, error);
                    }
                    if (second) {
                        second(result, error);
                    }
                };
                return;
            }
        }
    }
    queued_.append(std::move(call));
}

void DaemonClient::sendQueued() {
    for (qsizetype next = 0;
         ready_ && pending_.size() < maximumCallsInFlight && next < queued_.size();) {
        const QueuedCall& call = queued_.at(next);
        // Its timer is due and reports the failure. Sent now, the command could still run.
        if (call.deadline.hasExpired() || waitsForClock(call.type))
            ++next;
        else
            sendCall(queued_.takeAt(next));
    }
}

bool DaemonClient::waitsForClock(const QString& type) {
    const QString feature = sentClockFeature(type);
    if (feature.isEmpty() || !hasFeature(feature))
        return false;
    if (!askingClock_ && daemonClock_.refreshDue(clockNow_())) {
        askingClock_ = true;
        QueuedCall request;
        request.type = clockRequest;
        sendCall(std::move(request));
    }
    return askingClock_;
}

QString DaemonClient::defaultSocketPath() { return DaemonPaths::socket(); }
QString DaemonClient::defaultStatePath() { return DaemonPaths::state(); }
QString DaemonClient::defaultTokenPath() { return DaemonPaths::token(); }

void DaemonClient::connectToDaemon() {
    // An adopted connection is opened, and reopened, by its route (adoptConnection()).
    if (adopted_ || identityRejected_ || ready_ ||
        (socket_ && (socket_->state() == QLocalSocket::ConnectedState ||
                     socket_->state() == QLocalSocket::ConnectingState))) {
        return;
    }
    // Every attempt uses a new socket. Reusing a named-pipe socket after abort() was seen on
    // Windows to connect without ever delivering a reply (AgentMessagingTest); a new object has
    // no such history. The old one is cut off from this client first, so none of its signals
    // reach it, and is deleted when control returns to the event loop.
    if (socket_) {
        QLocalSocket* previous = socket_.data();
        QObject::disconnect(previous, nullptr, this, nullptr);
        socket_.clear();
        previous->abort();
        previous->deleteLater();
    }
    newSocket()->connectToServer(socketPath_);
}

void DaemonClient::scheduleReconnect() {
    if (adopted_ || identityRejected_ || reconnectTimer_.isActive() || ready_) {
        return;
    }
    const int exponent = qMin(reconnectAttempt_++, 6);
    const int base = qMin(100 * (1 << exponent), 5000);
    const int jitter = QRandomGenerator::global()->bounded(qMax(1, base / 3));
    reconnectTimer_.start(base + jitter);
}

QString DaemonClient::daemonLogPath() {
    const QString directory = QDir(DaemonPaths::dataDirectory()).filePath(QStringLiteral("logs"));
    if (!QDir().mkpath(directory))
        return {};
    const QString path = QDir(directory).filePath(QStringLiteral("daemon.log"));
    // One previous log is kept; a daemon that runs for weeks must not fill the disk.
    constexpr qint64 maximumLogBytes = 8 * 1024 * 1024;
    if (QFileInfo(path).size() > maximumLogBytes) {
        const QString previous = path + QStringLiteral(".1");
        QFile::remove(previous);
        QFile::rename(path, previous);
    }
    QFile file(path);
    if (!file.open(QIODevice::Append))
        return {};
    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    return path;
}

void DaemonClient::setLaunchSuspended(const bool suspended) { launchSuspended = suspended; }

void DaemonClient::launchDaemon() {
    if (launchSuspended)
        return;
    if (adopted_ || qEnvironmentVariableIsSet("FAIFOCODE_DISABLE_DAEMON_AUTOSTART")) {
        return;
    }
    const QString executable = daemonExecutable();
    if (executable.isEmpty() || !claimLaunch(socketPath_)) {
        return;
    }
    QProcess process;
    process.setProgram(executable);
    process.setArguments({QStringLiteral("--socket"), socketPath_, QStringLiteral("--state"),
                          statePath_, QStringLiteral("--token-file"), tokenPath_});
    // The daemon's own log lines (build, relay, command lifecycle; never conversation text)
    // are the only record of what it did while the phone was waiting.
    const QString log = daemonLogPath();
    process.setStandardOutputFile(log.isEmpty() ? QProcess::nullDevice() : log, QIODevice::Append);
    process.setStandardErrorFile(log.isEmpty() ? QProcess::nullDevice() : log, QIODevice::Append);
    if (!process.startDetached())
        forgetLaunch(socketPath_);
}

void DaemonClient::authenticate() {
    // Before any credential leaves this process (Windows pipe names are machine-wide).
    if (!serverRunsAsCurrentUser(socket_)) {
        abortConnection();
        scheduleReconnect();
        return;
    }
    const QByteArray token = adopted_ ? (credential_ ? credential_() : QByteArray{})
                                      : readLocalDaemonCredential(tokenPath_);
    if (token.isEmpty()) {
        abortConnection();
        scheduleReconnect();
        return;
    }
    QJsonObject helloPayload{
        {QStringLiteral("token"), QString::fromUtf8(token)},
        {QStringLiteral("client_id"), clientId_},
        {QStringLiteral("protocol_minor"), supportedProtocolMinor},
        {QStringLiteral("transcript_activity_groups"), activityGroupsEnabled_}};
    if (repositoryControlsEnabled_)
        helloPayload.insert(QStringLiteral("local_repository_scope"), true);
    QueuedCall hello{
        {},
        QStringLiteral("daemon.hello"),
        helloPayload,
        {},
        -1,
        [this](const QJsonObject& result, const QString& error) {
            if (!error.isEmpty() || !result.value(QStringLiteral("ok")).toBool()) {
                abortConnection();
                scheduleReconnect();
                return;
            }
            stableTimer_.start();
            protocolMinor_ = std::min(supportedProtocolMinor,
                                      result.value(QStringLiteral("protocol_minor")).toInt(0));
            capabilities_.clear();
            for (const QJsonValue& value : result.value(QStringLiteral("capabilities")).toArray())
                if (value.isString())
                    capabilities_.append(value.toString());
            features_.clear();
            for (const QJsonValue& value : result.value(QStringLiteral("features")).toArray())
                features_.append(value.toString());
            hostKeyFingerprint_ = result.value(QStringLiteral("host_key_fingerprint")).toString();
            hostTimeZone_ = result.value(QStringLiteral("time_zone")).toString();
            if (trustedHostKeyFingerprint_.isEmpty() && hostIdentityRequired_)
                trustedHostKeyFingerprint_ = hostKeyFingerprint_;
            if ((hostIdentityRequired_ && hostKeyFingerprint_.isEmpty()) ||
                (!trustedHostKeyFingerprint_.isEmpty() &&
                 hostKeyFingerprint_ != trustedHostKeyFingerprint_)) {
                // Fail closed before anything queued reaches a machine we did not trust.
                identityRejected_ = true;
                reconnectTimer_.stop();
                failPending(identityRejectedReason());
                emit hostIdentityRejected(hostKeyFingerprint_);
                abortConnection();
                return;
            }
            const QString daemonVersion = result.value(QStringLiteral("daemon_version")).toString();
            const QVersionNumber running = QVersionNumber::fromString(daemonVersion);
            const QVersionNumber bundled =
                QVersionNumber::fromString(QStringLiteral(FAIFOCODE_PRODUCT_VERSION));
            // A remote daemon is the host's own install; only This Mac's is replaced.
            if (FAIFOCODE_AUTO_UPGRADE_DAEMON && !adopted_ && !replacementAttempted_ &&
                !running.isNull() && !bundled.isNull() &&
                QVersionNumber::compare(running, bundled) < 0) {
                replaceIdleDaemon(daemonVersion);
                return;
            }
            finishAuthentication();
        }};
    sendCall(std::move(hello));
}

void DaemonClient::finishAuthentication() {
    if (!adopted_)
        forgetLaunch(socketPath_);
    setReady(true);
    sendQueued();
}

void DaemonClient::replaceIdleDaemon(const QString& daemonVersion) {
    replacementAttempted_ = true;
    QueuedCall request{
        {},
        QStringLiteral("daemon.prepare_upgrade"),
        {{QStringLiteral("current_version"), daemonVersion},
         {QStringLiteral("replacement_version"), QStringLiteral(FAIFOCODE_PRODUCT_VERSION)}},
        {},
        -1,
        [this](const QJsonObject& result, const QString& error) {
            if (!error.isEmpty() || !result.value(QStringLiteral("ok")).toBool()) {
                // Never terminate a daemon that owns an active turn. The exact
                // protocol-version check performed during hello makes it safe for
                // the new Desktop to keep using the previous helper until idle.
                finishAuthentication();
            }
        }};
    sendCall(std::move(request));
}

void DaemonClient::sendCall(QueuedCall call) {
    if (call.messageId.isEmpty()) {
        call.messageId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    }
    const QString messageId = call.messageId;
    QJsonObject payload = call.payload;
    if (!call.deadline.isForever())
        payload.insert(QStringLiteral("timeout_ms"), call.deadline.remainingTime());
    call.sentAt = clockNow_();
    if (const QString feature = sentClockFeature(call.type);
        !feature.isEmpty() && hasFeature(feature))
        if (const auto theirs = daemonClock_.at(call.sentAt))
            payload.insert(QStringLiteral("sent_clock_ms"), qint64(theirs->count()));
    QJsonObject envelope{
        {QStringLiteral("protocol_version"), protocolVersion},
        {QStringLiteral("message_id"), messageId},
        {QStringLiteral("message_type"), call.type},
        {QStringLiteral("sent_at"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
        {QStringLiteral("payload"), payload}};
    if (!call.sessionId.isEmpty()) {
        envelope.insert(QStringLiteral("session_id"), call.sessionId);
    }
    if (call.generation >= 0) {
        envelope.insert(QStringLiteral("session_generation"), call.generation);
    }
    auto& waiting = isTerminalType(call.type) ? pendingTerminal_ : pending_;
    waiting.insert(messageId, std::move(call));
    sendEnvelope(envelope);
}

void DaemonClient::sendEnvelope(const QJsonObject& envelope) {
    const QByteArray frame = encodeFrame(envelope);
    if (!socket_ || frame.size() > maximumFrameBytes + 4 ||
        socket_->state() != QLocalSocket::ConnectedState) {
        abortConnection();
        return;
    }
    socket_->write(frame);
}

void DaemonClient::readFrames() {
    if (!socket_)
        return;
    buffer_.append(socket_->readAll());
    while (true) {
        if (expectedSize_ == 0) {
            if (buffer_.size() < 4) {
                return;
            }
            expectedSize_ = (static_cast<quint32>(static_cast<uchar>(buffer_[0])) << 24U) |
                            (static_cast<quint32>(static_cast<uchar>(buffer_[1])) << 16U) |
                            (static_cast<quint32>(static_cast<uchar>(buffer_[2])) << 8U) |
                            static_cast<quint32>(static_cast<uchar>(buffer_[3]));
            buffer_.remove(0, 4);
            if (expectedSize_ == 0 || expectedSize_ > maximumFrameBytes) {
                abortConnection();
                return;
            }
        }
        if (buffer_.size() < static_cast<qsizetype>(expectedSize_)) {
            return;
        }
        const QByteArray frame = buffer_.left(static_cast<qsizetype>(expectedSize_));
        buffer_.remove(0, static_cast<qsizetype>(expectedSize_));
        expectedSize_ = 0;
        consumeFrame(frame);
    }
}

void DaemonClient::consumeFrame(const QByteArray& frame) {
    const QJsonDocument document = QJsonDocument::fromJson(frame);
    if (!document.isObject()) {
        abortConnection();
        return;
    }
    const QJsonObject envelope = document.object();
    if (envelope.value(QStringLiteral("message_type")).toString() ==
        QStringLiteral("session.event")) {
        emit eventReceived(envelope);
        return;
    }
    if (const QString type = envelope.value(QStringLiteral("message_type")).toString();
        isTerminalType(type) && !envelope.contains(QStringLiteral("correlation_id"))) {
        emit terminalEventReceived(type, envelope.value(QStringLiteral("payload")).toObject());
        return;
    }
    if (const QString type = envelope.value(QStringLiteral("message_type")).toString();
        type.startsWith(QStringLiteral("team.")) &&
        !envelope.contains(QStringLiteral("correlation_id"))) {
        emit teamEventReceived(type, envelope.value(QStringLiteral("payload")).toObject());
        return;
    }
    if (const QString type = envelope.value(QStringLiteral("message_type")).toString();
        type.startsWith(QStringLiteral("schedule.")) &&
        !envelope.contains(QStringLiteral("correlation_id"))) {
        emit scheduleEventReceived(type, envelope.value(QStringLiteral("payload")).toObject());
        return;
    }
    if (const QString type = envelope.value(QStringLiteral("message_type")).toString();
        isNotice(type) && !envelope.contains(QStringLiteral("correlation_id"))) {
        emit noticeReceived(type, envelope.value(QStringLiteral("payload")).toObject());
        return;
    }
    const QString correlationId = envelope.value(QStringLiteral("correlation_id")).toString();
    const bool terminal = pendingTerminal_.contains(correlationId);
    const QueuedCall call =
        terminal ? pendingTerminal_.take(correlationId) : pending_.take(correlationId);
    // Not for a call this client gave up on: when it was sent is no longer known.
    if (const QJsonValue theirs = envelope.value(QStringLiteral("clock_ms"));
        theirs.isDouble() && !call.type.isEmpty())
        daemonClock_.answered(call.sentAt, clockNow_(),
                              std::chrono::milliseconds(theirs.toInteger()));
    if (call.type == clockRequest) {
        askingClock_ = false;
        daemonClock_.refreshed(clockNow_());
    }
    if (!terminal)
        sendQueued();
    if (!call.callback) {
        return;
    }
    const QJsonObject payload = envelope.value(QStringLiteral("payload")).toObject();
    if (!payload.value(QStringLiteral("ok")).toBool()) {
        call.callback(payload, payload.value(QStringLiteral("error_message"))
                                   .toString(QStringLiteral("FaifoEngine rejected the request.")));
        return;
    }
    call.callback(payload, {});
}

void DaemonClient::setReady(const bool ready) {
    if (!ready)
        capabilities_.clear();
    if (ready_ == ready) {
        return;
    }
    ready_ = ready;
    emit readyChanged(ready_);
}

void DaemonClient::failWaitingCalls(const QString& reason) {
    if (ready_)
        return;
    for (const QueuedCall& call : std::exchange(queued_, {}))
        if (call.callback)
            call.callback({}, reason);
}

void DaemonClient::failPending(const QString& reason) {
    auto callsInFlight = std::exchange(pending_, {});
    callsInFlight.insert(std::exchange(pendingTerminal_, {}));
    for (const QueuedCall& call : std::as_const(callsInFlight)) {
        if (call.callback) {
            call.callback({}, reason);
        }
    }
    const auto calls = std::exchange(queued_, {});
    for (const QueuedCall& call : calls) {
        if (call.callback) {
            call.callback({}, reason);
        }
    }
}

QString DaemonClient::daemonExecutable() {
    const QString configured = qEnvironmentVariable("FAIFOCODE_DAEMON_EXECUTABLE").trimmed();
    if (!configured.isEmpty() && QFileInfo(configured).isExecutable()) {
        return QFileInfo(configured).absoluteFilePath();
    }
    const QDir applicationDirectory(QCoreApplication::applicationDirPath());
    // Windows only treats a file with an executable suffix as executable.
#if defined(Q_OS_WIN)
    const QString name = QStringLiteral("faifoengine.exe");
#else
    const QString name = QStringLiteral("faifoengine");
#endif
    const QStringList candidates{
        applicationDirectory.filePath(name),
        applicationDirectory.filePath(QStringLiteral("../Helpers/") + name),
        applicationDirectory.filePath(QStringLiteral("../../../") + name),
        QStandardPaths::findExecutable(QStringLiteral("faifoengine"))};
    for (const QString& candidate : candidates) {
        if (!candidate.isEmpty() && QFileInfo(candidate).isExecutable()) {
            return QFileInfo(candidate).absoluteFilePath();
        }
    }
    return {};
}

bool DaemonClient::fitsFrame(const QJsonObject& payload) {
    // The envelope's own fields are a few hundred bytes.
    constexpr qsizetype envelopeBytes = 4 * 1024;
    return encodeFrame(payload).size() <= maximumFrameBytes - envelopeBytes;
}

QByteArray DaemonClient::encodeFrame(const QJsonObject& envelope) {
    const QByteArray payload = QJsonDocument(envelope).toJson(QJsonDocument::Compact);
    QByteArray frame(4, Qt::Uninitialized);
    const quint32 size = static_cast<quint32>(payload.size());
    frame[0] = static_cast<char>((size >> 24U) & 0xffU);
    frame[1] = static_cast<char>((size >> 16U) & 0xffU);
    frame[2] = static_cast<char>((size >> 8U) & 0xffU);
    frame[3] = static_cast<char>(size & 0xffU);
    frame.append(payload);
    return frame;
}

} // namespace faifocode::remote
