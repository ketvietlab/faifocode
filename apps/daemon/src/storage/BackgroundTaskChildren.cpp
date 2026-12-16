#include "storage/BackgroundTaskLedger.h"
#include "storage/RemoteJobRows.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <limits>
#include <optional>

namespace faifocode::daemon {
namespace {
// Whether a job other than `except` is linked to the child, or waits to continue it, and has not
// ended. Nullopt on a storage error.
// A null except (a request not yet created) excludes no job: IS NOT, unlike <>, holds against NULL.
std::optional<bool> childBusy(QSqlDatabase database, const QString& except, const QString& child) {
    QSqlQuery query(database);
    query.prepare("SELECT 1 FROM managed_jobs j WHERE j.task_id IS NOT ? AND j.state NOT IN "
                  "('completed','failed','cancelled','timed_out','interrupted') AND "
                  "(EXISTS(SELECT 1 FROM managed_job_children c WHERE c.task_id=j.task_id AND "
                  "c.child_session_id=?) OR "
                  "json_extract(j.record,'$.execution.continued_child_session_id')=?) LIMIT 1");
    query.addBindValue(except);
    query.addBindValue(child);
    query.addBindValue(child);
    if (!query.exec())
        return std::nullopt;
    return query.next();
}

std::optional<bool> sessionCurrent(QSqlDatabase database, const QString& id, qint64 generation) {
    QSqlQuery query(database);
    query.prepare("SELECT 1 FROM sessions WHERE id=? AND generation=?");
    query.addBindValue(id);
    query.addBindValue(generation);
    if (!query.exec())
        return std::nullopt;
    return query.next();
}
} // namespace

// Daemons before ADR 0143 linked each child to one job and kept child_session_id UNIQUE. The table
// is rebuilt without that constraint, keeping each link's rowid: linkedTask reads the newest.
bool BackgroundTaskLedger::migrateChildLinks(QString* error) {
    QSqlQuery query(database_);
    const auto fail = [&](const QString& message, bool rollback) {
        if (rollback)
            database_.rollback();
        if (error)
            *error = message;
        return false;
    };
    if (!query.exec("SELECT sql FROM sqlite_master WHERE type='table' AND "
                    "name='managed_job_children'"))
        return fail(query.lastError().text(), false);
    const bool unique = query.next() && query.value(0).toString().contains("UNIQUE");
    query.finish();
    if (unique) {
        if (!database_.transaction())
            return fail(database_.lastError().text(), false);
        for (const auto* statement :
             {"CREATE TABLE managed_job_children_links(task_id TEXT PRIMARY KEY,"
              "child_session_id TEXT NOT NULL,child_generation INTEGER NOT NULL)",
              "INSERT INTO managed_job_children_links(rowid,task_id,child_session_id,"
              "child_generation) SELECT rowid,task_id,child_session_id,child_generation FROM "
              "managed_job_children",
              "DROP TABLE managed_job_children",
              "ALTER TABLE managed_job_children_links RENAME TO managed_job_children"})
            if (!query.exec(QLatin1String(statement)))
                return fail(query.lastError().text(), true);
        if (!database_.commit())
            return fail(database_.lastError().text(), true);
    }
    if (!query.exec("CREATE INDEX IF NOT EXISTS managed_job_children_child ON "
                    "managed_job_children(child_session_id,child_generation)"))
        return fail(query.lastError().text(), false);
    return true;
}

QString BackgroundTaskLedger::continuationRefusal(const BackgroundTaskIntent& intent,
                                                  QString* message) const {
    const auto& execution = intent.executionMetadata;
    const auto previous = execution.value("continues_task_id").toString();
    if (previous.isEmpty())
        return {};
    const auto refuse = [message](const QString& code, const QString& text) {
        *message = text;
        return code;
    };
    const auto child = execution.value("continued_child_session_id").toString();
    const auto generation = execution.value("continued_child_generation").toInteger();
    if (intent.kind != "agent" || child.isEmpty() || generation <= 0)
        return refuse("invalid_request", "A continued job needs the earlier job's child.");
    QSqlQuery query(database_);
    query.prepare("SELECT j.state,j.owner_session_id,j.owner_generation FROM managed_jobs j "
                  "JOIN managed_job_children c ON c.task_id=j.task_id WHERE j.task_id=? AND "
                  "c.child_session_id=? AND c.child_generation=?");
    query.addBindValue(previous);
    query.addBindValue(child);
    query.addBindValue(generation);
    if (!query.exec())
        return refuse("storage_error", query.lastError().text());
    if (!query.next() || query.value(1).toString() != intent.owner.sessionId ||
        query.value(2).toLongLong() != intent.owner.generation)
        return refuse("task_not_found", "This owner has no such agent job to continue.");
    const auto state = query.value(0).toString();
    query.finish();
    if (state != "completed" && state != "failed" && state != "cancelled" && state != "timed_out" &&
        state != "interrupted")
        return refuse("invalid_state", "The earlier job has not ended yet.");
    const auto current = sessionCurrent(database_, child, generation);
    const auto busy = childBusy(database_, {}, child);
    if (!current || !busy)
        return refuse("storage_error", "The child conversation could not be read.");
    if (!*current)
        return refuse("child_unavailable", "The earlier job's child conversation is gone.");
    if (*busy)
        return refuse("child_busy", "Another job is already running in that child.");
    return {};
}

QJsonObject BackgroundTaskLedger::reserveChild(const QString& id, qint64 expectedRevision) {
    const auto error = [](const QString& code, const QString& message) {
        return QJsonObject{{"ok", false}, {"error_code", code}, {"error_message", message}};
    };
    if (!database_.transaction())
        return error("storage_error", database_.lastError().text());
    const auto fail = [&](const QString& code, const QString& message) {
        database_.rollback();
        return error(code, message);
    };
    if (const auto refused = remote_job_rows::localExecutionRefusal(database_, id);
        !refused.isEmpty())
        return fail(refused, "A remote job never runs locally.");
    auto record = task(id);
    if (record.contains("error_code"))
        return fail(record.value("error_code").toString(),
                    record.value("error_message").toString());
    if (record.value("revision").toInteger() != expectedRevision)
        return fail("revision_conflict", "The task revision changed.");
    if (record.value("kind") != "agent" || record.value("state") != "starting" ||
        !record.value("permission_approved").toBool() ||
        expectedRevision == std::numeric_limits<qint64>::max())
        return fail("invalid_transition",
                    "Only an approved, starting agent may reserve its child.");
    QSqlQuery query(database_);
    query.prepare("SELECT 1 FROM sessions o JOIN sessions r WHERE o.id=? AND o.generation=? "
                  "AND r.id=? AND r.generation=?");
    query.addBindValue(record.value("owner_session_id").toString());
    query.addBindValue(record.value("owner_generation").toInteger());
    query.addBindValue(record.value("root_owner_session_id").toString());
    query.addBindValue(record.value("root_owner_generation").toInteger());
    if (!query.exec())
        return fail("storage_error", query.lastError().text());
    if (!query.next())
        return fail("stale_owner", "The managed child's owner generation is no longer current.");
    query.finish();
    query.prepare(
        "SELECT child_session_id,child_generation FROM managed_job_children WHERE task_id=?");
    query.addBindValue(id);
    if (!query.exec())
        return fail("storage_error", query.lastError().text());
    if (query.next()) {
        query.finish();
        database_.rollback();
        return {{"ok", true}, {"task", record}, {"reused", true}};
    }
    query.finish();
    if (!record.value("execution_identity").toObject().isEmpty())
        return fail("invalid_execution_identity",
                    "The agent already has another executor identity.");
    const auto execution = record.value("execution").toObject();
    auto child = execution.value("continued_child_session_id").toString();
    qint64 generation = 1;
    if (child.isEmpty()) {
        // A new job's child id is reserved at acceptance (ADR 0143): a fork, its origin and
        // its checkout are made before the job reaches a slot.
        child = execution.value("reserved_child_session_id").toString();
        if (child.isEmpty())
            child = QUuid::createUuid().toString(QUuid::WithoutBraces);
    } else {
        // A continuation links the earlier job's child, which must still be there and free.
        generation = execution.value("continued_child_generation").toInteger();
        const auto current = sessionCurrent(database_, child, generation);
        const auto busy = childBusy(database_, id, child);
        if (!current || !busy)
            return fail("storage_error", "The child conversation could not be read.");
        if (!*current)
            return fail("child_unavailable", "The earlier job's child conversation is gone.");
        if (*busy)
            return fail("child_busy", "Another job is already running in that child.");
    }
    query.prepare("INSERT INTO managed_job_children(task_id,child_session_id,child_generation) "
                  "VALUES(?,?,?)");
    query.addBindValue(id);
    query.addBindValue(child);
    query.addBindValue(generation);
    if (!query.exec())
        return fail("storage_error", query.lastError().text());
    record.insert("execution_identity",
                  QJsonObject{{"child_session_id", child}, {"child_generation", generation}});
    record.insert("revision", expectedRevision + 1);
    record.insert("updated_at", QDateTime::currentMSecsSinceEpoch());
    query.prepare("UPDATE managed_jobs SET record=? WHERE task_id=?");
    query.addBindValue(QJsonDocument(record).toJson(QJsonDocument::Compact));
    query.addBindValue(id);
    if (!query.exec())
        return fail("storage_error", query.lastError().text());
    if (!database_.commit())
        return fail("storage_error", database_.lastError().text());
    return {{"ok", true}, {"task", record}, {"reused", false}};
}
} // namespace faifocode::daemon
