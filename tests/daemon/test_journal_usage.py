import json
from pathlib import Path
import sqlite3
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest


TOOL = Path(__file__).resolve().parents[2] / "tools" / "journal_usage.py"


SCHEMA = """
CREATE TABLE sessions (id, generation, adapter);
CREATE TABLE team_members (session_id, team_id);
CREATE TABLE teams (id, document);
CREATE TABLE events (session_id, generation, cursor, event_type, payload, sent_at,
                     turn_sequence, PRIMARY KEY (session_id, generation, cursor));
CREATE TABLE replay_events (session_id, generation, cursor, event_type, payload, sent_at,
                            turn_sequence, PRIMARY KEY (session_id, generation, cursor));
"""


class JournalUsageTest(unittest.TestCase):
    def test_weekly_deltas_counts_and_missing_usage(self):
        with TemporaryDirectory() as directory:
            path = Path(directory) / "journal with spaces.sqlite3"
            with sqlite3.connect(path) as connection:
                connection.executescript("""
                    CREATE TABLE sessions (id, generation, adapter);
                    CREATE TABLE team_members (session_id, team_id);
                    CREATE TABLE teams (id, document);
                    CREATE TABLE events (session_id, generation, cursor, event_type,
                                         payload, sent_at, turn_sequence);
                    INSERT INTO sessions VALUES ('conversation', 1, 'codex');
                    INSERT INTO team_members VALUES ('conversation', 99);
                """)
                cursor = 0

                def event(day, sequence, kind, **payload):
                    nonlocal cursor
                    cursor += 1
                    connection.execute("INSERT INTO events VALUES (?, 1, ?, ?, ?, ?, ?)",
                                       ("conversation", cursor, kind, json.dumps(payload),
                                        f"2026-12-{day:02d}T00:00:00.000Z", sequence))

                def sample(day, turn, tokens):
                    event(day, turn, "usage.session", inputTokens=tokens, outputTokens=tokens,
                          cacheCreationInputTokens=tokens, cacheReadInputTokens=tokens)

                attrib = {"team_id": "17", "role": "reviewer", "provider": "claude",
                           "team_wake": True}
                event(12, 1, "user.message", usage_attribution=attrib, text="private fixture")
                sample(12, 1, 100)
                event(14, 2, "user.message", usage_attribution=attrib)
                sample(14, 2, 110)
                sample(14, 2, 115)
                event(14, 2, "turn.completed", compaction="idle")
                event(14, 2, "session.context_reset", reason="task_changed")
                event(14, 3, "user.message", usage_attribution=attrib)
                sample(14, 3, 8)
                event(15, 3, "session.context_resumed", reason="task_returned")
                event(15, 3, "session.provider_changed", **{"from": "claude", "to": "codex"})
                event(15, 4, "user.message",
                      usage_attribution=dict(attrib, provider="codex", team_wake=False))
                event(15, 5, "user.message", origin="agent", agent_messages=[{"kind": "team"}])

            before = path.read_bytes()
            result = subprocess.check_output(
                [sys.executable, str(TOOL), str(path), "--end", "2026-12-19",
                 "--weeks", "2", "--team", "17"], text=True)
            self.assertEqual(path.read_bytes(), before)
            self.assertNotIn("private fixture", result)
            earlier, claude, codex = json.loads(result)["groups"]
            self.assertIsNone(earlier["output"])
            self.assertEqual(claude["uncached_input"], 15)
            self.assertEqual(claude["cache_write"], 15)
            self.assertEqual(claude["cache_read"], 15)
            self.assertEqual(claude["output"], 15)
            self.assertEqual(claude["team_wake"], 2)
            self.assertEqual(claude["idle_compaction"], 1)
            self.assertEqual(claude["context_reset"], {"task_changed": 1})
            self.assertEqual(claude["context_resumed"], {"task_returned": 1})
            self.assertEqual(claude["unattributed_usage_samples"], 1)
            self.assertFalse(claude["historical_attribution"])
            self.assertEqual(claude["wake_sources"], {"team_recorded": 2})
            self.assertEqual(claude["coverage"]["turns_with_snapshot"], 2)
            compact = claude["compaction_context"]
            self.assertEqual(compact["turns_with_marker"], 1)
            self.assertEqual(compact["paired_turns"], 0)
            self.assertIsNone(compact["reduction_tokens"])
            self.assertEqual(codex["provider"], "codex")
            self.assertEqual(codex["turns"], 1)
            self.assertIsNone(codex["cache_read"])


    def test_replay_deduplication_codex_usage_and_compaction(self):
        with TemporaryDirectory() as directory:
            path = Path(directory) / "journal.sqlite3"
            with sqlite3.connect(path) as db:
                db.executescript(SCHEMA)
                db.execute("INSERT INTO sessions VALUES ('conversation', 1, 'codex')")
                attrib = {"team_id": "17", "role": "leader", "provider": "codex",
                          "team_wake": False}

                def event(cursor, turn, kind, *, table="events", day=14, generation=1, **payload):
                    db.execute(f"INSERT INTO {table} VALUES ('conversation', ?, ?, ?, ?, ?, ?)",
                               (generation, cursor, kind, json.dumps(payload),
                                f"2026-12-{day:02d}T00:00:00.000Z", turn))

                def sample(cursor, turn, total, cached, output, occupancy, **options):
                    event(cursor, turn, "usage.context", **options, tokenUsage={
                        "total": {"inputTokens": total, "cachedInputTokens": cached,
                                  "outputTokens": output},
                        "last": {"totalTokens": occupancy},
                    })

                event(1, 1, "user.message", day=13, usage_attribution=attrib)
                sample(2, 1, 200, 120, 30, 151000, day=13, table="replay_events")
                event(3, 2, "user.message", usage_attribution=attrib, compaction="idle")
                event(3, 2, "user.message", table="replay_events", usage_attribution=attrib)
                event(4, 2, "item.completed", table="replay_events",
                      item_type="contextCompaction")
                sample(5, 2, 250, 160, 45, 19000)
                sample(5, 2, 900, 200, 90, 29000, table="replay_events")
                event(6, 2, "turn.completed", compaction="idle", status="completed")
                event(7, 3, "user.message", usage_attribution=attrib, schedule_id="private")
                event(8, 3, "usage.context", tokenUsage={"last": {"totalTokens": 26000}})
                event(9, 4, "user.message", usage_attribution=attrib, origin="agent")
                sample(10, 4, 300, 170, 55, 31000)
                event(11, 5, "user.message", usage_attribution=attrib, user_release_id="private")
                sample(12, 5, 315, 180, 60, 33000)
                event(13, 6, "user.message", usage_attribution=attrib)
                sample(14, 6, 20, 10, 4, 16000)
                event(1, 7, "user.message", generation=2, usage_attribution=attrib)
                sample(2, 7, 50, 15, 8, 19000, generation=2)

            before = path.read_bytes()
            result = subprocess.check_output(
                [sys.executable, str(TOOL), str(path), "--end", "2026-12-19",
                 "--weeks", "1", "--team", "17"], text=True)
            self.assertEqual(path.read_bytes(), before)
            self.assertNotIn("private", result)
            group, = json.loads(result)["groups"]
            self.assertEqual(group["turns"], 6)
            self.assertEqual(group["usage_samples"], 2)
            self.assertEqual(group["unattributed_usage_samples"], 3)
            self.assertEqual(group["uncached_input"], 15)
            self.assertEqual(group["cache_read"], 50)
            self.assertEqual(group["output"], 20)
            self.assertIsNone(group["cache_write"])
            self.assertEqual(group["coverage"], {
                "retained_events": {"events": 13, "replay_events": 1},
                "observed_turns": 6, "turns_with_snapshot": 5, "turns_with_occupancy": 6,
                "measured_turns_by_counter": {
                    "uncached_input": 2, "cache_write": 0, "cache_read": 2, "output": 2,
                },
            })
            self.assertEqual(group["wake_sources"], {
                "compaction": 1, "schedule": 1, "agent": 1, "user_release": 1, "user": 2,
            })
            self.assertEqual(group["compaction_context"], {
                "turns_with_marker": 1, "paired_turns": 1, "before_tokens": 151000,
                "after_tokens": 19000, "reduction_tokens": 132000,
            })


    def test_provider_restarts_break_cumulative_deltas(self):
        for restart in ("retained runtime stop", "intermediate counter decrease"):
            with self.subTest(restart=restart), TemporaryDirectory() as directory:
                path = Path(directory) / "journal.sqlite3"
                with sqlite3.connect(path) as db:
                    db.executescript(SCHEMA)
                    db.execute("INSERT INTO sessions VALUES ('conversation', 1, 'claude')")
                    attribution = {"team_id": "17", "role": "leader", "provider": "claude",
                                   "team_wake": False}

                    def event(cursor, turn, kind, *, table="events", **payload):
                        db.execute(
                            f"INSERT INTO {table} VALUES ('conversation', 1, ?, ?, ?, ?, ?)",
                            (cursor, kind, json.dumps(payload),
                             "2026-12-14T00:00:00.000Z", turn))

                    def sample(cursor, turn, tokens):
                        event(cursor, turn, "usage.session", inputTokens=tokens,
                              cacheCreationInputTokens=tokens, cacheReadInputTokens=tokens,
                              outputTokens=tokens)

                    event(1, 1, "user.message", usage_attribution=attribution)
                    sample(2, 1, 100)
                    if restart == "retained runtime stop":
                        event(3, 1, "runtime.stopped", table="replay_events",
                              message="private reason")
                        event(4, 1, "turn.completed", status="interrupted")
                    event(5, 2, "user.message", usage_attribution=attribution)
                    if restart == "intermediate counter decrease":
                        sample(6, 2, 5)
                    sample(7, 2, 120)
                    event(8, 3, "user.message", usage_attribution=attribution)
                    sample(9, 3, 134)

                result = subprocess.check_output(
                    [sys.executable, str(TOOL), str(path), "--end", "2026-12-19",
                     "--weeks", "1", "--team", "17"], text=True)
                self.assertNotIn("private reason", result)
                group, = json.loads(result)["groups"]
                self.assertEqual(group["usage_samples"], 1)
                self.assertEqual(group["unattributed_usage_samples"], 2)
                self.assertEqual(group["output"], 14)
                self.assertEqual(group["coverage"]["observed_turns"], 3)
                self.assertEqual(group["coverage"]["turns_with_snapshot"], 3)


if __name__ == "__main__":
    unittest.main()
