#include "storage/BackgroundTaskLedger.h"
#include "storage/RemoteJobRows.h"

#include <QSqlError>
#include <QSqlQuery>
#include <limits>

namespace faifocode::daemon {
namespace {
QJsonObject failure(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}
bool terminal(const QString& state) {
    return state == "completed" || state == "failed" || state == "cancelled" ||
           state == "timed_out" || state == "interrupted";
}
} // namespace

QJsonObject BackgroundTaskLedger::changeImpl(const QString& id, qint64 expectedRevision,
                                             const BackgroundTaskChange& change) {
    if (!database_.transaction())
        return failure("storage_error", database_.lastError().text());
    const auto fail = [&](const QString& code, const QString& message) {
        database_.rollback();
        return failure(code, message);
    };
    if (const auto refused = remote_job_rows::changeRefusal(database_, id, change.state);
        !refused.isEmpty())
        return fail(refused, "A remote job changes only through its record.");
    auto record = task(id);
    if (record.contains("error_code"))
        return fail(record.value("error_code").toString(),
                    record.value("error_message").toString());
    const QString previous = record.value("state").toString();
    const qint64 revision = record.value("revision").toInteger();
    if (revision != expectedRevision)
        return fail("revision_conflict", "The task revision changed.");
    if (terminal(previous))
        return fail("terminal_immutable", "A terminal task cannot transition again.");
    if (revision == std::numeric_limits<qint64>::max())
        return fail("revision_exhausted", "Task revision exhausted.");
    bool allowed = false;
    const bool native = record.value("containment_mode") == "native_best_effort";
    if (change.state == "queued")
        allowed = previous == "queued" && change.permissionApproved;
    else if (change.state == "starting") {
        const auto registered = record.value("execution_identity").toObject();
        allowed = previous == "starting" && change.handshakeCommitted &&
                  !registered.value("executor_lease_identity").toString().isEmpty() &&
                  registered.value("executor_lease_identity") ==
                      change.executionIdentity.value("executor_lease_identity") &&
                  registered.value("directory") == change.executionIdentity.value("directory") &&
                  !change.executionIdentity.value("supervisor_identity")
                       .toObject()
                       .value("birth")
                       .toString()
                       .isEmpty();
    } else if (change.state == "running") {
        const auto identity = change.executionIdentity;
        const bool processIdentity =
            !identity.value("process_birth_identity").toString().isEmpty() &&
            !identity.value("executor_lease_identity").toString().isEmpty();
        const bool childIdentity = !identity.value("child_session_id").toString().isEmpty() &&
                                   identity.value("child_generation").toInteger() > 0;
        bool linkedChild = false;
        if (record.value("kind") == "agent" && childIdentity) {
            QSqlQuery child(database_);
            child.prepare("SELECT 1 FROM managed_job_children c JOIN sessions s "
                          "ON s.id=c.child_session_id AND s.generation=c.child_generation "
                          "WHERE c.task_id=? AND c.child_session_id=? AND c.child_generation=?");
            child.addBindValue(id);
            child.addBindValue(identity.value("child_session_id").toString());
            child.addBindValue(identity.value("child_generation").toInteger());
            if (!child.exec())
                return fail("storage_error", child.lastError().text());
            linkedChild = child.next();
        }
        const bool githubMonitor =
            record.value("kind") == "github" && identity.value("github_monitor").toBool();
        allowed =
            previous == "starting" && change.handshakeCommitted &&
            (record.value("kind") == "process" ? processIdentity : linkedChild || githubMonitor);
    } else if (change.state == "stopping")
        allowed = true;
    else if (change.state == "needs_attention")
        allowed = false; // Retired: the daemon settles cleanup itself and always ends the job.
    else if (change.state == "completed")
        // From stopping only when the daemon kept a real exit-0 result whose cleanup it could
        // not confirm (ADR 0127 4a).
        allowed =
            change.cleanupConfirmed &&
            (previous == "running" ||
             (previous == "stopping" && record.value("terminal_target").toString() == "completed"));
    else if (change.state == "failed") {
        const bool prelaunchFailure =
            change.reason == "permission_denied" || change.reason == "spawn_failed" ||
            change.reason == "approval_withdrawn" || change.reason == "worktree_replaced" ||
            change.reason == "handshake_failed";
        allowed =
            (previous == "running" && change.cleanupConfirmed) ||
            ((previous == "queued" || previous == "starting") && prelaunchFailure &&
             (change.neverLaunched || change.cleanupConfirmed)) ||
            (previous == "stopping" && record.value("terminal_target").toString() == "failed" &&
             change.cleanupConfirmed);
    } else if (change.state == "cancelled" || change.state == "timed_out")
        allowed = previous == "stopping" && change.cleanupConfirmed;
    else if (change.state == "interrupted")
        allowed = change.cleanupConfirmed;
    // A record left in needs_attention by an older daemon is ended by the startup migration,
    // never by a transition.
    if (previous == "needs_attention")
        allowed = false;
    if (!allowed)
        return fail("invalid_transition", "The transition lacks its required execution evidence.");
    if (record.value("kind") == "agent" && terminal(change.state)) {
        QSqlQuery descendants(database_);
        descendants.prepare(
            "SELECT 1 FROM managed_jobs WHERE json_extract(record,'$.parent_task_id')=? "
            "AND state NOT IN ('completed','failed','cancelled','timed_out','interrupted') LIMIT "
            "1");
        descendants.addBindValue(id);
        if (!descendants.exec())
            return fail("storage_error", descendants.lastError().text());
        if (descendants.next())
            return fail("execution_live",
                        "A managed agent cannot finish before its descendant jobs.");
        descendants.finish();
        descendants.prepare(
            "SELECT 1 FROM managed_job_children c WHERE c.task_id=? AND "
            "(EXISTS(SELECT 1 FROM managed_job_outbox o WHERE "
            "o.owner_session_id=c.child_session_id "
            "AND o.owner_generation=c.child_generation AND o.status='pending') OR "
            "EXISTS(SELECT 1 FROM managed_job_wakes w WHERE w.owner_session_id=c.child_session_id "
            "AND w.owner_generation=c.child_generation AND w.state IN ('accepted','dispatching'))) "
            "LIMIT 1");
        descendants.addBindValue(id);
        if (!descendants.exec())
            return fail("storage_error", descendants.lastError().text());
        if (descendants.next())
            return fail("execution_live",
                        "A managed child's completion continuations are still pending.");
    }
    if (record.value("containment_mode") == "cgroup_v2" && terminal(change.state) &&
        !change.neverLaunched && (!change.fullScopeVerified || change.cleanupStatus != "verified"))
        return fail("cleanup_pending", "The Linux domain has not been verified empty.");
    if (native && change.cleanupStatus == "verified" && !change.fullScopeVerified &&
        !change.groupVerified)
        return fail("invalid_cleanup_evidence",
                    "Native best-effort cleanup is not kernel verification.");
    if (!change.cleanupStatus.isEmpty() && change.cleanupStatus != "not_required" &&
        change.cleanupStatus != "pending" && change.cleanupStatus != "verified" &&
        change.cleanupStatus != "unverified" && change.cleanupStatus != "best_effort_complete")
        return fail("invalid_cleanup_evidence", "Unknown cleanup assurance level.");
    if ((!native && change.cleanupStatus == "best_effort_complete") ||
        (terminal(change.state) &&
         (change.cleanupStatus == "unverified" || change.cleanupStatus == "pending")))
        return fail("invalid_cleanup_evidence",
                    "The cleanup assurance cannot support this result.");
    const auto applied = applyTransition(id, record, revision, change,
                                         {native, record.value("executor_stopped").toBool()});
    if (!applied.value("ok").toBool()) {
        database_.rollback();
        return applied;
    }
    if (!database_.commit())
        return fail("storage_error", database_.lastError().text());
    return {{"ok", true}, {"task", task(id)}};
}

} // namespace faifocode::daemon
