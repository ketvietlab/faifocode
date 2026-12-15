#pragma once
// Runs a probe: schedules the measurements, writes each one as a JSON line as it completes, and
// ends with the summary.
#include "HttpProbe.h"
#include "ProbeOptions.h"
#include "ProbeSample.h"
#include "WebSocketProbe.h"
#include <QElapsedTimer>
#include <QFile>
#include <QObject>
#include <QTimer>
#include <QVector>

namespace faifocode::probe {

class ProbeRunner : public QObject {
    Q_OBJECT

  public:
    explicit ProbeRunner(const Options& options, QObject* parent = nullptr);
    // Opens the output file, if any, and starts. False with `error` when it cannot be written.
    bool start(QString& error);
    const QVector<Sample>& samples() const { return samples_; }
    QJsonObject summary() const;

  signals:
    // The run is over and the summary has been written.
    void finished();

  private:
    void next();
    void record(const Sample& sample);
    void finish();

    Options options_;
    HttpProbe http_;
    WebSocketProbe websocket_;
    QTimer timer_;
    QElapsedTimer clock_;
    QElapsedTimer tick_;
    QFile output_;
    QVector<Sample> samples_;
    int taken_ = 0;
    bool done_ = false;
};

} // namespace faifocode::probe
