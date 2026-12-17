#include "storage/BackgroundTaskLedger.h"
#include "runner/jobs/RemoteJobLabels.h"
#include "storage/BackgroundTaskPolledQueries.h"
#include "storage/RemoteJobRows.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <QVariant>
#include <utility>

namespace faifocode::daemon {
namespace {
QJsonObject failure(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}
QByteArray json(const QJsonObject& object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}
bool sameOwner(const QJsonObject& task, const BackgroundTaskOwner& owner) {
    return task.value("owner_session_id").toString() == owner.sessionId &&
           task.value("owner_generation").toInteger() == owner.generation;
}
bool currentOwner(QSqlDatabase database, const BackgroundTaskOwner& owner) {
    QSqlQuery query(database);
    query.prepare("SELECT 1 FROM sessions WHERE id=? AND generation=?");
    query.addBindValue(owner.sessionId);
    query.addBindValue(owner.generation);
    return query.exec() && query.next();
}
} // namespace

BackgroundTaskLedger::BackgroundTaskLedger(QSqlDatabase database,
                                           std::shared_ptr<StartReplyReservations> reservations)
    : database_(std::move(database)),
      startReplies_(reservations ? std::move(reservations)
                                 : std::make_shared<StartReplyReservations>()) {}

bool BackgroundTaskLedger::initialize(QString* error) {
    QSqlQuery query(database_);
    for (const auto& statement :
         {"CREATE TABLE IF NOT EXISTS managed_job_tombstones(owner_session_id TEXT NOT NULL,"
          "owner_generation INTEGER NOT NULL,client_request_id TEXT NOT NULL,spec_hash BLOB NOT "
          "NULL,"
          "task_id TEXT NOT NULL UNIQUE,expired_at INTEGER NOT NULL,defaults_snapshot BLOB NOT "
          "NULL,"
          "output_removed INTEGER NOT NULL DEFAULT 0,PRIMARY "
          "KEY(owner_session_id,owner_generation,client_request_id))",
          "CREATE TABLE IF NOT EXISTS managed_jobs (sequence INTEGER PRIMARY KEY AUTOINCREMENT,"
          "task_id TEXT NOT NULL UNIQUE, "
          "owner_session_id TEXT NOT NULL,owner_generation INTEGER NOT NULL,"
          "root_session_id TEXT NOT NULL,root_generation INTEGER NOT NULL,"
          "state TEXT NOT NULL,holds_slot INTEGER NOT NULL DEFAULT 0,"
          "parked INTEGER NOT NULL DEFAULT 0,resume_ready INTEGER NOT NULL DEFAULT 0,"
          "client_request_id TEXT NOT NULL,spec_fingerprint BLOB NOT NULL,"
          "record BLOB NOT NULL,UNIQUE(owner_session_id,owner_generation,client_request_id))",
          "CREATE INDEX IF NOT EXISTS managed_jobs_slots ON "
          "managed_jobs(holds_slot,root_session_id,root_generation)",
          "CREATE INDEX IF NOT EXISTS managed_jobs_descendants ON "
          "managed_jobs(json_extract(record,'$.parent_task_id'),state)",
          "CREATE INDEX IF NOT EXISTS managed_jobs_nonterminal ON managed_jobs(sequence) WHERE "
          "state NOT IN ('completed','failed','cancelled','timed_out','interrupted')",
          "CREATE TABLE IF NOT EXISTS managed_job_children(task_id TEXT PRIMARY KEY,"
          "child_session_id TEXT NOT NULL,child_generation INTEGER NOT NULL)",
          "CREATE TABLE IF NOT EXISTS managed_job_outbox (event_id TEXT PRIMARY KEY,"
          "task_id TEXT NOT NULL UNIQUE,owner_session_id TEXT NOT NULL,"
          "owner_generation INTEGER NOT NULL,payload BLOB NOT NULL,status TEXT NOT NULL,reason "
          "TEXT)",
          "CREATE TABLE IF NOT EXISTS managed_job_wakes (event_id TEXT PRIMARY KEY,"
          "owner_session_id TEXT NOT NULL,owner_generation INTEGER NOT NULL,"
          "turn_record BLOB NOT NULL,state TEXT NOT NULL)",
          // Owner notices of a nonterminal job (still queued). The event id
          // makes each one idempotent; the completion outbox keeps one event per task.
          "CREATE TABLE IF NOT EXISTS managed_job_notices (event_id TEXT PRIMARY KEY,"
          "task_id TEXT NOT NULL,kind TEXT NOT NULL,owner_session_id TEXT NOT NULL,"
          "owner_generation INTEGER NOT NULL,payload BLOB NOT NULL,status TEXT NOT NULL,"
          "reason TEXT)",
          "CREATE INDEX IF NOT EXISTS managed_job_notices_task ON managed_job_notices(task_id)",
          // The owner was told this completion or notice is held by its team. The journal drops
          // that notice once every client has read it, so the mark lives here.
          "CREATE TABLE IF NOT EXISTS managed_job_hold_notices(event_id TEXT PRIMARY KEY,"
          "task_id TEXT NOT NULL)",
          "CREATE INDEX IF NOT EXISTS managed_job_hold_notices_task ON "
          "managed_job_hold_notices(task_id)"}) {
        if (!query.exec(QLatin1String(statement))) {
            if (error)
                *error = query.lastError().text();
            return false;
        }
    }
    // Existing ledgers get these too; the first start after an update builds them once.
    for (const char* statement : background_task_sql::indexes) {
        if (!query.exec(QLatin1String(statement))) {
            if (error)
                *error = query.lastError().text();
            return false;
        }
    }
    if (!query.exec("CREATE TABLE IF NOT EXISTS managed_job_diagnostics(task_id TEXT NOT NULL,"
                    "revision INTEGER NOT NULL,issue TEXT NOT NULL,recorded_at INTEGER NOT NULL,"
                    "PRIMARY KEY(task_id,revision))")) {
        if (error)
            *error = query.lastError().text();
        return false;
    }
    if (!query.exec("CREATE TABLE IF NOT EXISTS managed_job_owner_fences ("
                    "owner_session_id TEXT NOT NULL,owner_generation INTEGER NOT NULL,"
                    "reason TEXT NOT NULL,PRIMARY KEY(owner_session_id,owner_generation))")) {
        if (error)
            *error = query.lastError().text();
        return false;
    }
    for (const auto& statement :
         {"CREATE TABLE IF NOT EXISTS managed_job_clock(singleton INTEGER PRIMARY KEY "
          "CHECK(singleton=1),revision INTEGER NOT NULL CHECK(typeof(revision)='integer' "
          "AND revision>0))",
          "INSERT OR IGNORE INTO managed_job_clock VALUES(1,1)",
          "CREATE TRIGGER IF NOT EXISTS managed_job_insert_clock AFTER INSERT ON managed_jobs "
          "BEGIN UPDATE managed_job_clock SET revision=revision+1; END",
          "CREATE TRIGGER IF NOT EXISTS managed_job_update_clock AFTER UPDATE ON managed_jobs "
          "BEGIN UPDATE managed_job_clock SET revision=revision+1; END",
          "CREATE TRIGGER IF NOT EXISTS managed_job_delete_clock AFTER DELETE ON managed_jobs "
          "BEGIN UPDATE managed_job_clock SET revision=revision+1; END",
          "CREATE TRIGGER IF NOT EXISTS managed_job_delivery_clock AFTER UPDATE ON "
          "managed_job_outbox BEGIN UPDATE managed_job_clock SET revision=revision+1; END"}) {
        if (!query.exec(QLatin1String(statement))) {
            if (error)
                *error = query.lastError().text();
            return false;
        }
    }
    if (!remote_job_rows::initialize(database_, error) || !migrateChildLinks(error) ||
        !initializeAgentLinks(error))
        return false;
    return migrateRetiredAttention(error);
}

// Older daemons parked a job whose cleanup could not be verified in needs_attention and waited
// for the user. The daemon now settles every job itself, so such a row ends here as interrupted,
// with its slot released and its former state kept in the internal diagnostics table.
bool BackgroundTaskLedger::migrateRetiredAttention(QString* error) {
    QSqlQuery rows(database_);
    if (!rows.exec("SELECT task_id,record FROM managed_jobs WHERE state='needs_attention'")) {
        if (error)
            *error = rows.lastError().text();
        return false;
    }
    QList<QPair<QString, QJsonObject>> retired;
    while (rows.next())
        retired.append({rows.value(0).toString(),
                        QJsonDocument::fromJson(rows.value(1).toByteArray()).object()});
    rows.finish();
    if (retired.isEmpty())
        return true;
    const auto fail = [&](const QString& message) {
        database_.rollback();
        if (error)
            *error = message;
        return false;
    };
    if (!database_.transaction())
        return fail(database_.lastError().text());
    const auto now = QDateTime::currentMSecsSinceEpoch();
    QSqlQuery query(database_);
    for (auto& [id, record] : retired) {
        const auto revision = record.value("revision").toInteger() + 1;
        const auto issue = record.value("error").toString("unverified_before_upgrade");
        record.insert("state", "interrupted");
        record.insert("reason", "daemon_upgrade");
        record.insert("revision", revision);
        record.insert("updated_at", now);
        record.insert("ended_at", now);
        record.insert("cleanup_status", "best_effort_complete");
        record.insert("executor_stopped", true);
        record.insert("slot_held", false);
        record.insert("parked", false);
        record.remove("manual_guidance");
        record.remove("cleanup_verification");
        record.insert("completion_event_id", id + ":" + QString::number(revision));
        query.prepare("UPDATE managed_jobs SET record=?,state='interrupted',holds_slot=0,"
                      "parked=0 WHERE task_id=?");
        query.addBindValue(json(record));
        query.addBindValue(id);
        if (!query.exec())
            return fail(query.lastError().text());
        // The owner was told when the incident began; the migration wakes no one.
        query.prepare("INSERT OR IGNORE INTO managed_job_outbox(event_id,task_id,owner_session_id,"
                      "owner_generation,payload,status,reason) VALUES(?,?,?,?,?,'suppressed',"
                      "'daemon_upgrade')");
        query.addBindValue(record.value("completion_event_id").toString());
        query.addBindValue(id);
        query.addBindValue(record.value("owner_session_id").toString());
        query.addBindValue(record.value("owner_generation").toInteger());
        query.addBindValue(
            json({{"task_id", id}, {"state", "interrupted"}, {"output_reference", id}}));
        if (!query.exec())
            return fail(query.lastError().text());
        query.prepare("INSERT OR REPLACE INTO managed_job_diagnostics(task_id,revision,issue,"
                      "recorded_at) VALUES(?,?,?,?)");
        query.addBindValue(id);
        query.addBindValue(revision);
        query.addBindValue("migrated_" + issue);
        query.addBindValue(now);
        if (!query.exec())
            return fail(query.lastError().text());
        if (const auto superseded = supersedeNotices(id); !superseded.value("ok").toBool())
            return fail(superseded.value("error_message").toString());
        qWarning("Background task %s left the retired attention state; ended as interrupted.",
                 qUtf8Printable(id));
    }
    // A remote job's own record follows its task.
    if (!query.exec(
            "UPDATE remote_jobs SET record=json_set(CAST(record AS TEXT),'$.state','interrupted',"
            "'$.reason','daemon_upgrade','$.cleanupStatus','unverified') WHERE "
            "json_extract(CAST(record AS TEXT),'$.state')='needs_attention'"))
        return fail(query.lastError().text());
    if (!database_.commit())
        return fail(database_.lastError().text());
    return true;
}

QJsonObject BackgroundTaskLedger::task(const QString& taskId) const {
    QSqlQuery query(database_);
    query.prepare("SELECT j.record,o.event_id,o.status,o.reason FROM managed_jobs j "
                  "LEFT JOIN managed_job_outbox o ON o.task_id=j.task_id WHERE j.task_id=?");
    query.addBindValue(taskId);
    if (!query.exec())
        return failure("storage_error", query.lastError().text());
    if (!query.next())
        return failure("task_not_found", "This task does not exist.");
    auto record = QJsonDocument::fromJson(query.value(0).toByteArray()).object();
    if (record.value("schema_version").toInt() != 1 ||
        record.value("task_id").toString() != taskId || record.value("revision").toInteger() <= 0)
        return failure("storage_error", "The task record is corrupt or has an unsupported schema.");
    if (!query.value(1).isNull())
        record.insert("completion",
                      QJsonObject{{"event_id", query.value(1).toString()},
                                  {"status", query.value(2).toString()},
                                  {"reason", query.value(3).isNull()
                                                 ? QJsonValue(QJsonValue::Null)
                                                 : QJsonValue(query.value(3).toString())}});
    return record;
}

QJsonObject BackgroundTaskLedger::get(const QString& taskId, const BackgroundTaskOwner& owner,
                                      bool localAdministration) const {
    if (!localAdministration && !currentOwner(database_, owner))
        return failure("stale_owner", "The owner generation is no longer current.");
    auto record = task(taskId);
    if (record.contains("error_code"))
        return record;
    if (!sameOwner(record, owner))
        return failure("task_not_found", "This task does not belong to this owner generation.");
    return {{"ok", true}, {"task", record}};
}

QJsonObject BackgroundTaskLedger::create(const BackgroundTaskIntent& intent) {
    if (intent.runsOn && !runner::jobs::isValidRunsOn(*intent.runsOn))
        return failure("invalid_labels", "The runner labels are not valid.");
    if (intent.owner.sessionId.isEmpty() || intent.owner.generation <= 0 ||
        intent.clientRequestId.isEmpty() || intent.specFingerprint.isEmpty() ||
        (intent.kind != "process" && intent.kind != "agent" && intent.kind != "github") ||
        intent.timeoutMs <= 0)
        return failure("invalid_request", "Incomplete accepted task intent.");
    const auto existing = retry(intent);
    if (!existing.value("ok").toBool() || !existing.value("task").isNull())
        return existing;
    if (!database_.transaction())
        return failure("storage_error", database_.lastError().text());
    const auto fail = [&](const QString& code, const QString& message) {
        database_.rollback();
        return failure(code, message);
    };
    if (!currentOwner(database_, intent.owner))
        return fail("stale_owner", "The owner generation is no longer current.");
    QSqlQuery query(database_);
    query.prepare("SELECT task_id,spec_fingerprint FROM managed_jobs WHERE "
                  "owner_session_id=? AND owner_generation=? AND client_request_id=?");
    query.addBindValue(intent.owner.sessionId);
    query.addBindValue(intent.owner.generation);
    query.addBindValue(intent.clientRequestId);
    if (!query.exec())
        return fail("storage_error", query.lastError().text());
    if (query.next()) {
        const QString id = query.value(0).toString();
        const bool matches =
            query.value(1).toByteArray() ==
            remote_job_rows::fingerprint(intent.specFingerprint, intent.runsOn, intent.timeoutMs);
        query.finish();
        database_.rollback();
        if (!matches)
            return failure("idempotency_conflict", "This request key has a different task spec.");
        return {{"ok", true}, {"task", task(id)}, {"reused", true}};
    }
    query.finish();
    QString refusal;
    if (const auto code = continuationRefusal(intent, &refusal); !code.isEmpty())
        return fail(code, refusal);
    if (!query.exec(
            "SELECT sum(state='queued'),sum(state NOT IN "
            "('completed','failed','cancelled','timed_out','interrupted')) FROM managed_jobs"))
        return fail("storage_error", query.lastError().text());
    if (!query.next())
        return fail("storage_error", "The task admission counts could not be read.");
    if (query.value(0).toLongLong() >= 100 || query.value(1).toLongLong() >= 116)
        return fail("resource_exhausted",
                    "The background task queue or nonterminal capacity is full.");
    query.finish();
    QString rootSession = intent.owner.sessionId;
    qint64 rootGeneration = intent.owner.generation;
    QString parentTask;
    query.prepare("SELECT j.root_session_id,j.root_generation,j.task_id,c.child_generation,j.state "
                  "FROM managed_job_children c LEFT JOIN managed_jobs j ON j.task_id=c.task_id "
                  "WHERE c.child_session_id=? ORDER BY c.rowid DESC LIMIT 1");
    query.addBindValue(intent.owner.sessionId);
    if (!query.exec())
        return fail("storage_error", query.lastError().text());
    if (query.next()) {
        if (query.value(3).toLongLong() != intent.owner.generation ||
            (query.value(4).toString() != "starting" && query.value(4).toString() != "running"))
            return fail("stale_owner", "The managed child's parent is no longer executing.");
        rootSession = query.value(0).toString();
        rootGeneration = query.value(1).toLongLong();
        parentTask = query.value(2).toString();
    }
    query.finish();
    if (!currentOwner(database_, {rootSession, rootGeneration, {}}))
        return fail("stale_owner", "The root owner generation is no longer current.");
    const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QJsonObject record{
        {"task_id", id},
        {"schema_version", 1},
        {"owner_session_id", intent.owner.sessionId},
        {"owner_generation", intent.owner.generation},
        {"originating_turn_id", intent.owner.turnId},
        {"root_owner_session_id", rootSession},
        {"root_owner_generation", rootGeneration},
        {"parent_task_id",
         parentTask.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(parentTask)},
        {"kind", intent.kind},
        {"title", intent.title},
        {"state", "queued"},
        {"containment_mode", intent.kind == "process" ? QJsonValue(intent.containmentMode)
                                                      : QJsonValue(QJsonValue::Null)},
        {"cleanup_status", "not_required"},
        {"executor_stopped", true},
        {"revision", 1},
        {"created_at", now},
        {"updated_at", now},
        {"timeout_ms", intent.timeoutMs},
        {"on_completion", intent.requestPayload.value("on_completion").toString("resume")},
        {"execution", intent.executionMetadata},
        {"permission_approved", false},
        {"exit_code", QJsonValue::Null},
        {"error", QJsonValue::Null},
        {"reason", QJsonValue::Null},
        {"output_cursor", QJsonValue::Null},
        {"output_size", 0},
        {"output_truncated", false},
        {"completion_event_id", QJsonValue::Null},
        {"execution_identity", QJsonObject{}},
        {"completion", QJsonValue::Null}};
    if (const auto continued = intent.executionMetadata.value("continues_task_id");
        continued.isString())
        record.insert("continues_task_id", continued);
    query.prepare(
        "INSERT INTO managed_jobs(task_id,owner_session_id,owner_generation,"
        "client_request_id,spec_fingerprint,record,root_session_id,root_generation,state) "
        "VALUES(?,?,?,?,?,?,?,?,'queued')");
    query.addBindValue(id);
    query.addBindValue(intent.owner.sessionId);
    query.addBindValue(intent.owner.generation);
    query.addBindValue(intent.clientRequestId);
    query.addBindValue(
        remote_job_rows::fingerprint(intent.specFingerprint, intent.runsOn, intent.timeoutMs));
    query.addBindValue(json(record));
    query.addBindValue(rootSession);
    query.addBindValue(rootGeneration);
    if (!query.exec())
        return fail("storage_error", query.lastError().text());
    QString reserveError;
    if (intent.runsOn &&
        !remote_job_rows::reserve(database_, id, *intent.runsOn, intent.timeoutMs, &reserveError))
        return fail("storage_error", reserveError);
    if (!database_.commit())
        return fail("storage_error", database_.lastError().text());
    return {{"ok", true}, {"task", record}, {"reused", false}};
}

QJsonObject BackgroundTaskLedger::change(const QString& id, qint64 expectedRevision,
                                         const BackgroundTaskChange& change) {
    return changeImpl(id, expectedRevision, change);
}

} // namespace faifocode::daemon
