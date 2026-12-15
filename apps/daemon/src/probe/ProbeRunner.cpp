#include "ProbeRunner.h"
#include "ProbeSummary.h"
#include <QJsonDocument>

namespace faifocode::probe {

ProbeRunner::ProbeRunner(const Options& options, QObject* parent)
    : QObject(parent), options_(options), http_(options, this), websocket_(options, this) {
    timer_.setSingleShot(true);
    timer_.setTimerType(Qt::PreciseTimer);
    connect(&timer_, &QTimer::timeout, this, &ProbeRunner::next);
    connect(&websocket_, &WebSocketProbe::sample, this, &ProbeRunner::record);
    connect(&websocket_, &WebSocketProbe::finished, this, &ProbeRunner::finish);
}

bool ProbeRunner::start(QString& error) {
    if (!options_.outputPath.isEmpty()) {
        output_.setFileName(options_.outputPath);
        if (!output_.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            error = QStringLiteral("Cannot write %1: %2")
                        .arg(options_.outputPath, output_.errorString());
            return false;
        }
    }
    clock_.start();
    if (options_.mode == Mode::WebSocket)
        websocket_.start();
    else
        next();
    return true;
}

void ProbeRunner::record(const Sample& sample) {
    samples_.append(sample);
    if (output_.isOpen()) {
        output_.write(QJsonDocument(toJson(sample, options_.label)).toJson(QJsonDocument::Compact) +
                      '\n');
        output_.flush();
    }
}

void ProbeRunner::next() {
    const bool countReached = options_.count > 0 && taken_ >= options_.count;
    const bool timeUp = options_.durationMs > 0 && clock_.elapsed() >= options_.durationMs;
    if (countReached || timeUp) {
        finish();
        return;
    }
    tick_.start();
    const int index = taken_++;
    const QString path = options_.paths.at(index % options_.paths.size());
    http_.run(path, index, [this](const Sample& sample) {
        record(sample);
        // The next measurement starts one interval after this one began, or at once if this
        // one took longer: never two at a time, never faster than the interval.
        timer_.start(int(std::max<qint64>(0, options_.intervalMs - tick_.elapsed())));
    });
}

void ProbeRunner::finish() {
    if (done_)
        return;
    done_ = true;
    timer_.stop();
    http_.close();
    if (output_.isOpen()) {
        output_.write(QJsonDocument(summary()).toJson(QJsonDocument::Compact) + '\n');
        output_.close();
    }
    emit finished();
}

QJsonObject ProbeRunner::summary() const { return summarize(samples_, options_, clock_.elapsed()); }

} // namespace faifocode::probe
