#include "agent/TranscriptCacheBudget.h"

#include <QMap>
#include <QStringList>

#include <algorithm>

namespace faifocode::transcript_cache {
namespace {

qsizetype budget = budgetBytes;
qsizetype lowWater = lowWaterBytes;

// Measured on real transcripts, the heap grows about twice as much as the walk
// below counts: list and string spare capacity and allocator rounding.
constexpr qsizetype heapPerCountedByte = 2;

QMap<quint64, Collector>& holders() {
    static QMap<quint64, Collector> value;
    return value;
}

// A string's own heap block: the shared header and its UTF-16 text.
qsizetype stringBytes(const QString& value) {
    return value.isEmpty() ? 0 : 24 + (value.size() + 1) * 2;
}

qsizetype mapBytes(const QVariantMap& map);

qsizetype valueBytes(const QVariant& value) {
    switch (value.metaType().id()) {
    case QMetaType::QString:
        return stringBytes(value.toString());
    case QMetaType::QByteArray:
        return 24 + value.toByteArray().size();
    case QMetaType::QVariantMap:
        return mapBytes(value.toMap());
    case QMetaType::QVariantList: {
        const QVariantList list = value.toList();
        qsizetype bytes = 24 + list.size() * qsizetype(sizeof(QVariant));
        for (const auto& item : list)
            bytes += valueBytes(item);
        return bytes;
    }
    case QMetaType::QStringList: {
        const QStringList list = value.toStringList();
        qsizetype bytes = 24 + list.size() * qsizetype(sizeof(QString));
        for (const auto& item : list)
            bytes += stringBytes(item);
        return bytes;
    }
    default:
        return 0;
    }
}

qsizetype mapBytes(const QVariantMap& map) {
    // A tree node carries three links, the key and the value.
    constexpr qsizetype node = 32 + qsizetype(sizeof(QString) + sizeof(QVariant));
    qsizetype bytes = 80;
    for (auto it = map.cbegin(); it != map.cend(); ++it)
        bytes += node + stringBytes(it.key()) + valueBytes(it.value());
    return bytes;
}

std::vector<Entry> entries() {
    std::vector<Entry> result;
    for (const auto& collect : std::as_const(holders()))
        collect(result);
    return result;
}

qsizetype sum(const std::vector<Entry>& all) {
    qsizetype bytes = 0;
    for (const auto& entry : all)
        bytes += entry.bytes;
    return bytes;
}

} // namespace

qsizetype estimatedBytes(const QVariantMap& row) { return heapPerCountedByte * mapBytes(row); }

qsizetype estimatedBytes(const QVector<QVariantMap>& rows) {
    qsizetype bytes = 0;
    for (const auto& row : rows)
        bytes += estimatedBytes(row);
    return bytes;
}

quint64 nextUse() {
    static quint64 counter = 0;
    return ++counter;
}

Registration::Registration(Collector collect) : id_(nextUse()) {
    holders().insert(id_, std::move(collect));
}

Registration::~Registration() { holders().remove(id_); }

qsizetype totalBytes() { return sum(entries()); }

qsizetype releaseTarget() { return lowWater; }

void enforce() {
    auto all = entries();
    qsizetype bytes = sum(all);
    if (bytes <= budget)
        return;
    std::sort(all.begin(), all.end(),
              [](const Entry& a, const Entry& b) { return a.lastUsed < b.lastUsed; });
    for (const auto& entry : all) {
        if (bytes <= lowWater)
            break;
        if (!entry.release)
            continue;
        entry.release();
        bytes -= entry.bytes;
    }
}

void setLimitsForTesting(const qsizetype limit, const qsizetype low) {
    budget = limit;
    lowWater = low;
}

} // namespace faifocode::transcript_cache
