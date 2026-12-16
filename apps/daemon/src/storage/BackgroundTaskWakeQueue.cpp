#include "storage/BackgroundTaskLedger.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QSqlError>
#include <QSqlQuery>

namespace faifocode::daemon {
namespace {
QJsonObject failure(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}
} // namespace

QJsonObject BackgroundTaskLedger::linkedTask(const QString& child, qint64 generation) const {
    QSqlQuery query(database_);
    query.prepare(
        "SELECT task_id FROM managed_job_children WHERE child_session_id=? AND child_generation=? "
        "ORDER BY rowid DESC LIMIT 1");
    query.addBindValue(child);
    query.addBindValue(generation);
    if (!query.exec())
        return failure("storage_error", query.lastError().text());
    if (!query.next())
        return {{"ok", true}, {"task", QJsonValue::Null}};
    const auto id = query.value(0).toString();
    query.finish();
    const auto record = task(id);
    if (record.value("error_code") == "task_not_found")
        return {{"ok", false}, {"error_code", "task_expired"}, {"task_id", id}, {"expired", true}};
    if (record.contains("error_code"))
        return record;
    return {{"ok", true}, {"task", record}};
}

QJsonObject BackgroundTaskLedger::deliveryPage(bool wakes, qint64 after) const {
    QSqlQuery query(database_);
    query.prepare(
        wakes ? "SELECT w.rowid,w.event_id,w.owner_session_id,w.owner_generation,w.turn_record,"
                "f.reason,o.reason FROM managed_job_wakes w "
                "LEFT JOIN managed_job_owner_fences f ON f.owner_session_id=w.owner_session_id "
                "AND f.owner_generation=w.owner_generation "
                "LEFT JOIN managed_job_outbox o ON o.event_id=w.event_id "
                "WHERE w.state='accepted' AND w.rowid>? ORDER BY w.rowid LIMIT 100"
              : "SELECT o.rowid,o.event_id,o.owner_session_id,o.owner_generation,o.payload,"
                "f.reason,o.reason FROM managed_job_outbox o "
                "LEFT JOIN managed_job_owner_fences f ON f.owner_session_id=o.owner_session_id "
                "AND f.owner_generation=o.owner_generation "
                "WHERE o.status='pending' AND o.rowid>? ORDER BY o.rowid LIMIT 100");
    query.addBindValue(after);
    if (!query.exec())
        return failure("storage_error", query.lastError().text());
    QJsonArray events;
    qint64 next = 0;
    while (query.next()) {
        next = query.value(0).toLongLong();
        events.append(QJsonObject{
            {"event_id", query.value(1).toString()},
            {"owner_session_id", query.value(2).toString()},
            {"owner_generation", query.value(3).toLongLong()},
            {"turn_record", QJsonDocument::fromJson(query.value(4).toByteArray()).object()},
            {"owner_hold_reason", query.value(5).toString()},
            {"completion_hold_reason", query.value(6).toString()}});
    }
    return {{"ok", true}, {"events", events}, {"next", events.size() == 100 ? next : 0}};
}

bool BackgroundTaskLedger::setCompletionHoldReason(const QString& eventId, const QString& reason) {
    QSqlQuery query(database_);
    const QVariant value = reason.isEmpty() ? QVariant{} : QVariant(reason);
    query.prepare("UPDATE managed_job_outbox SET reason=? WHERE event_id=? "
                  "AND status IN ('pending','delivered') AND reason IS NOT ?");
    query.addBindValue(value);
    query.addBindValue(eventId);
    query.addBindValue(value);
    if (!query.exec()) {
        qWarning("Unable to update the background wake hold: %s",
                 qUtf8Printable(query.lastError().text()));
        return false;
    }
    return query.numRowsAffected() == 1;
}

std::optional<bool> BackgroundTaskLedger::holdNoticeRecorded(const QString& eventId) const {
    QSqlQuery query(database_);
    query.prepare("SELECT 1 FROM managed_job_hold_notices WHERE event_id=?");
    query.addBindValue(eventId);
    if (!query.exec()) {
        qWarning("Unable to read the background wake hold notice: %s",
                 qUtf8Printable(query.lastError().text()));
        return std::nullopt;
    }
    return query.next();
}

bool BackgroundTaskLedger::recordHoldNotice(const QString& eventId, const QString& taskId) {
    QSqlQuery query(database_);
    query.prepare("INSERT OR IGNORE INTO managed_job_hold_notices(event_id,task_id) VALUES(?,?)");
    query.addBindValue(eventId);
    query.addBindValue(taskId);
    if (!query.exec()) {
        qWarning("Unable to record the background wake hold notice: %s",
                 qUtf8Printable(query.lastError().text()));
        return false;
    }
    return true;
}

QJsonObject BackgroundTaskLedger::suppressCompletion(const QString& eventId,
                                                     const QString& reason) {
    if (!database_.transaction())
        return failure("storage_error", database_.lastError().text());
    QSqlQuery query(database_);
    for (const auto* table : {"managed_job_outbox", "managed_job_notices"}) {
        query.prepare(QStringLiteral("UPDATE %1 SET status='suppressed',reason=? WHERE event_id=?")
                          .arg(QLatin1String(table)));
        query.addBindValue(reason);
        query.addBindValue(eventId);
        if (!query.exec()) {
            database_.rollback();
            return failure("storage_error", query.lastError().text());
        }
    }
    query.prepare("UPDATE managed_job_wakes SET state='suppressed' WHERE event_id=?");
    query.addBindValue(eventId);
    if (!query.exec() || !database_.commit()) {
        database_.rollback();
        return failure("storage_error", query.lastError().text());
    }
    return {{"ok", true}};
}

QJsonObject BackgroundTaskLedger::finishWake(const QString& eventId, const QString& state) {
    return finishWakes(QStringList{eventId}, state);
}

QJsonObject BackgroundTaskLedger::finishWakes(const QStringList& eventIds, const QString& state) {
    if (state != "finished" && state != "interrupted")
        return failure("invalid_request", "Unknown completed wake state.");
    QSqlQuery query(database_);
    query.prepare("UPDATE managed_job_wakes SET state=? WHERE state='dispatching' "
                  "AND event_id IN (SELECT value FROM json_each(?))");
    query.addBindValue(state);
    query.addBindValue(QString::fromUtf8(
        QJsonDocument(QJsonArray::fromStringList(eventIds)).toJson(QJsonDocument::Compact)));
    if (!query.exec())
        return failure("storage_error", query.lastError().text());
    return {{"ok", true}};
}

QJsonObject BackgroundTaskLedger::recoverDispatchingWakes() {
    QSqlQuery query(database_);
    if (!query.exec("UPDATE managed_job_wakes SET state='interrupted' WHERE state='dispatching'"))
        return failure("storage_error", query.lastError().text());
    return {{"ok", true}};
}
QJsonObject BackgroundTaskLedger::deferWake(const QString& eventId) {
    return deferWakes(QStringList{eventId});
}

QJsonObject BackgroundTaskLedger::deferWakes(const QStringList& eventIds) {
    // Only the live dispatcher calls this before invoking any provider method.
    // Recovery never reclaims an uncertain dispatching inference through this path.
    QSqlQuery query(database_);
    query.prepare("UPDATE managed_job_wakes SET state='accepted' WHERE state='dispatching' "
                  "AND event_id IN (SELECT value FROM json_each(?))");
    query.addBindValue(QString::fromUtf8(
        QJsonDocument(QJsonArray::fromStringList(eventIds)).toJson(QJsonDocument::Compact)));
    if (!query.exec())
        return failure("storage_error", query.lastError().text());
    return {{"ok", true}};
}

bool BackgroundTaskLedger::wakeDispatchAllowed(const QString& eventId,
                                               const BackgroundTaskOwner& owner) const {
    QSqlQuery query(database_);
    query.prepare("SELECT 1 FROM managed_job_wakes w JOIN sessions s ON s.id=w.owner_session_id "
                  "AND s.generation=w.owner_generation WHERE w.event_id=? AND w.owner_session_id=? "
                  "AND w.owner_generation=? AND w.state='dispatching' AND NOT EXISTS(SELECT 1 "
                  "FROM managed_job_owner_fences f WHERE f.owner_session_id=w.owner_session_id "
                  "AND f.owner_generation=w.owner_generation)");
    query.addBindValue(eventId);
    query.addBindValue(owner.sessionId);
    query.addBindValue(owner.generation);
    return query.exec() && query.next();
}
} // namespace faifocode::daemon
