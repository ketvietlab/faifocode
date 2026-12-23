// `faifoctl probe` against loopback servers made for the test: HTTP, TLS with a self-signed
// identity, a hand-made h2 answer, and a WebSocket server that drops a connection. No real
// endpoint is contacted.
#include "ProbeCommand.h"
#include "ProbeOptions.h"
#include "ProbeRunner.h"
#include "cloud-privacy/StalledTlsRelay.h"
#ifdef Q_OS_MACOS
#include "TlsTerminator.h"
#endif
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkRequest>
#include <QSignalSpy>
#include <QSslServer>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTest>
#include <QTimer>
#include <QWebSocket>
#include <QWebSocketServer>

using namespace faifocode::probe;

namespace {

// A loopback server; `handler` sees every readyRead of every connection.
class Server : public QObject {
  public:
    using Handler = std::function<void(QTcpSocket*, QByteArray&)>;
    explicit Server(Handler handler, bool tls = false, QList<QByteArray> alpn = {})
        : handler_(std::move(handler)) {
        bool secureTransport = false;
#ifdef Q_OS_MACOS
        secureTransport = QSslSocket::activeBackend() == QStringLiteral("securetransport");
#endif
        const bool terminated = tls && secureTransport && alpn.contains("h2");
        if (tls && !terminated) {
            auto* secure = new QSslServer(this);
            auto config = QSslConfiguration::defaultConfiguration();
            const auto identity = faifocode::testing::localhostIdentity();
            config.setLocalCertificate(identity.certificate);
            config.setPrivateKey(identity.key);
            config.setPeerVerifyMode(QSslSocket::VerifyNone);
            if (!alpn.isEmpty())
                config.setAllowedNextProtocols(alpn);
            secure->setSslConfiguration(config);
            server_ = secure;
        } else
            server_ = new QTcpServer(this);
        if (!server_->listen(QHostAddress::LocalHost))
            qFatal("The test server did not listen");
        port_ = server_->serverPort();
#ifdef Q_OS_MACOS
        if (terminated)
            port_ = (new faifocode::testing::TlsTerminator(faifocode::testing::localhostIdentity(),
                                                           alpn, port_, this))
                        ->serverPort();
#endif
        connect(server_, &QTcpServer::pendingConnectionAvailable, this, [this] {
            ++connections;
            auto* socket = server_->nextPendingConnection();
            auto* buffer = new QByteArray;
            socket->setParent(this);
            connect(socket, &QObject::destroyed, [buffer] { delete buffer; });
            connect(socket, &QIODevice::readyRead, this, [this, socket, buffer] {
                *buffer += socket->readAll();
                handler_(socket, *buffer);
            });
        });
    }
    QString url(bool tls = false) const {
        return QStringLiteral("%1://127.0.0.1:%2").arg(tls ? "https" : "http").arg(port_);
    }
    int connections = 0;

  private:
    QTcpServer* server_;
    quint16 port_ = 0;
    Handler handler_;
};

// The value at a path of keys in a JSON object.
QJsonValue dig(const QJsonObject& root, const QStringList& path) {
    QJsonValue value = root;
    for (const auto& key : path)
        value = value.toObject().value(key);
    return value;
}

QByteArray ok(const char* extra = "Connection: close\r\n") {
    return QByteArray("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n") + extra + "\r\nok";
}

QByteArray frame(quint8 type, quint8 flags, quint32 stream, const QByteArray& payload) {
    QByteArray bytes;
    const quint32 size = quint32(payload.size());
    bytes.append(char(size >> 16)).append(char(size >> 8)).append(char(size));
    bytes.append(char(type)).append(char(flags));
    bytes.append(char(stream >> 24)).append(char(stream >> 16)).append(char(stream >> 8));
    bytes.append(char(stream));
    return bytes + payload;
}

Options httpOptions(const QString& url, int count) {
    Options options;
    options.url = QUrl(url);
    options.paths = {"/"};
    options.intervalMs = 50;
    options.timeoutMs = 2000;
    options.count = count;
    options.label = "test-site";
    return options;
}

// Runs a probe to its end and returns the runner's samples.
QVector<Sample> run(const Options& options, QString* outputPath = nullptr,
                    QJsonObject* summary = nullptr) {
    ProbeRunner runner(options);
    QSignalSpy finished(&runner, &ProbeRunner::finished);
    QString error;
    if (!runner.start(error))
        qFatal("%s", qPrintable(error));
    if (!finished.wait(20000))
        qFatal("The probe did not finish");
    if (summary)
        *summary = runner.summary();
    Q_UNUSED(outputPath)
    return runner.samples();
}

} // namespace

class RelayProbeTest : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() { faifocode::testing::useShippedTlsBackend(); }

    void refusesAnIntervalBelowOneSecond() {
        const auto refused = parseOptions(
            {"http", "--url", "https://relay.example.test", "--interval", "0.5", "--count", "1"});
        QVERIFY(!refused.ok);
        QVERIFY(refused.text.contains("1 second"));
        QVERIFY(parseOptions({"http", "--url", "https://relay.example.test", "--interval", "1",
                              "--count", "1"})
                    .ok);
        // The command line returns the usage code and measures nothing.
        QCOMPARE(runProbeCommand(*QCoreApplication::instance(),
                                 {"http", "--url", "https://relay.example.test", "--interval",
                                  "0.2", "--count", "1"}),
                 kExitUsage);
    }

    void needsAnEndpointAndAnEnd() {
        QVERIFY(!parseOptions({"http", "--count", "1"}).ok);
        QVERIFY(!parseOptions({"http", "--url", "https://relay.example.test"}).ok);
        QVERIFY(!parseOptions({"http", "--url", "ftp://relay.example.test", "--count", "1"}).ok);
        QVERIFY(
            !parseOptions({"http", "--url", "http://relay.example.test", "--http2", "--count", "1"})
                 .ok);
        QVERIFY(!parseOptions({"http", "--url", "https://relay.example.test", "--path", "healthz",
                               "--count", "1"})
                     .ok);
        const auto ok = parseOptions({"http", "--url", "https://relay.example.test", "--path",
                                      "/healthz", "--path", "/code/login", "--duration", "5"});
        QVERIFY(ok.ok);
        QCOMPARE(ok.options.paths, QStringList({"/healthz", "/code/login"}));
        QCOMPARE(ok.options.intervalMs, 1000);
    }

    void skipsTheWebSocketWithoutAToken() {
        qunsetenv("FAIFOCODE_PROBE_TOKEN");
        QTemporaryDir dir;
        const QString output = dir.filePath("skipped.jsonl");
        QCOMPARE(runProbeCommand(*QCoreApplication::instance(),
                                 {"ws", "--url", "https://relay.example.test", "--path", "/socket",
                                  "--count", "1", "--label", "site-a", "--output", output}),
                 kExitSkipped);
        QFile file(output);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto line = QJsonDocument::fromJson(file.readLine()).object();
        QCOMPARE(line["kind"].toString(), "skipped");
        QCOMPARE(line["reason"].toString(), "no_token");
        QCOMPARE(line["label"].toString(), "site-a");
    }

    void readsTheTokenFromAFileOrTheEnvironment() {
        auto parsed = parseOptions(
            {"ws", "--url", "https://relay.example.test", "--path", "/socket", "--count", "1"});
        QVERIFY(parsed.ok);
        QString reason;
        qunsetenv("FAIFOCODE_PROBE_TOKEN");
        QVERIFY(!loadToken(parsed.options, reason));
        qputenv("FAIFOCODE_PROBE_TOKEN", "from-environment\n");
        QVERIFY(loadToken(parsed.options, reason));
        QCOMPARE(parsed.options.token, QByteArray("from-environment"));
        qunsetenv("FAIFOCODE_PROBE_TOKEN");
        QTemporaryFile file;
        QVERIFY(file.open());
        file.write("from-file\nsecond line\n");
        file.flush();
        parsed.options.tokenFile = file.fileName();
        QVERIFY(loadToken(parsed.options, reason));
        QCOMPARE(parsed.options.token, QByteArray("from-file"));
        parsed.options.tokenFile = file.fileName() + ".missing";
        QVERIFY(!loadToken(parsed.options, reason));
        QVERIFY(!reason.contains("from-file"));
    }

    void measuresEveryPhaseOfAPlainRequest() {
        QStringList paths;
        Server server([&](QTcpSocket* socket, QByteArray& buffer) {
            if (!buffer.contains("\r\n\r\n"))
                return;
            paths << QString::fromLatin1(buffer.split(' ')[1]);
            buffer.clear();
            socket->write(ok());
            socket->disconnectFromHost();
        });
        auto options = httpOptions(server.url(), 4);
        options.paths = {"/healthz", "/code/login"};
        QTemporaryDir dir;
        options.outputPath = dir.filePath("probe.jsonl");
        QJsonObject summary;
        const auto samples = run(options, nullptr, &summary);
        QCOMPARE(samples.size(), 4);
        for (const auto& sample : samples) {
            QVERIFY2(sample.error.isEmpty(), qPrintable(sample.detail));
            QCOMPARE(sample.status, 200);
            QCOMPARE(sample.httpVersion, "HTTP/1.1");
            QVERIFY(!sample.reused);
            for (const char* phase : {"dns", "tcp", "ttfb", "total"})
                QVERIFY2(sample.phases.contains(phase), phase);
            QVERIFY(!sample.phases.contains("tls"));
            QVERIFY(sample.phases["total"] >= sample.phases["tcp"]);
        }
        QCOMPARE(paths, QStringList({"/healthz", "/code/login", "/healthz", "/code/login"}));
        QCOMPARE(server.connections, 4);
        // The file: one line per sample, then the summary, every line labelled.
        QFile file(options.outputPath);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto lines = file.readAll().trimmed().split('\n');
        QCOMPARE(lines.size(), 5);
        for (const auto& line : lines)
            QCOMPARE(QJsonDocument::fromJson(line).object()["label"].toString(), "test-site");
        const auto first = QJsonDocument::fromJson(lines[0]).object();
        QCOMPARE(first["kind"].toString(), "http");
        QVERIFY(first["tls_ms"].isNull());
        const auto last = QJsonDocument::fromJson(lines[4]).object();
        QCOMPARE(last["kind"].toString(), "summary");
        const auto total = last["groups"]["http"]["phases"]["total"].toObject();
        QCOMPARE(total["n"].toInt(), 4);
        for (const char* key : {"min_ms", "p50_ms", "p95_ms", "p99_ms", "max_ms", "jitter_ms"})
            QVERIFY2(total.contains(key), key);
        QCOMPARE(last["groups"]["http"]["error_rate"].toDouble(), 0.0);
        QVERIFY(last["by_path"].toObject().contains("/healthz"));
    }

    void measuresTheTlsHandshake() {
        Server server(
            [](QTcpSocket* socket, QByteArray& buffer) {
                if (!buffer.contains("\r\n\r\n"))
                    return;
                buffer.clear();
                socket->write(ok());
                socket->disconnectFromHost();
            },
            true, {"http/1.1"});
        auto options = httpOptions(server.url(true), 2);
        options.insecure = true;
        const auto samples = run(options);
        QCOMPARE(samples.size(), 2);
        for (const auto& sample : samples) {
            QVERIFY2(sample.error.isEmpty(), qPrintable(sample.detail));
            QVERIFY(sample.phases.contains("tls"));
            QVERIFY(sample.phases["tls"] > 0);
            QCOMPARE(sample.status, 200);
            QCOMPARE(sample.httpVersion, "HTTP/1.1");
        }
        // Without --insecure a self-signed certificate is a TLS error, not a result.
        options.insecure = false;
        options.count = 1;
        const auto refused = run(options);
        QCOMPARE(refused.first().error, "tls");
        QCOMPARE(refused.first().errorPhase, "tls");
    }

    void reusedHttp2ConnectionSurvivesMoreThanTheDefaultWindow() {
        // A server that honours flow control: 30000 body bytes per response against a
        // connection window that only grows when the client sends WINDOW_UPDATE.
        QHash<QTcpSocket*, qint64> windows;
        Server server(
            [&windows](QTcpSocket* socket, QByteArray& buffer) {
                static const QByteArray preface = "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n";
                if (buffer.startsWith(preface)) {
                    buffer.remove(0, preface.size());
                    windows[socket] = 65535;
                }
                while (buffer.size() >= 9) {
                    const int size =
                        (quint8(buffer[0]) << 16) | (quint8(buffer[1]) << 8) | quint8(buffer[2]);
                    if (buffer.size() < 9 + size)
                        return;
                    const quint8 type = quint8(buffer[3]);
                    const quint32 stream = (quint8(buffer[5]) << 24) | (quint8(buffer[6]) << 16) |
                                           (quint8(buffer[7]) << 8) | quint8(buffer[8]);
                    if (type == 8 && stream == 0 && size == 4) {
                        windows[socket] += (quint8(buffer[9]) << 24) | (quint8(buffer[10]) << 16) |
                                           (quint8(buffer[11]) << 8) | quint8(buffer[12]);
                    }
                    buffer.remove(0, 9 + size);
                    if (type != 1)
                        continue;
                    constexpr int kBody = 30000;
                    if (windows[socket] < kBody)
                        continue; // blocked by flow control: the response never arrives
                    windows[socket] -= kBody;
                    socket->write(frame(4, 0, 0, {}) +
                                  frame(1, 0x4, stream, QByteArray("\x88", 1)) +
                                  frame(0, 0, stream, QByteArray(15000, 'x')) +
                                  frame(0, 0x1, stream, QByteArray(15000, 'x')));
                }
            },
            true, {"h2", "http/1.1"});
        auto options = httpOptions(server.url(true), 6); // 180000 bytes in all
        options.insecure = true;
        options.http2 = true;
        options.reuse = true;
        const auto samples = run(options);
        QCOMPARE(samples.size(), 6);
        for (const auto& sample : samples) {
            QVERIFY2(sample.error.isEmpty(), qPrintable(sample.error + sample.detail));
            QCOMPARE(sample.status, 200);
        }
    }

    void speaksHttp2WhenTheServerSelectsIt() {
        QString negotiated;
        Server server(
            [](QTcpSocket* socket, QByteArray& buffer) {
                static const QByteArray preface = "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n";
                if (buffer.startsWith(preface))
                    buffer.remove(0, preface.size());
                while (buffer.size() >= 9) {
                    const int size =
                        (quint8(buffer[0]) << 16) | (quint8(buffer[1]) << 8) | quint8(buffer[2]);
                    if (buffer.size() < 9 + size)
                        return;
                    const quint8 type = quint8(buffer[3]);
                    const quint32 stream = (quint8(buffer[5]) << 24) | (quint8(buffer[6]) << 16) |
                                           (quint8(buffer[7]) << 8) | quint8(buffer[8]);
                    buffer.remove(0, 9 + size);
                    if (type != 1)
                        continue;
                    // SETTINGS, then :status 404 as a literal, then the body.
                    socket->write(frame(4, 0, 0, {}) +
                                  frame(1, 0x4, stream,
                                        QByteArray("\x48\x03"
                                                   "404",
                                                   5)) +
                                  frame(0, 0x1, stream, "no"));
                }
            },
            true, {"h2", "http/1.1"});
        auto options = httpOptions(server.url(true), 3);
        options.insecure = true;
        options.http2 = true;
        options.reuse = true;
        const auto samples = run(options);
        QCOMPARE(samples.size(), 3);
        for (const auto& sample : samples) {
            QVERIFY2(sample.error.isEmpty(), qPrintable(sample.detail));
            QCOMPARE(sample.httpVersion, "h2");
            QCOMPARE(sample.status, 404);
            QVERIFY(sample.phases.contains("ttfb"));
        }
        // One connection serves the three streams.
        QCOMPARE(server.connections, 1);
        QVERIFY(!samples[1].phases.contains("tls"));
    }

    void reusesTheConnectionWhenAsked() {
        Server server([](QTcpSocket* socket, QByteArray& buffer) {
            if (!buffer.contains("\r\n\r\n"))
                return;
            buffer.clear();
            socket->write(ok(""));
        });
        auto options = httpOptions(server.url(), 3);
        options.reuse = true;
        const auto samples = run(options);
        QCOMPARE(samples.size(), 3);
        QVERIFY(!samples[0].reused);
        QVERIFY(samples[0].phases.contains("tcp"));
        for (int i = 1; i < 3; ++i) {
            QVERIFY2(samples[i].error.isEmpty(), qPrintable(samples[i].detail));
            QVERIFY(samples[i].reused);
            QVERIFY(!samples[i].phases.contains("tcp"));
            QVERIFY(!samples[i].phases.contains("dns"));
            QVERIFY(samples[i].phases.contains("ttfb"));
        }
        QCOMPARE(server.connections, 1);
    }

    void recordsATimeout() {
        Server server([](QTcpSocket*, QByteArray&) {}); // reads the request, never answers
        auto options = httpOptions(server.url(), 2);
        options.timeoutMs = 300;
        QJsonObject summary;
        const auto samples = run(options, nullptr, &summary);
        QCOMPARE(samples.size(), 2);
        for (const auto& sample : samples) {
            QCOMPARE(sample.error, "timeout");
            QCOMPARE(sample.errorPhase, "response");
            QVERIFY(sample.phases["total"] >= 280);
            QVERIFY(sample.phases.contains("ttfb") == false);
        }
        QCOMPARE(dig(summary, {"groups", "http", "error_rate"}).toDouble(), 1.0);
        QCOMPARE(dig(summary, {"groups", "http", "errors_by_kind", "timeout"}).toInt(), 2);
    }

    void recordsAResetAndARefusal() {
        Server server([](QTcpSocket* socket, QByteArray&) { socket->abort(); });
        auto options = httpOptions(server.url(), 2);
        const auto reset = run(options);
        for (const auto& sample : reset)
            QCOMPARE(sample.error, "reset");
        // A port nobody listens on: bind one and release it.
        QTcpServer probe;
        QVERIFY(probe.listen(QHostAddress::LocalHost));
        const QString closed = QStringLiteral("http://127.0.0.1:%1").arg(probe.serverPort());
        probe.close();
        // Windows takes about two seconds to report a refused loopback connection, so the
        // deadline here is the probe's default rather than this file's shorter one.
        auto closedOptions = httpOptions(closed, 1);
        closedOptions.timeoutMs = Options{}.timeoutMs;
        const auto refused = run(closedOptions);
        QCOMPARE(refused.first().error, "refused");
        QCOMPARE(refused.first().errorPhase, "tcp");
    }

    void measuresTheUpgradeAndPingsAndSurvivesADrop() {
        QWebSocketServer server("probe-test", QWebSocketServer::NonSecureMode);
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QStringList authorizations;
        QStringList requestPaths;
        int accepted = 0;
        connect(&server, &QWebSocketServer::newConnection, &server, [&] {
            auto* socket = server.nextPendingConnection();
            authorizations << QString::fromLatin1(socket->request().rawHeader("Authorization"));
            requestPaths << socket->requestUrl().path();
            if (accepted++ == 0)
                QTimer::singleShot(450, socket, [socket] {
                    socket->close(QWebSocketProtocol::CloseCodeGoingAway, "restart");
                });
            connect(socket, &QWebSocket::disconnected, socket, &QObject::deleteLater);
        });
        Options options;
        options.mode = Mode::WebSocket;
        options.url = QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
        options.paths = {"/socket"};
        options.intervalMs = 100;
        options.timeoutMs = 2000;
        options.durationMs = 1600;
        options.token = "secret-token-value";
        options.label = "ws-site";
        QTemporaryDir dir;
        options.outputPath = dir.filePath("ws.jsonl");
        QJsonObject summary;
        const auto samples = run(options, nullptr, &summary);

        QCOMPARE(authorizations.size(), 2);
        QCOMPARE(authorizations[0], "Bearer secret-token-value");
        QCOMPARE(requestPaths[0], "/socket");
        int opens = 0, pings = 0, drops = 0;
        for (const auto& sample : samples) {
            if (sample.kind == "ws_open") {
                QVERIFY2(sample.error.isEmpty(), qPrintable(sample.detail));
                QVERIFY(sample.phases["upgrade"] > 0);
                QCOMPARE(sample.reconnects, opens);
                ++opens;
            } else if (sample.kind == "ws_ping") {
                QVERIFY2(sample.error.isEmpty(), qPrintable(sample.detail));
                QVERIFY(sample.phases["rtt"] > 0);
                ++pings;
            } else if (sample.kind == "ws_drop") {
                QCOMPARE(sample.closeCode, int(QWebSocketProtocol::CloseCodeGoingAway));
                QCOMPARE(sample.closeReason, "restart");
                QVERIFY(sample.heldMs >= 400);
                ++drops;
            }
        }
        QCOMPARE(opens, 2);
        QCOMPARE(drops, 1);
        QVERIFY(pings >= 4);
        const auto ws = summary["ws"].toObject();
        QCOMPARE(ws["drops"].toInt(), 1);
        QCOMPARE(ws["reconnects"].toInt(), 1);
        QCOMPARE(ws["close_codes"]["1001"].toInt(), 1);
        QVERIFY(dig(summary, {"groups", "ws_ping", "phases", "rtt", "p99_ms"}).toDouble() > 0);
        // The token never reaches the file.
        QFile file(options.outputPath);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto bytes = file.readAll();
        QVERIFY(!bytes.contains("secret-token-value"));
        QVERIFY(bytes.contains("\"kind\":\"ws_drop\""));
    }

    void holdsAnIdleConnectionWithoutPinging() {
        QWebSocketServer server("probe-test", QWebSocketServer::NonSecureMode);
        QVERIFY(server.listen(QHostAddress::LocalHost));
        connect(&server, &QWebSocketServer::newConnection, &server, [&] {
            auto* socket = server.nextPendingConnection();
            connect(socket, &QWebSocket::disconnected, socket, &QObject::deleteLater);
        });
        Options options;
        options.mode = Mode::WebSocket;
        options.url = QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
        options.paths = {"/socket"};
        options.intervalMs = 100;
        options.timeoutMs = 2000;
        options.durationMs = 700;
        options.idle = true;
        options.token = "t";
        const auto samples = run(options);
        QCOMPARE(samples.size(), 1);
        QCOMPARE(samples.first().kind, "ws_open");
    }
};

QTEST_MAIN(RelayProbeTest)
#include "RelayProbeTest.moc"
