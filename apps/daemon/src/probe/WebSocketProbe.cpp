#include "WebSocketProbe.h"
#include <QNetworkRequest>
#include <QWebSocket>

namespace faifocode::probe {

WebSocketProbe::WebSocketProbe(const Options& options, QObject* parent)
    : QObject(parent), options_(options) {
    for (QTimer* timer : {&deadline_, &pingDeadline_, &openDeadline_, &retry_})
        timer->setSingleShot(true);
    for (QTimer* timer : {&deadline_, &pingTimer_, &pingDeadline_, &openDeadline_, &retry_})
        timer->setTimerType(Qt::PreciseTimer);
    connect(&deadline_, &QTimer::timeout, this, &WebSocketProbe::stop);
    connect(&pingTimer_, &QTimer::timeout, this, &WebSocketProbe::ping);
    connect(&pingDeadline_, &QTimer::timeout, this, [this] {
        // The pong did not come: a lost measurement, not yet a drop.
        pingOutstanding_ = false;
        Sample lost;
        lost.kind = "ws_ping";
        lost.at = pingAt_;
        lost.error = "timeout";
        lost.errorPhase = "response";
        lost.detail = "no pong in time";
        emitSample(lost);
        measured();
    });
    connect(&openDeadline_, &QTimer::timeout, this,
            [this] { openFailed("timeout", "no upgrade in time"); });
    connect(&retry_, &QTimer::timeout, this, &WebSocketProbe::open);
}

WebSocketProbe::~WebSocketProbe() {
    if (socket_) {
        socket_->disconnect(this);
        socket_->abort();
    }
}

void WebSocketProbe::start() {
    run_.start();
    if (options_.durationMs > 0)
        deadline_.start(int(options_.durationMs));
    open();
}

void WebSocketProbe::emitSample(Sample sample) {
    sample.seq = seq_++;
    emit this->sample(sample);
}

void WebSocketProbe::open() {
    if (stopped_)
        return;
    socket_ = std::make_unique<QWebSocket>();
    QWebSocket* socket = socket_.get();
    connect(socket, &QWebSocket::connected, this, &WebSocketProbe::connected);
    connect(socket, &QWebSocket::disconnected, this, &WebSocketProbe::disconnected);
    connect(socket, &QWebSocket::pong, this, &WebSocketProbe::pong);
    connect(socket, &QWebSocket::errorOccurred, this, [this](QAbstractSocket::SocketError error) {
        // After the upgrade the drop is reported by disconnected(), with the close code.
        if (!isOpen_)
            openFailed(errorKindOf(error), socket_ ? socket_->errorString() : QString());
    });
    connect(socket, &QWebSocket::sslErrors, this, [this](const QList<QSslError>&) {
        if (options_.insecure && socket_)
            socket_->ignoreSslErrors();
    });
    QUrl url = options_.url;
    url.setScheme(options_.url.scheme() == "https" ? "wss" : "ws");
    url.setPath(requestPath(options_, options_.paths.first()));
    QNetworkRequest request(url);
    request.setRawHeader("Authorization", "Bearer " + options_.token);
    openAt_ = QDateTime::currentDateTimeUtc();
    openClock_.start();
    openDeadline_.start(options_.timeoutMs);
    socket->open(request);
}

void WebSocketProbe::connected() {
    openDeadline_.stop();
    isOpen_ = true;
    heldClock_.start();
    Sample sample;
    sample.kind = "ws_open";
    sample.at = openAt_;
    sample.phases.insert("upgrade", openClock_.nsecsElapsed() / 1e6);
    sample.reconnects = opens_++;
    emitSample(sample);
    if (!options_.idle)
        pingTimer_.start(options_.intervalMs);
}

void WebSocketProbe::openFailed(const QString& error, const QString& detail) {
    if (stopped_ || isOpen_)
        return;
    openDeadline_.stop();
    if (socket_) {
        socket_->disconnect(this);
        socket_->abort();
        socket_->deleteLater();
        socket_.release();
    }
    Sample sample;
    sample.kind = "ws_open";
    sample.at = openAt_;
    sample.reconnects = opens_;
    sample.error = error;
    sample.errorPhase = "upgrade";
    sample.detail = detail;
    sample.phases.insert("upgrade", openClock_.nsecsElapsed() / 1e6);
    emitSample(sample);
    measured();
    retryLater();
}

void WebSocketProbe::disconnected() {
    if (stopped_ || !isOpen_)
        return;
    isOpen_ = false;
    pingTimer_.stop();
    pingDeadline_.stop();
    pingOutstanding_ = false;
    Sample sample;
    sample.kind = "ws_drop";
    sample.at = QDateTime::currentDateTimeUtc();
    sample.closeCode = int(socket_->closeCode());
    sample.closeReason = socket_->closeReason();
    sample.heldMs = heldClock_.nsecsElapsed() / 1e6;
    emitSample(sample);
    socket_.release()->deleteLater();
    retryLater();
}

void WebSocketProbe::retryLater() {
    if (!stopped_)
        retry_.start(options_.intervalMs);
}

void WebSocketProbe::ping() {
    if (!isOpen_ || pingOutstanding_ || stopped_)
        return;
    pingOutstanding_ = true;
    pingAt_ = QDateTime::currentDateTimeUtc();
    pingClock_.start();
    pingDeadline_.start(options_.timeoutMs);
    socket_->ping();
}

void WebSocketProbe::pong() {
    if (!pingOutstanding_)
        return;
    pingOutstanding_ = false;
    pingDeadline_.stop();
    Sample sample;
    sample.kind = "ws_ping";
    sample.at = pingAt_;
    sample.phases.insert("rtt", pingClock_.nsecsElapsed() / 1e6);
    emitSample(sample);
    measured();
}

void WebSocketProbe::measured() {
    ++measurements_;
    if (options_.count > 0 && measurements_ >= options_.count)
        stop();
}

void WebSocketProbe::stop() {
    if (stopped_)
        return;
    stopped_ = true;
    for (QTimer* timer : {&deadline_, &pingTimer_, &pingDeadline_, &openDeadline_, &retry_})
        timer->stop();
    if (socket_) {
        socket_->disconnect(this);
        socket_->abort();
    }
    emit finished();
}

} // namespace faifocode::probe
