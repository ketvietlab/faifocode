#pragma once
// The summary of a probe run: per phase min/p50/p95/p99/max and jitter, the share of failed
// measurements, and the drops of a WebSocket connection.
#include "ProbeOptions.h"
#include "ProbeSample.h"
#include <QJsonObject>
#include <QVector>

namespace faifocode::probe {

// Nearest-rank percentile (0-100) of values sorted ascending; 0 for no values.
double percentile(const QVector<double>& sorted, double percent);
// Mean absolute difference of consecutive values, in the order they were measured; -1 below two.
double jitter(const QVector<double>& values);

// One JSON object (kind "summary") for the whole run.
QJsonObject summarize(const QVector<Sample>& samples, const Options& options, qint64 elapsedMs);
// The summary as text for the terminal.
QString formatSummary(const QJsonObject& summary);

} // namespace faifocode::probe
