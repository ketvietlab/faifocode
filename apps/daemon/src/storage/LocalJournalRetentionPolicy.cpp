#include "storage/LocalJournal.h"
#include <QJsonDocument>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>
namespace faifocode::daemon {
std::optional<JournalRetentionPolicy> LocalJournal::retentionPolicy() const {
    setError({});
    QSqlQuery query(database_);
    // Inspect the stored byte length before Qt/JSON can materialize legacy or corrupt data.
    // A rejected row must remain present, so it cannot be mistaken for default revision zero.
    if (!query.exec("SELECT revision,CASE WHEN typeof(policy) IN ('text','blob') "
                    "AND octet_length(policy)<=4096 THEN policy ELSE NULL END,typeof(revision) "
                    "FROM journal_retention_settings WHERE singleton=1")) {
        setError(query.lastError().text());
        return std::nullopt;
    }
    if (!query.next()) {
        if (query.lastError().isValid()) {
            setError(query.lastError().text());
            return std::nullopt;
        }
        return JournalRetentionPolicy{};
    }
    auto result = JournalRetentionPolicy::fromJson(
        QJsonDocument::fromJson(query.value(1).toByteArray()).object());
    const auto revision = query.value(0).toLongLong();
    if (!result || query.value(2).toString() != "integer" || revision < 1 ||
        revision > 9007199254740991LL) {
        setError(
            "Stored detail-retention policy is invalid; automatic detail trimming is disabled.");
        return std::nullopt;
    }
    result->revision = revision;
    return result;
}
bool LocalJournal::setRetentionPolicy(const JournalRetentionPolicy& policy,
                                      qint64 expectedRevision) {
    setError({});
    if (!JournalRetentionPolicy::fromJson(policy.toJson()) || expectedRevision < 0 ||
        expectedRevision >= 9007199254740991LL) {
        setError("Invalid detail-retention policy or revision.");
        return false;
    }
    if (!database_.transaction()) {
        setError(database_.lastError().text());
        return false;
    }
    const auto fail = [&](const QString& error) {
        database_.rollback();
        setError(error);
        return false;
    };
    const auto current = retentionPolicy();
    if (!current)
        return fail(errorString());
    if (current->revision != expectedRevision)
        return fail("Detail-retention policy changed; reload before saving.");
    QSqlQuery query(database_);
    query.prepare(
        "INSERT INTO journal_retention_settings(singleton,revision,policy) VALUES(1,?,?) "
        "ON CONFLICT(singleton) DO UPDATE SET revision=excluded.revision,policy=excluded.policy "
        "WHERE journal_retention_settings.revision=?");
    query.addBindValue(expectedRevision + 1);
    query.addBindValue(
        QString::fromUtf8(QJsonDocument(policy.toJson()).toJson(QJsonDocument::Compact)));
    query.addBindValue(expectedRevision);
    if (!query.exec())
        return fail(query.lastError().text());
    if (query.numRowsAffected() != 1)
        return fail("Detail-retention policy changed; reload before saving.");
    query.finish();
    if (!database_.commit())
        return fail(database_.lastError().text());
    sizePressureRecent_ = false;
    sizePressureActive_ = false;
    detailRetentionScanRow_ = 0; // new settings apply to a fresh bounded sweep
    return true;
}
std::optional<qint64> LocalJournal::pruneConfiguredReplayDetails(const QDateTime& now,
                                                                 const int maximumRows) {
    if (!now.isValid()) {
        setError("Invalid detail-retention time.");
        return std::nullopt;
    }
    const auto policy = retentionPolicy();
    if (!policy)
        return std::nullopt;
    const auto boundary = policy->cutoff(now);
    if (!boundary) {
        // Forever/off remain a preservation promise even above the size target.
        sizePressureRecent_ = false;
        sizePressureActive_ = false;
        ++completedDetailSweeps_; // nothing to sweep
        return 0;
    }
    // Unreadable options must not cost pixels: keep generated images whole until repaired.
    const auto options = storageOptions();
    generatedImages_ =
        options ? options->generatedImages : JournalStorageOptions::GeneratedImages::Full;
    const auto size = sizePolicy();
    const auto usage = space();
    if (!size || !usage)
        return std::nullopt;
    const bool pressure =
        size->pressureConfigured() && usage->pageSize * usage->pageCount > size->limitBytes;
    if (pressure != sizePressureActive_) {
        sizePressureActive_ = pressure;
        sizePressureRecent_ = false;
        detailRetentionScanRow_ = 0;
    }
    // The idle service reclaims a bounded batch first. Do not delete more detail
    // while already-free pages can still bring the database closer to its target.
    if (pressure && usage->freePages >= minimumReclaimPages)
        return 0;
    const auto changed = pruneReplayDetails(sizePressureRecent_ ? now : *boundary, maximumRows);
    if (changed && detailRetentionScanRow_ == 0)
        ++completedDetailSweeps_;
    if (changed && pressure && detailRetentionScanRow_ == 0)
        sizePressureRecent_ = !sizePressureRecent_; // complete expired sweep before recent detail
    return changed;
}
double LocalJournal::detailSweepProgress() const {
    if (detailRetentionScanRow_ <= 0)
        return 0;
    QSqlQuery query(database_);
    if (!query.exec("SELECT MAX(rowid) FROM replay_events") || !query.next() ||
        query.value(0).toLongLong() <= 0)
        return 0;
    return qBound(0.0, double(detailRetentionScanRow_) / query.value(0).toDouble(), 1.0);
}
} // namespace faifocode::daemon
