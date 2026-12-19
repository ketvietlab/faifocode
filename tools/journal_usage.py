#!/usr/bin/env python3
"""Report retained FaifoCode journal usage by UTC week, team, role and provider."""

import argparse
from collections import Counter
from datetime import date, datetime, timedelta, timezone
from itertools import groupby
import json
from pathlib import Path
import sqlite3


TOKEN_FIELDS = {
    "uncached_input": "inputTokens",
    "cache_write": "cacheCreationInputTokens",
    "cache_read": "cacheReadInputTokens",
    "output": "outputTokens",
}

# Read only accounting fields. Transcript text, tool arguments and message bodies
# are never returned by this query.
EVENTS = """
SELECT e.session_id, e.generation, e.turn_sequence, e.sent_at, e.event_type,
       e.source,
       json_extract(e.payload, '$.origin') AS origin,
       json_extract(e.payload, '$.status') AS status,
       json_type(e.payload, '$.schedule_id') AS scheduled,
       json_type(e.payload, '$.user_release_id') AS user_release,
       CASE WHEN json_type(e.payload, '$.tokenUsage.total') = 'object'
            THEN json_extract(e.payload, '$.tokenUsage.total') END AS codex_total,
       CASE WHEN json_type(e.payload, '$.tokenUsage.last.totalTokens') = 'integer'
            THEN json_extract(e.payload, '$.tokenUsage.last.totalTokens') END AS occupancy,
       json_extract(e.payload, '$.usage_attribution') AS attribution,
       json_extract(e.payload, '$.provider') AS provider,
       json_extract(e.payload, '$.to') AS new_provider,
       json_extract(e.payload, '$.reason') AS reason,
       json_extract(e.payload, '$.compaction') AS compaction,
       CASE WHEN json_type(e.payload, '$.inputTokens') = 'integer'
            THEN json_extract(e.payload, '$.inputTokens') END AS inputTokens,
       CASE WHEN json_type(e.payload, '$.cacheCreationInputTokens') = 'integer'
            THEN json_extract(e.payload, '$.cacheCreationInputTokens') END AS cacheCreationInputTokens,
       CASE WHEN json_type(e.payload, '$.cacheReadInputTokens') = 'integer'
            THEN json_extract(e.payload, '$.cacheReadInputTokens') END AS cacheReadInputTokens,
       CASE WHEN json_type(e.payload, '$.outputTokens') = 'integer'
            THEN json_extract(e.payload, '$.outputTokens') END AS outputTokens,
       (json_extract(e.payload, '$.origin') = 'agent'
        AND json_type(e.payload, '$.user_release_id') IS NULL
        AND json_array_length(e.payload, '$.agent_messages') > 0
        AND NOT EXISTS (
            SELECT 1 FROM json_each(e.payload, '$.agent_messages') AS message
            WHERE coalesce(json_extract(message.value, '$.kind'), '') NOT IN (
                'digest', 'assignment', 'planning_assignment', 'planning_review',
                'review', 'dependency_resume', 'team'
            )
        )) AS historical_wake
FROM retained AS e
ORDER BY e.session_id, e.generation, e.cursor
"""

# Prefer the valid delivery copy when both tables retain the same event.
RETAINED = """
SELECT session_id, generation, cursor, event_type, payload, sent_at, turn_sequence,
       '{table}' AS source
FROM {table} AS e
WHERE e.sent_at < ?
  AND (e.event_type IN ('user.message', 'usage.session', 'usage.context',
                        'session.provider_changed', 'session.context_reset',
                        'session.context_resumed', 'runtime.stopped', 'turn.started', 'turn.completed')
       OR (e.event_type = 'item.completed'
           AND CASE WHEN json_valid(e.payload)
               THEN json_extract(e.payload, '$.item_type') END = 'contextCompaction'))
  AND json_valid(e.payload)
{dedup}
"""

DEDUP = """
AND NOT EXISTS (
    SELECT 1 FROM events AS delivery
    WHERE delivery.session_id = e.session_id AND delivery.generation = e.generation
      AND delivery.cursor = e.cursor AND json_valid(delivery.payload)
)
"""

ATTRIBUTION = """
SELECT tm.team_id, s.adapter,
       (SELECT json_extract(member.value, '$.role')
        FROM json_each(t.document, '$.members') AS member
        WHERE json_extract(member.value, '$.session_id') = s.id) AS role
FROM sessions AS s
LEFT JOIN team_members AS tm ON tm.session_id = s.id
LEFT JOIN teams AS t ON t.id = tm.team_id
WHERE s.id = ? AND s.generation = ?
"""

CONTEXT_MARKERS = {"session.context_reset", "session.context_resumed"}
BOUNDARIES = CONTEXT_MARKERS | {"session.provider_changed", "runtime.stopped"}


def monday(day):
    return day - timedelta(days=day.weekday())


def count(value):
    return value if type(value) is int and value >= 0 else None


def token_snapshot(event, provider):
    if provider == "claude" and event["event_type"] == "usage.session":
        totals = {key: count(event[field]) for key, field in TOKEN_FIELDS.items()}
        return totals if all(value is not None for value in totals.values()) else None
    if provider != "codex" or not event["codex_total"]:
        return None
    totals = json.loads(event["codex_total"])
    inputs = count(totals.get("inputTokens"))
    cached = count(totals.get("cachedInputTokens"))
    uncached = inputs - cached if inputs is not None and cached is not None else None
    if uncached is not None and uncached < 0:
        cached = uncached = None
    output = count(totals.get("outputTokens"))
    if cached is None and output is None:
        return None
    return {"uncached_input": uncached, "cache_read": cached, "cache_write": None,
            "output": output}


def wake_source(event, attribution, team):
    if event["compaction"]:
        return "compaction"
    if attribution and attribution["team_wake"]:
        return "team_recorded"
    if not attribution and team and event["historical_wake"]:
        return "team_inferred"
    if event["scheduled"]:
        return "schedule"
    if event["user_release"]:
        return "user_release"
    if event["origin"] == "agent":
        return "agent" if attribution else "agent_unclassified"
    return "user" if attribution else "unclassified"


def new_bucket(key):
    return {
        **dict(zip(("week_utc", "team_id", "role", "provider"), key)),
        **dict.fromkeys(TOKEN_FIELDS),
        "turns": 0, "usage_samples": 0, "unattributed_usage_samples": 0,
        "team_wake": 0, "historical_team_wake": 0, "idle_compaction": 0,
        "context_reset": Counter(), "context_resumed": Counter(),
        "historical_attribution": False,
        "coverage": {
            "retained_events": Counter(), "observed_turns": 0, "turns_with_snapshot": 0,
            "turns_with_occupancy": 0, "measured_turns_by_counter": dict.fromkeys(TOKEN_FIELDS, 0),
        },
        "wake_sources": Counter(),
        "compaction_context": {
            "turns_with_marker": 0, "paired_turns": 0,
            "before_tokens": None, "after_tokens": None, "reduction_tokens": None,
        },
    }


def record_turn(bucket, snapshot, baseline, occupancy, compact, before, after):
    coverage = bucket["coverage"]
    coverage["observed_turns"] += 1
    coverage["turns_with_occupancy"] += occupancy is not None
    if snapshot is not None:
        coverage["turns_with_snapshot"] += 1
        # A decrease in any reported cumulative field invalidates the common epoch.
        delta = {key: value - baseline[key] for key, value in snapshot.items()
                 if baseline is not None and baseline[key] is not None and value is not None}
        if delta and min(delta.values()) >= 0:
            bucket["usage_samples"] += 1
            for key, value in delta.items():
                bucket[key] = (bucket[key] or 0) + value
                coverage["measured_turns_by_counter"][key] += 1
        else:
            bucket["unattributed_usage_samples"] += 1
    if compact:
        comparison = bucket["compaction_context"]
        comparison["turns_with_marker"] += 1
        if before is not None and after is not None:
            comparison["paired_turns"] += 1
            for key, value in (("before_tokens", before), ("after_tokens", after),
                               ("reduction_tokens", before - after)):
                comparison[key] = (comparison[key] or 0) + value


def turn_segments(events):
    """A lifecycle marker breaks the accounting epoch even at the same sequence."""
    for sequence, rows in groupby(events, key=lambda row: row["turn_sequence"]):
        segment = []
        for row in rows:
            if row["event_type"] in BOUNDARIES:
                if segment:
                    yield sequence, segment
                    segment = []
                yield sequence, [row]
            else:
                segment.append(row)
        if segment:
            yield sequence, segment


def report(connection, start, end, team):
    connection.row_factory = sqlite3.Row
    # A single read transaction keeps catalog fallback and both event tables consistent.
    if not connection.in_transaction:
        connection.execute("BEGIN")
    has_replay = connection.execute(
        "SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = 'replay_events'"
    ).fetchone()
    retained = [RETAINED.format(table="events", dedup="")]
    if has_replay:
        retained.append(RETAINED.format(table="replay_events", dedup=DEDUP))
    events = connection.execute(
        "WITH retained AS (" + " UNION ALL ".join(retained) + ") " + EVENTS,
        (end.isoformat(),) * len(retained))
    groups = {}
    for identity, rows in groupby(events, key=lambda row: (row["session_id"], row["generation"])):
        legacy = connection.execute(ATTRIBUTION, identity).fetchone()
        legacy_provider = (legacy and legacy["adapter"]) or "unknown"
        # Catalog adapter is the latest one. A retained switch can recover the initial adapter.
        initial_provider = connection.execute(
            "WITH retained AS (" + " UNION ALL ".join(retained) + ") "
            "SELECT json_extract(payload, '$.from') FROM retained "
            "WHERE session_id = ? AND generation = ? AND event_type = 'session.provider_changed' "
            "ORDER BY cursor LIMIT 1", (date.max.isoformat(),) * len(retained) + identity).fetchone()
        provider = (initial_provider and initial_provider[0]) or legacy_provider
        legacy_membership = (str((legacy and legacy["team_id"]) or ""),
                             (legacy and legacy["role"]) or "")
        membership = legacy_membership
        exact_sequence = None
        stopped_sequence = None
        previous_sequence, previous_snapshot, previous_occupancy = None, None, None

        for sequence, segment in turn_segments(rows):
            first = segment[0]
            kind = first["event_type"]
            prompt = next((row for row in segment if row["event_type"] == "user.message"), None)
            attribution = json.loads(prompt["attribution"]) if prompt and prompt["attribution"] else None
            prior_provider = provider
            if attribution:
                membership = str(attribution["team_id"]), attribution["role"]
                provider = attribution["provider"]
                exact_sequence = sequence
            elif sequence != exact_sequence or prompt is not None:
                membership = legacy_membership
                exact_sequence = None
            if kind == "session.provider_changed":
                provider = first["new_provider"] or "unknown"
                exact_sequence = None
            elif kind in CONTEXT_MARKERS:
                provider = first["provider"] or provider
            elif any(row["event_type"] == "usage.session" for row in segment):
                provider = "claude"
            elif any(row["codex_total"] for row in segment):
                provider = "codex"
            adjacent = (sequence > 0 and previous_sequence == sequence - 1
                        and provider == prior_provider)
            anchor = prompt if prompt is not None else first
            day = date.fromisoformat(anchor["sent_at"][:10])
            bucket = None
            if start <= day < end and (team is None or membership[0] == team):
                key = (monday(day).isoformat(), *membership, provider)
                bucket = groups.get(key)
                if bucket is None:
                    bucket = groups[key] = new_bucket(key)
                bucket["historical_attribution"] |= exact_sequence != sequence
                bucket["coverage"]["retained_events"].update(row["source"] for row in segment)
            if kind in BOUNDARIES:
                previous_sequence, previous_snapshot, previous_occupancy = None, None, None
                if kind == "runtime.stopped":
                    stopped_sequence = sequence
                if bucket is not None and kind in CONTEXT_MARKERS:
                    bucket[kind.split(".", 1)[1]][first["reason"] or "unknown"] += 1
                continue
            if sequence == stopped_sequence:
                # A late event for the stopped turn cannot seed the next runtime.
                continue

            snapshot = occupancy = before = after = None
            baseline = previous_snapshot if adjacent else None
            last_counters = {key: value for key, value in (baseline or {}).items()
                             if value is not None}
            idle = any(row["compaction"] == "idle" for row in segment)
            marker = False
            idle_completed = False
            for row in segment:
                sample = token_snapshot(row, provider)
                if sample is not None:
                    present = {key: value for key, value in sample.items() if value is not None}
                    if any(value < last_counters.get(key, value) for key, value in present.items()):
                        # A recovered final value can look monotonic across an earlier reset.
                        baseline = None
                        last_counters.clear()
                    last_counters.update(present)
                    snapshot = sample
                if row["event_type"] == "item.completed":
                    if not marker:
                        before = occupancy
                        if idle and before is None and adjacent:
                            before = previous_occupancy
                    else:
                        after = None
                    marker = True
                if (idle and row["event_type"] == "turn.completed"
                        and row["status"] == "completed"):
                    idle_completed = True
                    if not marker and adjacent:
                        before = previous_occupancy
                used = count(row["occupancy"])
                if used is not None:
                    occupancy = used
                    if after is None and (marker or idle_completed):
                        after = used

            if bucket is not None:
                if prompt:
                    bucket["turns"] += 1
                    wake = wake_source(prompt, attribution, membership[0])
                    bucket["wake_sources"][wake] += 1
                    bucket["team_wake"] += wake == "team_recorded"
                    bucket["historical_team_wake"] += wake == "team_inferred"
                bucket["idle_compaction"] += any(
                    row["event_type"] == "turn.completed" and row["compaction"] == "idle"
                    for row in segment)
                if sequence > 0:
                    record_turn(bucket, snapshot, baseline,
                                occupancy, idle or marker, before, after)
            previous_sequence, previous_snapshot = sequence, snapshot
            previous_occupancy = occupancy
            if (marker or idle_completed) and after is None:
                previous_occupancy = None
    return [groups[key] for key in sorted(groups)]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("journal", type=Path, help="path to the SQLite LocalJournal")
    parser.add_argument("--weeks", type=int, default=4)
    parser.add_argument("--end", type=date.fromisoformat,
                        help="exclusive UTC date (default: tomorrow)")
    parser.add_argument("--team", help="include only this numeric team ID")
    args = parser.parse_args()
    if not 1 <= args.weeks <= 52:
        parser.error("--weeks must be between 1 and 52")
    end = args.end or datetime.now(timezone.utc).date() + timedelta(days=1)
    start = monday(end - timedelta(days=1)) - timedelta(weeks=args.weeks - 1)
    try:
        with sqlite3.connect(args.journal.resolve().as_uri() + "?mode=ro", uri=True) as connection:
            result = report(connection, start, end, args.team)
    except (sqlite3.Error, ValueError, KeyError) as error:
        parser.exit(1, f"Could not read usage from the journal: {error}\n")
    print(json.dumps({"since": start.isoformat(), "until": end.isoformat(), "groups": result},
                     indent=2))


if __name__ == "__main__":
    main()
