import hashlib
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from baseline import capture, git, LIFECYCLES, panel, seed
from requests import boundary_cases, encode, NATIVE, PROVIDERS, request_cases, TOOLS, USER

HERE = Path(__file__).resolve().parent


class PrefixMemoryFixtures(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with tempfile.TemporaryDirectory(prefix="prefix-pilot-") as scratch:
            cls.capture = list(capture(Path(scratch)))

    def test_frozen_disabled_capture(self):
        wire = b"".join(encode(record) + b"\n" for record in self.capture)
        self.assertEqual(hashlib.sha256(wire).hexdigest(), (HERE / "baseline.sha256").read_text().strip())
        trials = [record for record in self.capture if record["type"] == "trial"]
        self.assertEqual(len(trials), 96)
        self.assertEqual({(trial["task"], trial["lifecycle"]) for trial in trials},
                         {(task, lifecycle) for task, _, _ in panel() for lifecycle in LIFECYCLES})
        self.assertEqual(len({trial["session"] for trial in trials}), 96)
        self.assertEqual(sum(trial["pass"] for trial in trials), 95)
        self.assertEqual(sum(len(trial["attempts"]) for trial in trials), 97)
        for trial in trials:
            self.assertEqual(trial["reads"]["host"], [])
            self.assertEqual(trial["host_bytes"], 0)
            self.assertFalse(trial["eligible"] or trial["delivered"] or trial["deferred"])
            self.assertIsNone(trial["attempts"][-1]["usage"]["cached_read"])
        denied = next(trial for trial in trials if trial["task"] == "N04")
        self.assertIn({"path": "restricted.json", "opened": False, "bytes": None}, denied["reads"]["model"])
        missed = next(trial for trial in trials if not trial["pass"])
        self.assertEqual(set(missed["attempts"][-1]["fields"].values()), {"missing"})
        self.assertEqual(missed["model_file_opens"], 0)
        retry = next(trial for trial in trials if len(trial["attempts"]) == 2)
        self.assertIsNone(retry["attempts"][0]["usage"])
        self.assertEqual(set(retry["attempts"][0]["fields"].values()), {"stale"})

    def test_caller_git_repository_and_index_are_untouched(self):
        with tempfile.TemporaryDirectory(prefix="prefix-pilot-caller-") as scratch:
            root = Path(scratch)
            caller = root / "caller"
            caller.mkdir()
            git(caller, "init", "-q", "-b", "main")
            example = caller / "example"
            example.write_bytes(b"original\n")
            git(caller, "add", "example")
            git(caller, "commit", "-qm", "Caller baseline")
            example.write_bytes(b"staged caller edit\n")
            git(caller, "add", "example")
            git_dir = caller / ".git"
            index = git_dir / "index"
            before = index.read_bytes()
            head = git(caller, "rev-parse", "HEAD")
            overrides = (
                {"GIT_INDEX_FILE": str(index)},
                {"GIT_DIR": str(git_dir), "GIT_WORK_TREE": str(caller),
                 "GIT_COMMON_DIR": str(git_dir), "GIT_OBJECT_DIRECTORY": str(git_dir / "objects")},
            )
            for number, env in enumerate(overrides):
                with self.subTest(overrides=list(env)):
                    fixture = root / f"fixture-{number}"
                    with patch.dict(os.environ, env):
                        seed(fixture)
                    self.assertEqual(index.read_bytes(), before)
                    self.assertEqual(git(caller, "rev-parse", "HEAD"), head)
                    self.assertIn("selected.json", git(fixture, "ls-files").splitlines())

    def test_panel_excludes_luna_and_corpus_answers(self):
        tasks = list(panel())
        corpus = json.loads((HERE / "corpus.json").read_bytes())
        self.assertEqual(corpus["version"], 1)
        self.assertEqual(len({task for task, _, _ in tasks}), 24)
        for category in "OBCN":
            self.assertEqual(sum(task.startswith(category) for task, _, _ in tasks), 6)
        corpus_text = (HERE / "corpus.json").read_text()
        panel_text = (HERE / "panel.tsv").read_text()
        for marker in ("spool_cycle", "ferry_pipe", "batchDrained", "leaseRestored"):
            self.assertNotIn(marker, corpus_text)
            self.assertNotIn(marker, panel_text)
        for _, _, expected in tasks:
            for value in expected.values():
                self.assertNotIn(f'"{value}"', corpus_text)

    def test_team_returns_and_luna_controls(self):
        teams = [record for record in self.capture if record["type"] == "team"]
        self.assertEqual(len(teams), 4)
        for team in teams:
            a, b, returned = team["legs"]
            self.assertEqual([leg["task"] for leg in team["legs"]], ["A", "B", "A"])
            self.assertNotEqual(a["root"], b["root"])
            self.assertEqual(a["root"], returned["root"])
            self.assertEqual(a["thread"], returned["thread"])
            self.assertEqual(a["thread"] == b["thread"], team["policy"] == "retain-one")
            self.assertEqual(a["head"] != returned["head"], team["role"] == "reviewer")
            self.assertFalse(team["private_recall"])
        self.assertEqual(len({team["legs"][0]["thread"] for team in teams}), 4)
        dirty = next(record for record in self.capture if record["type"] == "team-dirty")
        self.assertTrue(dirty["selected_dirty"])
        self.assertEqual(dirty["head"], dirty["approved_head"])
        controls = {r["name"]: r for r in self.capture if r["type"] == "control"}
        self.assertIsNone(controls["startup"]["startup_occupancy"])
        steps = controls["two-model-steps"]
        self.assertEqual(sum(steps["step_inputs"]), steps["turn_input"])
        self.assertNotEqual(steps["latest_occupancy"], steps["turn_input"])
        continued = controls["continuing-thread"]
        self.assertEqual(continued["final_input"] - continued["previous_input"], continued["turn_input"])
        self.assertEqual(controls["stale-history"]["optional_bytes"], 0)
        self.assertEqual(controls["stale-history"]["if_prior_exposure"], "refuse_before_dispatch")

    def test_request_bytes_and_local_outcomes(self):
        requests = list(request_cases())
        golden = (HERE / "disabled-requests.jsonl").read_bytes().splitlines()
        self.assertEqual([encode(case) for case in requests], golden)
        self.assertEqual({(r["adapter"], r["role"]) for r in requests[:-1]},
                         {(adapter, role) for adapter in PROVIDERS for role in TOOLS})
        for row in requests[:-1]:
            envelope = row["disabled"]
            self.assertEqual(envelope["tools"], TOOLS[row["role"]])
            self.assertEqual(row["native_discovery"], "provider-owned")
            self.assertNotIn(NATIVE.encode(), encode(envelope))
            self.assertIn(encode(USER), encode(envelope))
            self.assertNotIn(b"[reference data", encode(envelope))
        self.assertEqual(requests[-1]["error"], "provider_retired")
        self.assertEqual(requests[-1]["lookup_count"], 0)
        self.assertEqual(requests[-1]["dispatch_count"], 0)
        boundaries = {case["case"]: case for case in boundary_cases()}
        self.assertEqual([encode(case) for case in boundaries.values()],
                         (HERE / "local-boundaries.jsonl").read_bytes().splitlines())
        for name in ("legacy-peer", "unsupported-adapter", "missing-account",
                     "missing-start-usage", "denied-role", "denied-source", "revoked-consent"):
            self.assertEqual(boundaries[name]["expected"]["optional_units"], 0)
            self.assertTrue(boundaries[name]["expected"]["dispatch"])
        self.assertFalse(boundaries["exposed-disabled"]["expected"]["dispatch"])
        self.assertEqual(boundaries["qualified"]["expected"]["optional_units"], 77)


if __name__ == "__main__":
    unittest.main()
