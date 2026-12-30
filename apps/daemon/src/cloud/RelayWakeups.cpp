#include "cloud/RelayWakeups.h"
#include "cloud/ControlEndpoint.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaEnum>
#include <QNetworkRequest>
#include <QPointer>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QWebSocketHandshakeOptions>

#include <algorithm>
#include <utility>

namespace faifocode::daemon {
namespace {

// Protocol constant: keeps the FaifoCode name after the FaifoCode rename (ADR 0141).
const QString relayProtocol = QStringLiteral("ketplus.control.v2");
// In a row of attempts that end early, the first few are logged and then one each period.
constexpr int alwaysLoggedAttempts = 3;
constexpr qint64 logPeriodMilliseconds = 5 * 60 * 1'000;

QUrl wakeUpUrl(const QUrl& controlBaseUrl) {
    QUrl url = controlEndpoint(controlBaseUrl, QStringLiteral("/v2/relay"));
    url.setScheme(url.scheme() == QStringLiteral("http") ? QStringLiteral("ws")
                                                         : QStringLiteral("wss"));
    return url;
}

// Qt's error text can hold addresses, and the relay's close text is not ours to repeat: the log
// gets the kind of failure and the HTTP status only.
QString failure(const QWebSocket& socket) {
    static const QRegularExpression statusCode(QStringLiteral("status code: (\\d{3})"));
    if (const auto match = statusCode.match(socket.errorString()); match.hasMatch())
        return QStringLiteral("refused with HTTP status %1").arg(match.captured(1));
    const char* name =
        QMetaEnum::fromType<QAbstractSocket::SocketError>().valueToKey(int(socket.error()));
    return QString::fromLatin1(name ? name : "UnknownSocketError");
}

} // namespace

RelayWakeups::RelayWakeups(const QUrl& controlBaseUrl, CredentialSource credential, QObject* parent)
    : QObject(parent), url_(wakeUpUrl(controlBaseUrl)), credential_(std::move(credential)) {
    for (QTimer* timer : {&retryTimer_, &pongTimer_, &handshakeTimer_, &healthyTimer_})
        timer->setSingleShot(true);
    connect(&retryTimer_, &QTimer::timeout, this, &RelayWakeups::connectNow);
    connect(&pingTimer_, &QTimer::timeout, this, [this] { probe(waits_.pong); });
    connect(&pongTimer_, &QTimer::timeout, this, [this] {
        if (pongDeadlineExpired_) {
            abandon("ping unanswered");
            return;
        }
        // After an event-loop stall, Qt can run an overdue timer before reading a buffered pong.
        // Give socket notifications a turn before treating the path as dead.
        pongDeadlineExpired_ = true;
        pongTimer_.start(1);
    });
    // Without this a handshake whose path died stayed the only attempt for as long as the engine
    // ran, while heartbeats kept the machine online: offers never arrived.
    connect(&handshakeTimer_, &QTimer::timeout, this, [this] { abandon("handshake timed out"); });
    connect(&healthyTimer_, &QTimer::timeout, this, [this] {
        healthy_ = true;
        failures_ = 0;
        shortOpens_ = 0;
        if (!logged_)
            qInfo("relay socket stays open%s", qUtf8Printable(unloggedAttempts()));
        logged_ = true;
        attempts_ = 0;
    });
}

RelayWakeups::~RelayWakeups() {
    running_ = false;
    if (socket_) {
        socket_->disconnect(this);
        socket_->abort();
    }
}

void RelayWakeups::start() {
    if (running_)
        return;
    running_ = true;
    failures_ = 0;
    shortOpens_ = 0;
    attempts_ = 0;
    connectNow();
}

void RelayWakeups::stop() {
    running_ = false;
    ++generation_;
    for (QTimer* timer : {&retryTimer_, &pingTimer_, &pongTimer_, &handshakeTimer_, &healthyTimer_})
        timer->stop();
    if (socket_) {
        socket_->disconnect(this);
        socket_->abort();
        socket_->deleteLater();
        socket_ = nullptr;
    }
    if (open_) {
        open_ = false;
        logEnd(QStringLiteral("relay socket closed: stopped by the engine, open %1 ms")
                   .arg(QDateTime::currentMSecsSinceEpoch() - openedAt_),
               std::nullopt, true);
        emit openChanged(false);
    }
}

void RelayWakeups::checkNow() {
    if (!running_)
        return;
    failures_ = 0;
    shortOpens_ = 0;
    if (open_) {
        probe(waits_.probe);
        return;
    }
    retryTimer_.stop();
    if (socket_) {
        socket_->disconnect(this);
        socket_->abort();
        socket_->deleteLater();
        socket_ = nullptr;
        handshakeTimer_.stop();
    }
    connectNow();
}

void RelayWakeups::connectNow() {
    if (!running_ || socket_)
        return;
    const quint64 generation = ++generation_;
    credential_([self = QPointer<RelayWakeups>(this), generation](const QString& token) {
        if (self && self->running_ && generation == self->generation_ && !self->socket_)
            self->open(token);
    });
}

void RelayWakeups::open(const QString& token) {
    logged_ = attemptIsLogged();
    startedAt_ = QDateTime::currentMSecsSinceEpoch();
    if (token.isEmpty()) {
        const int wait = backoff(&failures_, waits_.maximumRetry);
        logEnd(QStringLiteral("relay socket not opened: no credential"), wait, false);
        scheduleRetry(wait);
        return;
    }
    auto* socket = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
    // The relay sends a few hundred bytes at most.
    socket->setMaxAllowedIncomingMessageSize(64 * 1024);
    socket_ = socket;
    openedAt_ = 0;
    healthy_ = false;
    closeFrame_ = false;
    abandoned_ = nullptr;
    connect(socket, &QWebSocket::connected, this, &RelayWakeups::opened);
    connect(socket, &QWebSocket::disconnected, this, [this, socket] { closed(socket); });
    connect(socket, &QWebSocket::aboutToClose, this, [this] { closeFrame_ = true; });
    connect(socket, &QWebSocket::errorOccurred, this, [this, socket] {
        if (socket->state() == QAbstractSocket::UnconnectedState)
            closed(socket);
    });
    connect(socket, &QWebSocket::textMessageReceived, this, &RelayWakeups::received);
    connect(socket, &QWebSocket::pong, this, [this] { pongTimer_.stop(); });
    QNetworkRequest request(url_);
    request.setRawHeader("Authorization", "Bearer " + token.toUtf8());
    request.setRawHeader("X-KetPlus-Control-Version", "2");
    // ADR 0141: both names until the relay reads the new one.
    request.setRawHeader("X-FaifoCode-Control-Version", "2");
    QWebSocketHandshakeOptions options;
    options.setSubprotocols({relayProtocol});
    handshakeTimer_.start(waits_.handshake);
    socket->open(request, options);
}

void RelayWakeups::opened() {
    if (!socket_)
        return;
    handshakeTimer_.stop();
    // A relay that does not speak this protocol would never send a wake-up.
    if (socket_->subprotocol() != relayProtocol) {
        abandon("the relay does not speak this protocol");
        return;
    }
    open_ = true;
    openedAt_ = QDateTime::currentMSecsSinceEpoch();
    pingTimer_.start(waits_.ping);
    healthyTimer_.start(waits_.healthy);
    if (logged_)
        qInfo("relay socket open: handshake %lld ms, attempt %d%s", openedAt_ - startedAt_,
              attempts_, qUtf8Printable(unloggedAttempts()));
    emit openChanged(true);
}

void RelayWakeups::abandon(const char* reason) {
    if (!socket_)
        return;
    QWebSocket* socket = socket_;
    abandoned_ = reason;
    socket->abort();
    // Qt reports the end of a socket that was connecting only on some paths.
    closed(socket);
}

void RelayWakeups::probe(const int answerWithin) {
    if (!socket_ || !open_)
        return;
    // An earlier ping still waiting keeps its own deadline when that one is sooner.
    if (!pongTimer_.isActive() ||
        (!pongDeadlineExpired_ && pongTimer_.remainingTime() > answerWithin)) {
        pongDeadlineExpired_ = false;
        pongTimer_.start(answerWithin);
    }
    socket_->ping();
}

void RelayWakeups::closed(QWebSocket* socket) {
    if (socket != socket_)
        return;
    const int code = closeFrame_ ? int(socket->closeCode()) : 0;
    QString reason = abandoned_    ? QString::fromLatin1(abandoned_)
                     : closeFrame_ ? QStringLiteral("close code %1").arg(code)
                                   : failure(*socket);
    socket->disconnect(this);
    socket->deleteLater();
    socket_ = nullptr;
    for (QTimer* timer : {&pingTimer_, &pongTimer_, &handshakeTimer_, &healthyTimer_})
        timer->stop();
    const bool wasOpen = std::exchange(open_, false);
    if (wasOpen)
        emit openChanged(false);
    // Neither a listener nor the relay's verdict below may have stopped or restarted this.
    const quint64 generation = generation_;
    if (running_ && wasOpen && code == closeAuthorizationRevoked)
        emit authorizationRevoked();
    if (running_ && wasOpen && code == closeCredentialExpired)
        emit credentialExpired();
    std::optional<int> wait;
    if (running_ && generation == generation_ && !socket_) {
        // A revoked machine is not one the relay takes, however far the handshake went.
        const bool taken = wasOpen && code != closeAuthorizationRevoked;
        if (taken)
            failures_ = 0;
        wait = taken ? backoff(&shortOpens_, waits_.maximumShortOpenRetry)
                     : backoff(&failures_, waits_.maximumRetry);
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    logEnd(
        wasOpen
            ? QStringLiteral("relay socket closed: %1, open %2 ms").arg(reason).arg(now - openedAt_)
            : QStringLiteral("relay socket not opened: %1 after %2 ms")
                  .arg(reason)
                  .arg(now - startedAt_),
        wait, wasOpen && healthy_);
    if (wait)
        scheduleRetry(*wait);
}

bool RelayWakeups::send(const QJsonObject& message) {
    if (!socket_ || !open_ || socket_->bytesToWrite() > 256 * 1024)
        return false;
    const auto bytes = QJsonDocument(message).toJson(QJsonDocument::Compact);
    if (bytes.size() > 64 * 1024)
        return false;
    return socket_->sendTextMessage(QString::fromUtf8(bytes)) >= 0;
}

void RelayWakeups::received(const QString& text) {
    // Whatever arrives shows that the path works.
    pongTimer_.stop();
    const auto object = QJsonDocument::fromJson(text.toUtf8()).object();
    const QString type = object.value(QStringLiteral("type")).toString();
    if (type.startsWith("signal.") || type == "device.revoked" || type == "job.changed")
        emit message(object);
    // ready: whatever arrived before this socket was never announced.
    // resync: the relay lost its own feed for a moment and may have missed some.
    if (type == QStringLiteral("ready") || type == QStringLiteral("resync") ||
        type == QStringLiteral("commands"))
        emit wake();
}

void RelayWakeups::scheduleRetry(const int milliseconds) {
    if (running_)
        retryTimer_.start(milliseconds);
}

int RelayWakeups::backoff(int* count, const int maximum) const {
    // Spread out so that every daemon a relay restart disconnects does not return at once.
    const int exponent = std::min((*count)++, 16);
    const qint64 base = std::min<qint64>(qint64(waits_.initialRetry) << exponent, maximum);
    return int(base / 2 + QRandomGenerator::global()->bounded(base + 1));
}

bool RelayWakeups::attemptIsLogged() {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (++attempts_ > alwaysLoggedAttempts && now - loggedAt_ < logPeriodMilliseconds &&
        now >= loggedAt_) {
        ++unlogged_;
        return false;
    }
    loggedAt_ = now;
    return true;
}

QString RelayWakeups::unloggedAttempts() {
    const int count = std::exchange(unlogged_, 0);
    return count == 0 ? QString() : QStringLiteral(" (%1 attempts not logged)").arg(count);
}

void RelayWakeups::logEnd(const QString& what, const std::optional<int> retry, const bool always) {
    if (!logged_ && !always)
        return;
    const QString next = retry ? QStringLiteral("; next attempt in %1 ms").arg(*retry) : QString();
    qInfo("%s%s%s", qUtf8Printable(what), qUtf8Printable(next), qUtf8Printable(unloggedAttempts()));
}

} // namespace faifocode::daemon
