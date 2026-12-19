#!/usr/bin/env python3
"""Report retained FaifoCode journal usage by UTC week, team, role and provider."""

import argparse
from collections import Counter
from datetime import date, datetime, timedelta, timezone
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
       json_extract(e.payload, '$.usage_attribution') AS attribution,
       json_extract(e.payload, '$.provider') AS provider,
       json_extract(e.payload, '$.to') AS new_provider,
       json_extract(e.payload, '$.reason') AS reason,
       json_extract(e.payload, '$.compaction') AS compaction,
       json_extract(e.payload, '$.inputTokens') AS inputTokens,
       json_extract(e.payload, '$.cacheCreationInputTokens') AS cacheCreationInputTokens,
       json_extract(e.payload, '$.cacheReadInputTokens') AS cacheReadInputTokens,
       json_extract(e.payload, '$.outputTokens') AS outputTokens,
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
FROM events AS e
WHERE e.sent_at >= ? AND e.sent_at < ?
  AND e.event_type IN ('user.message', 'usage.session', 'session.provider_changed',
                       'session.context_reset', 'session.context_resumed', 'turn.completed')
  AND json_valid(e.payload)
ORDER BY e.session_id, e.generation, e.cursor
"""

ATTRIBUTION = """
SELECT tm.team_id,
       (SELECT json_extract(member.value, '$.role')
        FROM json_each(t.document, '$.members') AS member
        WHERE json_extract(member.value, '$.session_id') = s.id) AS role,
       coalesce(
           (SELECT json_extract(change.payload, '$.from') FROM events AS change
            WHERE change.session_id = s.id AND change.generation = s.generation
              AND change.event_type = 'session.provider_changed'
            ORDER BY change.cursor LIMIT 1),
           s.adapter
       ) AS provider
FROM sessions AS s
LEFT JOIN team_members AS tm ON tm.session_id = s.id
LEFT JOIN teams AS t ON t.id = tm.team_id
WHERE s.id = ? AND s.generation = ?
"""


def monday(day):
    return day - timedelta(days=day.weekday())


def report(connection, start, end, team):
    connection.row_factory = sqlite3.Row
    groups = {}
    session = None
    turn = None
    pending = None
    baseline = None

    def flush():
        if pending is None:
            return
        bucket, totals = pending
        if bucket is None:
            return
        if baseline is None or any(value < baseline[key] for key, value in totals.items()):
            bucket["unattributed_usage_samples"] += 1
            return
        bucket["usage_samples"] += 1
        for key, value in totals.items():
            bucket[key] = (bucket[key] or 0) + value - baseline[key]

    for event in connection.execute(EVENTS, (start.isoformat(), end.isoformat())):
        identity = (event["session_id"], event["generation"])
        sequence = event["turn_sequence"]
        kind = event["event_type"]
        if identity != session or sequence != turn or kind in (
            "session.provider_changed", "session.context_reset", "session.context_resumed"
        ):
            flush()
            if pending is not None:
                baseline = pending[1]
                pending = None
        if identity != session:
            session = identity
            legacy = connection.execute(ATTRIBUTION, identity).fetchone()
            provider = (legacy and legacy["provider"]) or "unknown"
            membership = str((legacy and legacy["team_id"]) or ""), (legacy and legacy["role"]) or ""
            exact = False
            baseline = None
        turn = sequence

        if kind == "session.provider_changed":
            provider = event["new_provider"] or "unknown"
            baseline = None
            continue
        if kind == "user.message" and event["attribution"]:
            attribution = json.loads(event["attribution"])
            membership = attribution["team_id"], attribution["role"]
            provider = attribution["provider"]
            exact = True
        if kind in ("session.context_reset", "session.context_resumed"):
            baseline = None
            provider = event["provider"] or provider
        if kind == "usage.session":
            # This journal event is emitted only by Claude.
            provider = "claude"
            totals = {key: event[field] for key, field in TOKEN_FIELDS.items()}
            complete = all(type(value) is int and value >= 0 for value in totals.values())
            sample = totals if complete else None
        if team is not None and membership[0] != team:
            if kind == "usage.session" and sample is not None:
                pending = None, sample
            continue
        week = monday(date.fromisoformat(event["sent_at"][:10])).isoformat()
        key = (week, *membership, provider)
        if key not in groups:
            groups[key] = {
                **dict(zip(("week_utc", "team_id", "role", "provider"), key)),
                **dict.fromkeys(TOKEN_FIELDS),
                "turns": 0, "usage_samples": 0, "unattributed_usage_samples": 0,
                "team_wake": 0, "historical_team_wake": 0, "idle_compaction": 0,
                "context_reset": Counter(), "context_resumed": Counter(),
                "historical_attribution": False,
            }
        bucket = groups[key]
        bucket["historical_attribution"] |= not exact
        if kind == "user.message":
            bucket["turns"] += 1
            if event["attribution"] and attribution["team_wake"]:
                bucket["team_wake"] += 1
            elif not event["attribution"] and membership[0] and event["historical_wake"]:
                bucket["historical_team_wake"] += 1
        elif kind == "usage.session":
            if sample is not None:
                pending = bucket, sample
        elif kind in ("session.context_reset", "session.context_resumed"):
            bucket[kind.split(".", 1)[1]][event["reason"] or "unknown"] += 1
        elif kind == "turn.completed" and event["compaction"] == "idle":
            bucket["idle_compaction"] += 1
    flush()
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
