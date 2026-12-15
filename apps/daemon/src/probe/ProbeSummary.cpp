#include "ProbeSummary.h"
#include <QJsonArray>
#include <QMap>
#include <algorithm>
#include <cmath>

namespace faifocode::probe {
namespace {

QJsonObject groupStats(const QVector<const Sample*>& samples, const QString& kind) {
    int errors = 0;
    QMap<QString, int> byKind;
    QMap<QString, QVector<double>> series;
    for (const Sample* sample : samples) {
        if (!sample->error.isEmpty()) {
            ++errors;
            ++byKind[sample->error];
            continue;
        }
        for (const auto& phase : phasesOf(kind))
            if (sample->phases.contains(phase))
                series[phase].append(sample->phases.value(phase));
    }
    QJsonObject phases;
    for (const auto& phase : phasesOf(kind)) {
        auto values = series.value(phase);
        if (values.isEmpty())
            continue;
        const double wobble = jitter(values);
        std::sort(values.begin(), values.end());
        phases.insert(phase, QJsonObject{{"n", int(values.size())},
                                         {"min_ms", roundMs(values.first())},
                                         {"p50_ms", roundMs(percentile(values, 50))},
                                         {"p95_ms", roundMs(percentile(values, 95))},
                                         {"p99_ms", roundMs(percentile(values, 99))},
                                         {"max_ms", roundMs(values.last())},
                                         {"jitter_ms", wobble < 0 ? QJsonValue(QJsonValue::Null)
                                                                  : QJsonValue(roundMs(wobble))}});
    }
    QJsonObject errorKinds;
    for (auto it = byKind.cbegin(); it != byKind.cend(); ++it)
        errorKinds.insert(it.key(), it.value());
    const int count = int(samples.size());
    return {{"samples", count},
            {"errors", errors},
            {"error_rate", count ? roundMs(double(errors) / count) : 0.0},
            {"errors_by_kind", errorKinds},
            {"phases", phases}};
}

QString number(const QJsonValue& value) {
    return value.isNull() ? QStringLiteral("-") : QString::number(value.toDouble(), 'f', 1);
}

void formatGroup(QStringList& lines, const QString& title, const QString& kind,
                 const QJsonObject& group) {
    lines << QStringLiteral("%1: %2 samples, %3 errors (%4%)")
                 .arg(title)
                 .arg(group["samples"].toInt())
                 .arg(group["errors"].toInt())
                 .arg(group["error_rate"].toDouble() * 100, 0, 'f', 1);
    const auto kinds = group["errors_by_kind"].toObject();
    for (auto it = kinds.begin(); it != kinds.end(); ++it)
        lines << QStringLiteral("  error %1: %2").arg(it.key()).arg(it.value().toInt());
    const auto phases = group["phases"].toObject();
    for (const auto& phase : phasesOf(kind)) {
        if (!phases.contains(phase))
            continue;
        const auto stats = phases[phase].toObject();
        lines << QStringLiteral("  %1 ms  min %2  p50 %3  p95 %4  p99 %5  max %6  jitter %7")
                     .arg(phase, -7)
                     .arg(number(stats["min_ms"]), 8)
                     .arg(number(stats["p50_ms"]), 8)
                     .arg(number(stats["p95_ms"]), 8)
                     .arg(number(stats["p99_ms"]), 8)
                     .arg(number(stats["max_ms"]), 8)
                     .arg(number(stats["jitter_ms"]));
    }
}

} // namespace

double percentile(const QVector<double>& sorted, double percent) {
    if (sorted.isEmpty())
        return 0;
    const auto rank = qsizetype(std::ceil(percent / 100.0 * double(sorted.size())));
    return sorted[std::clamp<qsizetype>(rank, 1, sorted.size()) - 1];
}

double jitter(const QVector<double>& values) {
    if (values.size() < 2)
        return -1;
    double sum = 0;
    for (qsizetype i = 1; i < values.size(); ++i)
        sum += std::abs(values[i] - values[i - 1]);
    return sum / double(values.size() - 1);
}

QJsonObject summarize(const QVector<Sample>& samples, const Options& options, qint64 elapsedMs) {
    QMap<QString, QVector<const Sample*>> byKind;
    QMap<QString, QVector<const Sample*>> byPath;
    for (const auto& sample : samples) {
        byKind[sample.kind].append(&sample);
        if (sample.kind == "http")
            byPath[sample.path].append(&sample);
    }
    QJsonObject groups;
    for (auto it = byKind.cbegin(); it != byKind.cend(); ++it)
        if (it.key() != "ws_drop")
            groups.insert(it.key(), groupStats(it.value(), it.key()));
    QJsonObject paths;
    if (byPath.size() > 1)
        for (auto it = byPath.cbegin(); it != byPath.cend(); ++it)
            paths.insert(it.key(), groupStats(it.value(), "http"));
    QJsonObject summary{{"v", 1},
                        {"kind", "summary"},
                        {"label", options.label},
                        {"mode", options.mode == Mode::Http ? "http" : "ws"},
                        {"interval_s", options.intervalMs / 1000.0},
                        {"elapsed_s", roundMs(elapsedMs / 1000.0)},
                        {"groups", groups}};
    if (!paths.isEmpty())
        summary.insert("by_path", paths);
    if (options.mode == Mode::WebSocket) {
        QJsonObject codes;
        QJsonArray drops;
        int reconnects = 0;
        for (const Sample* sample : byKind.value("ws_drop")) {
            const QString code = QString::number(sample->closeCode);
            codes.insert(code, codes.value(code).toInt() + 1);
            drops.append(QJsonObject{{"at", sample->at.toUTC().toString(Qt::ISODateWithMs)},
                                     {"close_code", sample->closeCode},
                                     {"held_ms", roundMs(sample->heldMs)}});
        }
        for (const Sample* sample : byKind.value("ws_open"))
            if (sample->error.isEmpty())
                reconnects = std::max(reconnects, sample->reconnects);
        summary.insert("ws", QJsonObject{{"drops", int(byKind.value("ws_drop").size())},
                                         {"reconnects", reconnects},
                                         {"close_codes", codes},
                                         {"drop_events", drops}});
    }
    return summary;
}

QString formatSummary(const QJsonObject& summary) {
    QStringList lines;
    lines << QStringLiteral("probe %1 label=\"%2\" elapsed %3 s")
                 .arg(summary["mode"].toString(), summary["label"].toString())
                 .arg(summary["elapsed_s"].toDouble(), 0, 'f', 1);
    const auto groups = summary["groups"].toObject();
    for (auto it = groups.begin(); it != groups.end(); ++it)
        formatGroup(lines, it.key(), it.key(), it.value().toObject());
    const auto paths = summary["by_path"].toObject();
    for (auto it = paths.begin(); it != paths.end(); ++it)
        formatGroup(lines, "http " + it.key(), "http", it.value().toObject());
    if (summary.contains("ws")) {
        const auto ws = summary["ws"].toObject();
        lines << QStringLiteral("ws: %1 drops, %2 reconnects")
                     .arg(ws["drops"].toInt())
                     .arg(ws["reconnects"].toInt());
        const auto codes = ws["close_codes"].toObject();
        for (auto it = codes.begin(); it != codes.end(); ++it)
            lines << QStringLiteral("  close code %1: %2").arg(it.key()).arg(it.value().toInt());
    }
    return lines.join('\n') + '\n';
}

} // namespace faifocode::probe
