#pragma once
// Measures a relay WebSocket: the time of the upgrade, ping/pong round trips, and, when idle,
// how long the connection lives. Every drop is recorded with its close code and followed by a
// new connection, at most one per interval.
#include "ProbeOptions.h"
#include "ProbeSample.h"
#include <QElapsedTimer>
#include <QObject>
#include <QTimer>
#include <memory>

class QWebSocket;

namespace faifocode::probe {

class WebSocketProbe : public QObject {
    Q_OBJECT

  public:
    explicit WebSocketProbe(const Options& options, QObject* parent = nullptr);
    ~WebSocketProbe() override;
    void start();

  signals:
    void sample(const faifocode::probe::Sample& sample);
    void finished();

  private:
    void open();
    void connected();
    void disconnected();
    void openFailed(const QString& error, const QString& detail);
    void ping();
    void pong();
    void emitSample(Sample sample);
    void retryLater();
    void measured();
    void stop();

    Options options_;
    std::unique_ptr<QWebSocket> socket_;
    QTimer deadline_;
    QTimer pingTimer_;
    QTimer pingDeadline_;
    QTimer openDeadline_;
    QTimer retry_;
    QElapsedTimer run_;
    QElapsedTimer openClock_;
    QElapsedTimer heldClock_;
    QElapsedTimer pingClock_;
    QDateTime pingAt_;
    QDateTime openAt_;
    int seq_ = 0;
    int opens_ = 0;
    int measurements_ = 0;
    bool isOpen_ = false;
    bool pingOutstanding_ = false;
    bool stopped_ = false;
};

} // namespace faifocode::probe
