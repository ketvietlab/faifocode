#include "storage/BackgroundTaskLedger.h"
#include "storage/BackgroundTaskPolledQueries.h"
#include "storage/RemoteJobRows.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>
#include <limits>

namespace faifocode::daemon {
namespace {
QJsonObject failure(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}
QByteArray encoded(const QJsonObject& record) {
    return QJsonDocument(record).toJson(QJsonDocument::Compact);
}
} // namespace

QJsonObject BackgroundTaskLedger::claimNext() {
    if (!database_.transaction())
        return failure("storage_error", database_.lastError().text());
    const auto fail = [&](const QString& code, const QString& message) {
        database_.rollback();
        return failure(code, message);
    };
    // Only the per-root-owner limit bounds execution; there is no machine-wide slot limit.
    QSqlQuery query(database_);
    query.prepare(QLatin1String(background_task_sql::claimNext));
    query.addBindValue(QDateTime::currentMSecsSinceEpoch());
    query.addBindValue(rootSlotLimit);
    if (!query.exec())
        return fail("storage_error", query.lastError().text());
    if (!query.next()) {
        database_.rollback();
        return {{"ok", true}, {"task", QJsonValue::Null}};
    }
    const QString id = query.value(0).toString();
    auto record = QJsonDocument::fromJson(query.value(1).toByteArray()).object();
    const bool resume = query.value(2).toBool();
    query.finish();
    const auto revision = record.value("revision").toInteger();
    if (revision <= 0 || revision == std::numeric_limits<qint64>::max())
        return fail("revision_exhausted", "The task revision cannot be advanced.");
    record.insert("revision", revision + 1);
    record.insert("updated_at", QDateTime::currentMSecsSinceEpoch());
    record.insert("state", resume ? "running" : "starting");
    record.insert("parked", false);
    record.insert("slot_held", true);
    query.prepare("UPDATE managed_jobs SET record=?,state=?,holds_slot=1,parked=0,resume_ready=0 "
                  "WHERE task_id=? AND holds_slot=0");
    query.addBindValue(encoded(record));
    query.addBindValue(record.value("state").toString());
    query.addBindValue(id);
    if (!query.exec())
        return fail("storage_error", query.lastError().text());
    if (query.numRowsAffected() != 1)
        return fail("revision_conflict", "The task slot was claimed concurrently.");
    if (!database_.commit())
        return fail("storage_error", database_.lastError().text());
    return {{"ok", true}, {"task", record}, {"resume", resume}};
}

QJsonObject BackgroundTaskLedger::releaseUnlaunched(const QString& id, qint64 expectedRevision) {
    if (!database_.transaction())
        return failure("storage_error", database_.lastError().text());
    const auto fail = [&](const QString& code, const QString& message) {
        database_.rollback();
        return failure(code, message);
    };
    if (const auto refused = remote_job_rows::localExecutionRefusal(database_, id);
        !refused.isEmpty())
        return fail(refused, "A remote job never runs locally.");
    auto record = task(id);
    if (record.value("revision").toInteger() != expectedRevision)
        return fail("revision_conflict", "The task revision changed.");
    // The executor's address is stored before it is spawned: without one, nothing of it ran.
    if (record.value("kind") != "process" || record.value("state") != "starting" ||
        !record.value("execution_identity").toObject().isEmpty() ||
        expectedRevision == std::numeric_limits<qint64>::max())
        return fail("invalid_transition", "Only a job that never launched returns to the queue.");
    record.insert("revision", expectedRevision + 1);
    record.insert("updated_at", QDateTime::currentMSecsSinceEpoch());
    record.insert("state", "queued");
    record.insert("permission_approved", false);
    record.insert("slot_held", false);
    QSqlQuery query(database_);
    query.prepare("UPDATE managed_jobs SET record=?,state='queued',holds_slot=0 WHERE task_id=?");
    query.addBindValue(encoded(record));
    query.addBindValue(id);
    if (!query.exec())
        return fail("storage_error", query.lastError().text());
    if (!database_.commit())
        return fail("storage_error", database_.lastError().text());
    return {{"ok", true}, {"task", record}};
}

QJsonObject BackgroundTaskLedger::park(const QString& id, qint64 expectedRevision,
                                       bool noInferenceRunning) {
    if (!noInferenceRunning)
        return failure("execution_unverified",
                       "An agent slot cannot be released during inference.");
    if (!database_.transaction())
        return failure("storage_error", database_.lastError().text());
    const auto fail = [&](const QString& code, const QString& message) {
        database_.rollback();
        return failure(code, message);
    };
    if (const auto refused = remote_job_rows::localExecutionRefusal(database_, id);
        !refused.isEmpty())
        return fail(refused, "A remote job never runs locally.");
    auto record = task(id);
    if (record.value("revision").toInteger() != expectedRevision)
        return fail("revision_conflict", "The task revision changed.");
    if (record.value("kind") != "agent" || record.value("state") != "running" ||
        !record.value("slot_held").toBool() ||
        expectedRevision == std::numeric_limits<qint64>::max())
        return fail("invalid_transition", "Only a verified, running agent may park its slot.");
    record.insert("revision", expectedRevision + 1);
    record.insert("updated_at", QDateTime::currentMSecsSinceEpoch());
    record.insert("parked", true);
    record.insert("slot_held", false);
    QSqlQuery query(database_);
    query.prepare(
        "UPDATE managed_jobs SET record=?,parked=1,holds_slot=0,resume_ready=0 WHERE task_id=?");
    query.addBindValue(encoded(record));
    query.addBindValue(id);
    if (!query.exec())
        return fail("storage_error", query.lastError().text());
    if (!database_.commit())
        return fail("storage_error", database_.lastError().text());
    return {{"ok", true}, {"task", record}};
}

QJsonObject BackgroundTaskLedger::readyToResume(const QString& id, qint64 expectedRevision) {
    if (!database_.transaction())
        return failure("storage_error", database_.lastError().text());
    const auto fail = [&](const QString& code, const QString& message) {
        database_.rollback();
        return failure(code, message);
    };
    if (const auto refused = remote_job_rows::localExecutionRefusal(database_, id);
        !refused.isEmpty())
        return fail(refused, "A remote job never runs locally.");
    auto record = task(id);
    if (record.value("revision").toInteger() != expectedRevision)
        return fail("revision_conflict", "The task revision changed.");
    if (record.value("kind") != "agent" || record.value("state") != "running" ||
        !record.value("parked").toBool() || expectedRevision == std::numeric_limits<qint64>::max())
        return fail("invalid_transition", "Only a parked agent may request a resume slot.");
    record.insert("revision", expectedRevision + 1);
    record.insert("updated_at", QDateTime::currentMSecsSinceEpoch());
    QSqlQuery query(database_);
    query.prepare("UPDATE managed_jobs SET record=?,resume_ready=1 WHERE task_id=? AND parked=1");
    query.addBindValue(encoded(record));
    query.addBindValue(id);
    if (!query.exec())
        return fail("storage_error", query.lastError().text());
    if (!database_.commit())
        return fail("storage_error", database_.lastError().text());
    return {{"ok", true}, {"task", record}};
}

} // namespace faifocode::daemon
