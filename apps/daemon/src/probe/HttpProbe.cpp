#include "HttpProbe.h"
#include <QFutureWatcher>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QtConcurrent/QtConcurrentRun>

namespace faifocode::probe {
namespace {

constexpr int kMaxResponse = 4 * 1024 * 1024;

QString phaseName(int phase) {
    static const char* const names[] = {"", "dns", "tcp", "tls", "request", "response"};
    return QString::fromLatin1(names[phase]);
}

// True when the chunked body in `body` ends with the last chunk and its trailer.
bool chunkedComplete(const QByteArray& body) {
    qsizetype at = 0;
    for (;;) {
        const auto lineEnd = body.indexOf("\r\n", at);
        if (lineEnd < 0)
            return false;
        bool ok = false;
        const auto size =
            body.mid(at, lineEnd - at).split(';').first().trimmed().toLongLong(&ok, 16);
        if (!ok || size < 0)
            return true;
        at = lineEnd + 2;
        if (size == 0) {
            const auto rest = body.mid(at);
            return rest.startsWith("\r\n") || rest.contains("\r\n\r\n");
        }
        at += size + 2;
        if (at > body.size())
            return false;
    }
}

quint32 readU32(const char* bytes) {
    return (quint32(quint8(bytes[0])) << 24) | (quint32(quint8(bytes[1])) << 16) |
           (quint32(quint8(bytes[2])) << 8) | quint32(quint8(bytes[3]));
}

QByteArray frame(quint8 type, quint8 flags, quint32 stream, const QByteArray& payload) {
    QByteArray bytes;
    const quint32 size = quint32(payload.size());
    bytes.append(char(size >> 16)).append(char(size >> 8)).append(char(size));
    bytes.append(char(type)).append(char(flags));
    bytes.append(char(stream >> 24)).append(char(stream >> 16));
    bytes.append(char(stream >> 8)).append(char(stream));
    return bytes + payload;
}

QByteArray windowIncrement(quint32 value) {
    QByteArray bytes;
    bytes.append(char(value >> 24)).append(char(value >> 16));
    bytes.append(char(value >> 8)).append(char(value));
    return bytes;
}

// An HPACK integer with an `prefix`-bit prefix, `first` holding the bits above the prefix.
QByteArray hpackInt(quint8 first, int prefix, quint32 value) {
    const quint32 limit = (1u << prefix) - 1;
    if (value < limit)
        return QByteArray(1, char(first | value));
    QByteArray bytes(1, char(first | limit));
    value -= limit;
    while (value >= 128) {
        bytes += char((value & 0x7f) | 0x80);
        value >>= 7;
    }
    return bytes + char(value);
}

// A literal header without indexing whose name is entry `nameIndex` of the HPACK static table;
// the value is sent as it is, without Huffman coding.
QByteArray literal(quint32 nameIndex, const QByteArray& value) {
    return hpackInt(0x00, 4, nameIndex) + hpackInt(0x00, 7, quint32(value.size())) + value;
}

// The status of an h2 response from the start of its header block, or 0. Handles the indexed
// static entries, and a literal :status with or without Huffman coding (digits only).
int http2Status(const QByteArray& block) {
    if (block.isEmpty())
        return 0;
    const quint8 first = quint8(block[0]);
    static const int indexed[] = {200, 204, 206, 304, 400, 404, 500};
    if (first >= 0x88 && first <= 0x8e)
        return indexed[first - 0x88];
    // Literal with incremental indexing (0x40) or without (0x00), name :status (index 8).
    if ((first == 0x48 || first == 0x08) && block.size() >= 2) {
        const quint8 head = quint8(block[1]);
        const int size = head & 0x7f;
        if (block.size() < 2 + size)
            return 0;
        const QByteArray value = block.mid(2, size);
        if (!(head & 0x80))
            return value.toInt();
        // Huffman: '0'-'2' are 5-bit codes 0-2, '3'-'9' are 6-bit codes 0x19-0x1f.
        QByteArray digits;
        quint32 bits = 0;
        int count = 0;
        for (const char byte : value)
            for (int bit = 7; bit >= 0; --bit) {
                bits = (bits << 1) | ((quint8(byte) >> bit) & 1);
                ++count;
                if (count == 5 && bits <= 2) {
                    digits.append(char('0' + bits));
                    bits = 0;
                    count = 0;
                } else if (count == 6) {
                    if (bits >= 0x19 && bits <= 0x1f)
                        digits.append(char('3' + bits - 0x19));
                    bits = 0;
                    count = 0;
                }
            }
        return digits.size() == 3 ? digits.toInt() : 0;
    }
    return 0;
}

} // namespace

HttpProbe::HttpProbe(const Options& options, QObject* parent) : QObject(parent), options_(options) {
    deadline_.setSingleShot(true);
    // Coarse timers may fire a few percent early, which would skew a timeout's duration.
    deadline_.setTimerType(Qt::PreciseTimer);
    connect(&deadline_, &QTimer::timeout, this, [this] { fail("timeout", "no answer in time"); });
}

HttpProbe::~HttpProbe() { dropSocket(); }

QString HttpProbe::authority() const {
    const int port = options_.url.port();
    return options_.url.host() + (port > 0 ? ":" + QString::number(port) : QString());
}

void HttpProbe::dropSocket() {
    if (lookup_) {
        lookup_->disconnect(this);
        lookup_->deleteLater();
        lookup_ = nullptr;
    }
    if (socket_) {
        socket_->disconnect(this);
        socket_->abort();
        socket_->deleteLater();
        socket_ = nullptr;
    }
    http2_ = http2Started_ = false;
    nextStream_ = 1;
}

void HttpProbe::close() { dropSocket(); }

void HttpProbe::markPhase(const QString& name, QElapsedTimer& since) {
    sample_.phases.insert(name, since.nsecsElapsed() / 1e6);
    since.restart();
}

void HttpProbe::run(const QString& path, int seq, Done done) {
    Q_ASSERT(!running_);
    running_ = true;
    done_ = std::move(done);
    sample_ = Sample{};
    sample_.kind = "http";
    sample_.seq = seq;
    sample_.path = path;
    sample_.at = QDateTime::currentDateTimeUtc();
    buffer_.clear();
    gotFirstByte_ = false;
    readUntilClose_ = false;
    total_.start();
    deadline_.start(options_.timeoutMs);
    const bool tls = options_.url.scheme() == "https";
    if (socket_ && options_.reuse && socket_->state() == QAbstractSocket::ConnectedState &&
        (!tls || socket_->isEncrypted())) {
        sample_.reused = true;
        sendRequest();
        return;
    }
    dropSocket();
    lookup();
}

void HttpProbe::lookup() {
    phase_ = Phase::Dns;
    phaseClock_.start();
    const QString host = options_.url.host();
    // fromName does not use Qt's lookup cache, so every sample pays for the resolver.
    lookup_ = new QFutureWatcher<QHostInfo>(this);
    connect(lookup_, &QFutureWatcherBase::finished, this, [this] {
        const QHostInfo info = lookup_->result();
        lookup_->deleteLater();
        lookup_ = nullptr;
        if (info.error() != QHostInfo::NoError || info.addresses().isEmpty()) {
            fail("dns", info.errorString());
            return;
        }
        markPhase("dns", phaseClock_);
        connectTcp(info.addresses().first());
    });
    lookup_->setFuture(QtConcurrent::run([host] { return QHostInfo::fromName(host); }));
}

void HttpProbe::connectTcp(const QHostAddress& address) {
    phase_ = Phase::Tcp;
    const bool tls = options_.url.scheme() == "https";
    socket_ = new QSslSocket(this);
    if (tls) {
        auto config = QSslConfiguration::defaultConfiguration();
        config.setAllowedNextProtocols(options_.http2 ? QList<QByteArray>{"h2", "http/1.1"}
                                                      : QList<QByteArray>{"http/1.1"});
        if (options_.insecure)
            config.setPeerVerifyMode(QSslSocket::VerifyNone);
        socket_->setSslConfiguration(config);
        socket_->setPeerVerifyName(options_.url.host());
    }
    connect(socket_, &QAbstractSocket::errorOccurred, this,
            [this](QAbstractSocket::SocketError error) {
                // A close after the whole response is not an error; the one while a response
                // is awaited is.
                if (running_)
                    fail(errorKindOf(error), socket_ ? socket_->errorString() : QString());
            });
    connect(socket_, &QAbstractSocket::connected, this, [this, tls] {
        markPhase("tcp", phaseClock_);
        if (!tls) {
            sendRequest();
            return;
        }
        phase_ = Phase::Tls;
        socket_->startClientEncryption();
    });
    connect(socket_, &QSslSocket::encrypted, this, [this] {
        markPhase("tls", phaseClock_);
        http2_ = socket_->sslConfiguration().nextNegotiatedProtocol() == "h2";
        sendRequest();
    });
    connect(socket_, &QIODevice::readyRead, this, &HttpProbe::readyRead);
    connect(socket_, &QAbstractSocket::disconnected, this, [this] {
        if (!running_)
            return;
        if (readUntilClose_ && !http2_) {
            sample_.phases.insert("total", total_.nsecsElapsed() / 1e6);
            keepOpen_ = false;
            finish();
        } else
            fail("reset", "the connection closed before the response was complete");
    });
    socket_->connectToHost(address, quint16(options_.url.port(tls ? 443 : 80)));
}

void HttpProbe::sendRequest() {
    phase_ = Phase::Request;
    sample_.httpVersion = http2_ ? "h2" : "HTTP/1.1";
    requestClock_.start();
    const QString path = requestPath(options_, sample_.path);
    if (http2_) {
        sendHttp2Request();
        return;
    }
    const QByteArray request = "GET " + path.toLatin1() +
                               " HTTP/1.1\r\nHost: " + authority().toLatin1() +
                               "\r\nUser-Agent: faifoctl-probe/1\r\nAccept: */*\r\nConnection: " +
                               (options_.reuse ? "keep-alive" : "close") + "\r\n\r\n";
    socket_->write(request);
    phase_ = Phase::Response;
}

void HttpProbe::sendHttp2Request() {
    QByteArray out;
    if (!http2Started_) {
        http2Started_ = true;
        // Announce large flow-control windows: the defaults are 64 KiB, which a reused
        // connection would exhaust after a few responses (RFC 9113 section 6.9.2).
        QByteArray settings;
        settings += QByteArray("\x00\x04", 2) + windowIncrement(1u << 24); // INITIAL_WINDOW_SIZE
        out = QByteArray("PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n") + frame(4, 0, 0, settings) +
              frame(8, 0, 0, windowIncrement(0x7fff0000u));
    }
    stream_ = nextStream_;
    nextStream_ += 2;
    QByteArray block;
    block += char(0x82); // :method GET
    block += char(0x87); // :scheme https
    block += literal(4, requestPath(options_, sample_.path).toLatin1());
    block += literal(1, authority().toLatin1());
    block += literal(58, "faifoctl-probe/1"); // user-agent
    out += frame(1, 0x4 | 0x1, stream_, block);
    socket_->write(out);
    phase_ = Phase::Response;
}

void HttpProbe::readyRead() {
    if (!running_ || !socket_)
        return;
    buffer_ += socket_->readAll();
    if (buffer_.size() > kMaxResponse) {
        fail("protocol", "the response is larger than 4 MiB");
        return;
    }
    if (http2_)
        parseHttp2();
    else
        parseHttp1();
}

void HttpProbe::parseHttp1() {
    if (!gotFirstByte_ && !buffer_.isEmpty()) {
        gotFirstByte_ = true;
        sample_.phases.insert("ttfb", requestClock_.nsecsElapsed() / 1e6);
    }
    const auto headerEnd = buffer_.indexOf("\r\n\r\n");
    if (headerEnd < 0)
        return;
    const auto lines = buffer_.left(headerEnd).split('\n');
    const auto status = lines.first().trimmed().split(' ');
    if (status.size() < 2 || !status[0].startsWith("HTTP/")) {
        fail("protocol", "not an HTTP response");
        return;
    }
    sample_.status = status[1].toInt();
    sample_.httpVersion = QString::fromLatin1(status[0]);
    qint64 length = -1;
    bool chunked = false;
    keepOpen_ = status[0] == "HTTP/1.1";
    for (const auto& line : lines.mid(1)) {
        const auto colon = line.indexOf(':');
        if (colon < 0)
            continue;
        const auto name = line.left(colon).trimmed().toLower();
        const auto value = line.mid(colon + 1).trimmed().toLower();
        if (name == "content-length")
            length = value.toLongLong();
        else if (name == "transfer-encoding" && value.contains("chunked"))
            chunked = true;
        else if (name == "connection" && value.contains("close"))
            keepOpen_ = false;
    }
    const QByteArray body = buffer_.mid(headerEnd + 4);
    const bool noBody = sample_.status == 204 || sample_.status == 304 || sample_.status / 100 == 1;
    bool complete = noBody;
    if (!noBody && chunked)
        complete = chunkedComplete(body);
    else if (!noBody && length >= 0)
        complete = body.size() >= length;
    else if (!noBody) {
        readUntilClose_ = true;
        keepOpen_ = false;
    }
    if (complete) {
        sample_.phases.insert("total", total_.nsecsElapsed() / 1e6);
        finish();
    }
}

void HttpProbe::parseHttp2() {
    for (;;) {
        if (buffer_.size() < 9)
            return;
        const quint32 size = (quint32(quint8(buffer_[0])) << 16) |
                             (quint32(quint8(buffer_[1])) << 8) | quint32(quint8(buffer_[2]));
        if (buffer_.size() < qsizetype(9 + size))
            return;
        const quint8 type = quint8(buffer_[3]);
        const quint8 flags = quint8(buffer_[4]);
        const quint32 stream = readU32(buffer_.constData() + 5) & 0x7fffffff;
        QByteArray payload = buffer_.mid(9, size);
        buffer_.remove(0, int(9 + size));
        if (type == 4 && !(flags & 0x1)) // SETTINGS: acknowledge
            socket_->write(frame(4, 0x1, 0, {}));
        else if (type == 6 && !(flags & 0x1)) // PING: answer
            socket_->write(frame(6, 0x1, 0, payload));
        else if (type == 7) { // GOAWAY
            keepOpen_ = false;
            fail("reset", "the server sent GOAWAY");
            return;
        } else if (stream == stream_ && type == 3) {
            fail("reset", "the server reset the stream");
            return;
        } else if (stream == stream_ && (type == 1 || type == 0)) {
            if (type == 0 && size > 0) { // give the consumed DATA bytes back to the server
                socket_->write(frame(8, 0, 0, windowIncrement(size)) +
                               frame(8, 0, stream, windowIncrement(size)));
            }
            if (type == 1) {
                if (!gotFirstByte_) {
                    gotFirstByte_ = true;
                    sample_.phases.insert("ttfb", requestClock_.nsecsElapsed() / 1e6);
                }
                if (flags & 0x8) // padded
                    payload = payload.mid(1, payload.size() - 1 - quint8(payload[0]));
                if (flags & 0x20) // priority
                    payload.remove(0, 5);
                if (sample_.status == 0)
                    sample_.status = http2Status(payload);
            }
            if (flags & 0x1) { // END_STREAM
                keepOpen_ = true;
                sample_.phases.insert("total", total_.nsecsElapsed() / 1e6);
                finish();
                return;
            }
        }
    }
}

void HttpProbe::fail(const QString& error, const QString& detail) {
    if (!running_)
        return;
    sample_.error = error;
    sample_.errorPhase = phaseName(int(phase_));
    sample_.detail = detail;
    sample_.phases.insert("total", total_.nsecsElapsed() / 1e6);
    keepOpen_ = false;
    finish();
}

void HttpProbe::finish() {
    if (!running_)
        return;
    running_ = false;
    deadline_.stop();
    phase_ = Phase::Idle;
    if (!options_.reuse || !keepOpen_ || !sample_.error.isEmpty())
        dropSocket();
    auto done = std::move(done_);
    done_ = nullptr;
    done(sample_);
}

} // namespace faifocode::probe
