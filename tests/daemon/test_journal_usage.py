import json
from pathlib import Path
import sqlite3
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest


TOOL = Path(__file__).resolve().parents[2] / "tools" / "journal_usage.py"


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
            self.assertEqual(codex["provider"], "codex")
            self.assertIsNone(codex["cache_read"])


if __name__ == "__main__":
    unittest.main()
