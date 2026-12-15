#pragma once
// Measures one HTTP request at a time, phase by phase: DNS, TCP connect, TLS handshake, first
// byte of the response and the whole response. It speaks HTTP/1.1, and a minimal HTTP/2 when
// ALPN selects h2, because the phases cannot be read from QNetworkAccessManager.
#include "ProbeOptions.h"
#include "ProbeSample.h"
#include <QByteArray>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QHostInfo>
#include <QObject>
#include <QTimer>
#include <functional>

class QSslSocket;
template <typename T> class QFutureWatcher;

namespace faifocode::probe {

class HttpProbe : public QObject {
    Q_OBJECT

  public:
    using Done = std::function<void(const Sample&)>;
    explicit HttpProbe(const Options& options, QObject* parent = nullptr);
    ~HttpProbe() override;
    // Measures one request; `done` is called once, also on an error or a timeout. Only one
    // measurement runs at a time.
    void run(const QString& path, int seq, Done done);
    // Drops a kept connection.
    void close();

  private:
    enum class Phase { Idle, Dns, Tcp, Tls, Request, Response };
    void lookup();
    void connectTcp(const QHostAddress& address);
    void sendRequest();
    void readyRead();
    void parseHttp1();
    void parseHttp2();
    void sendHttp2Request();
    void fail(const QString& error, const QString& detail);
    void finish();
    void dropSocket();
    void markPhase(const QString& name, QElapsedTimer& since);
    QString authority() const;

    Options options_;
    QSslSocket* socket_ = nullptr;
    QFutureWatcher<QHostInfo>* lookup_ = nullptr;
    QTimer deadline_;
    Done done_;
    Sample sample_;
    Phase phase_ = Phase::Idle;
    QElapsedTimer total_;
    QElapsedTimer phaseClock_;
    QElapsedTimer requestClock_;
    QByteArray buffer_;
    bool running_ = false;
    bool gotFirstByte_ = false;
    // The connection may serve another request; false after "Connection: close", GOAWAY or an
    // error.
    bool keepOpen_ = false;
    bool readUntilClose_ = false;
    bool http2_ = false;
    bool http2Started_ = false;
    quint32 nextStream_ = 1;
    quint32 stream_ = 0;
};

} // namespace faifocode::probe
