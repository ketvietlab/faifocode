#pragma once

// The ledger reads the daemon polls while any background task lives (every 250 ms) or a
// completion waits for its owner (every 500 ms). The ledger keeps every finished job, completion
// and wake, so each read must reach only the rows still in play through an index; a scan would
// grow with the whole history and cost the idle daemon CPU. BackgroundTaskLedgerTest checks the
// query plan of each.
namespace faifocode::daemon::background_task_sql {

// The first eligible job: queued and approved, or a parked job ready to resume. Its first term
// is, character for character, the WHERE clause of the managed_jobs_nonterminal partial index:
// SQLite uses that index only for a query that repeats it.
inline constexpr char claimNext[] =
    "SELECT j.task_id,j.record,j.parked FROM managed_jobs j "
    "JOIN sessions s ON s.id=j.owner_session_id AND s.generation=j.owner_generation "
    "JOIN sessions r ON r.id=j.root_session_id AND r.generation=j.root_generation "
    "WHERE j.state NOT IN ('completed','failed','cancelled','timed_out','interrupted') AND "
    "NOT EXISTS(SELECT 1 FROM remote_jobs x WHERE x.task_id=j.task_id) AND "
    "((j.state='queued' AND json_extract(j.record,'$.permission_approved')=1) "
    "OR (j.parked=1 AND j.resume_ready=1 AND j.state='running')) AND "
    "json_extract(j.record,'$.created_at')+json_extract(j.record,'$.timeout_ms')>? AND "
    "(SELECT count(*) FROM managed_jobs active WHERE active.holds_slot=1 "
    "AND active.root_session_id=j.root_session_id AND "
    "active.root_generation=j.root_generation)<? AND "
    // One worktree setup at a time on this machine, whichever conversation asked for it.
    "(json_extract(j.record,'$.execution.worktree_setup') IS NULL OR "
    "NOT EXISTS(SELECT 1 FROM managed_jobs setup WHERE setup.holds_slot=1 "
    "AND json_extract(setup.record,'$.execution.worktree_setup') IS NOT NULL)) "
    "ORDER BY j.sequence LIMIT 1";

// Accepted wakes, after a rowid, through managed_job_wakes_state.
inline constexpr char wakePage[] =
    "SELECT w.rowid,w.event_id,w.owner_session_id,w.owner_generation,w.turn_record,"
    "f.reason,o.reason FROM managed_job_wakes w "
    "LEFT JOIN managed_job_owner_fences f ON f.owner_session_id=w.owner_session_id "
    "AND f.owner_generation=w.owner_generation "
    "LEFT JOIN managed_job_outbox o ON o.event_id=w.event_id "
    "WHERE w.state='accepted' AND w.rowid>? ORDER BY w.rowid LIMIT 100";

// Pending completions, after a rowid, through managed_job_outbox_status.
inline constexpr char completionPage[] =
    "SELECT o.rowid,o.event_id,o.owner_session_id,o.owner_generation,o.payload,"
    "f.reason,o.reason FROM managed_job_outbox o "
    "LEFT JOIN managed_job_owner_fences f ON f.owner_session_id=o.owner_session_id "
    "AND f.owner_generation=o.owner_generation "
    "WHERE o.status='pending' AND o.rowid>? ORDER BY o.rowid LIMIT 100";

// Pending owner notices, after a rowid, through managed_job_notices_status.
inline constexpr char noticePage[] =
    "SELECT rowid,event_id,owner_session_id,owner_generation,payload FROM "
    "managed_job_notices WHERE status='pending' AND rowid>? ORDER BY rowid LIMIT 100";

// The indexes above. A row's rowid ends every SQLite index, so status=? AND rowid>? ORDER BY
// rowid is a range of the index.
inline constexpr const char* indexes[] = {
    "CREATE INDEX IF NOT EXISTS managed_job_wakes_state ON managed_job_wakes(state)",
    "CREATE INDEX IF NOT EXISTS managed_job_outbox_status ON managed_job_outbox(status)",
    "CREATE INDEX IF NOT EXISTS managed_job_notices_status ON managed_job_notices(status)",
};

// Where jobs work whose files must stay as they are. A GitHub watch reads none, and an isolated
// agent works in a worktree of its own.
inline constexpr char liveDirectories[] =
    "SELECT DISTINCT json_extract(record,'$.execution.cwd') FROM managed_jobs WHERE state NOT IN "
    "('completed','failed','cancelled','timed_out','interrupted') "
    "AND json_extract(record,'$.kind')<>'github' "
    "AND COALESCE(json_extract(record,'$.execution.isolation'),'none')<>'worktree'";

} // namespace faifocode::daemon::background_task_sql
