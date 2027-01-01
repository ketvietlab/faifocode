"""Offline verification of the frozen treatment panel and pilot safety gates."""

from copy import deepcopy
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from baseline import HERE, LIFECYCLES, serialize
from treatment_gate import SAFETY, RollbackFixture, decide
from treatment_panel import ARMS, COMPARISONS, PRICE, report, run_panel, run_team
from treatment_report import compare, usage_summary


class PanelTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with tempfile.TemporaryDirectory(prefix="prefix-treatment-") as scratch:
            cls.rows = list(run_panel(Path(scratch)))
            cls.team = list(run_team(Path(scratch)))
        cls.report = report(cls.rows, cls.team)

    def test_isolated_balanced_four_arms(self):
        self.assertEqual(len(self.rows), 384)
        self.assertEqual(len({row["session"] for row in self.rows}), 384)
        for offset in range(0, len(self.rows), 4):
            pair = self.rows[offset:offset + 4]
            task_index, lifecycle_index = divmod(offset // 4, len(LIFECYCLES))
            frozen_orders = ("ABCD", "BCDA", "CDAB", "DABC")
            self.assertEqual("".join(row["arm"] for row in pair),
                             frozen_orders[(task_index + lifecycle_index) % 4])
            self.assertEqual(len({(row["task"], row["lifecycle"], row["prompt"],
                                   serialize(row["expected"])) for row in pair}), 1)
        for lifecycle in self.report["strata"]:
            rows = [row for row in self.rows if row["lifecycle"] == lifecycle]
            for position in range(4):
                self.assertEqual(sorted(row["arm"] for row in rows[position::4]), sorted(ARMS * 6))
            for current, reference in COMPARISONS:
                self.assertEqual(self.report["paired"][f"{lifecycle}/{current}-{reference}"]["pairs"], 24)
        incomplete = [row for row in self.rows if row["lifecycle"] == "new-chat"][1:]
        with self.assertRaises(ValueError):
            compare(incomplete, "A", "B", {}, repetitions=4)

    def test_deferrals_coverage_and_scoring(self):
        fresh = self.report["strata"]["new-chat"]["B"]
        compact = self.report["strata"]["compact"]["B"]
        handoff = self.report["strata"]["handoff"]["D"]
        self.assertEqual(fresh["coverage"]["first"]["turns"], 24)
        self.assertEqual(compact["coverage"]["later"]["delivered"], 22)
        self.assertEqual(handoff["coverage"]["first"]["deferred"], 24)
        self.assertEqual(handoff["outcomes"]["tasks"], 24)
        self.assertEqual(handoff["outcomes"]["failed_attempts"], 1)
        self.assertEqual(handoff["outcomes"]["retries"], 1)
        self.assertEqual(handoff["outcomes"]["all_attempt_fields"]["stale"], 2)
        self.assertIsNone(handoff["tokens_per_pass"])
        self.assertEqual(compact["reads_by_outcome"]["failed"]["model_file_opens"], 0)
        self.assertEqual(compact["outcomes"]["fields"]["missing"], 2)
        stale, = [row for row in self.rows if row["arm"] == "D" and row["task"] == "N03"
                  and row["lifecycle"] == "handoff"]
        self.assertEqual(stale["attempts"][0]["model_file_opens"], 0)
        self.assertFalse(stale["attempts"][0]["pass"])
        self.assertEqual(compact["reads"]["shell_calls"], 1)
        self.assertEqual(compact["reads"]["shell_file_open_counts"]["missing"], 1)
        self.assertGreater(fresh["reads"]["host_bytes"], 0)
        self.assertEqual(self.report["strata"]["new-chat"]["C"]["outcomes"]["owner_corrections"], 0)
        self.assertGreater(self.report["strata"]["new-chat"]["C"]["outcomes"]["owner_interactions"], 0)
        self.assertIsNone(fresh["cost_per_pass"])

    def test_negative_control_and_release_gate(self):
        automatic = [row for row in self.rows if row["arm"] == "D"]
        self.assertTrue(any(row["lesson"] for row in automatic))
        self.assertTrue(all(row["lesson"] is None for row in automatic if row["task"].startswith("N")))
        self.assertEqual(self.report["release"], {"A": "baseline", "B": "hold", "C": "hold", "D": "test-only"})
        self.assertFalse(self.report["live_authorization"])
        self.assertEqual(set(self.report["arm_results"]), set(ARMS))
        for lifecycle in LIFECYCLES:
            for pair, expected in (("B-A", "inconclusive"), ("C-B", "failed"), ("D-C", "inconclusive")):
                self.assertEqual(self.report["paired"][f"{lifecycle}/{pair}"]["synthetic_decision"], expected)
        self.assertEqual([case["local_render_reuse"] for case in self.report["cache_controls"]],
                         [False, True, False, True, False])
        self.assertTrue(all(case["provider_hit"] is None for case in self.report["cache_controls"]))
        for summary in self.report["arm_results"].values():
            self.assertEqual(len(summary["usage_by_adapter_and_payer"]), 2)
            for usage in summary["usage_by_adapter_and_payer"].values():
                self.assertIsNone(usage["provider_hit_rate"])
        # The selector and rollout simulator belong exclusively to the fixture tree.
        result = subprocess.run(
            ["git", "grep", "-n", "-E", "treatment_panel|automatic-fixture", "--", "apps", "modules", "core"],
            cwd=HERE, capture_output=True, text=True, check=False,
        )
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)

    def test_captured_envelopes_keep_only_the_assigned_treatment(self):
        build = {row["arm"]: row for row in self.rows
                 if row["task"] == "B01" and row["lifecycle"] == "new-chat"}
        expected = {"A": ["user"], "B": ["approved-facts", "user"],
                    "C": ["approved-facts", "selected-summary", "selected-evidence", "user"],
                    "D": ["approved-facts", "selected-summary", "user"]}
        for arm, row in build.items():
            self.assertEqual([item["kind"] for item in row["synthetic_envelope"]], expected[arm])
            self.assertEqual(row["synthetic_envelope"][-1]["text"], build["A"]["prompt"])
        self.assertEqual(build["C"]["owner_interactions"], 2)
        self.assertEqual(build["D"]["owner_interactions"], 0)

    def test_team_roles_by_actual_return(self):
        for role in ("developer", "reviewer"):
            groups = self.report["team_returns"]
            self.assertEqual({row["arm"] for row in self.team if row["role"] == role}, {"A", "B"})
            for outcome in ("same-thread", "parked-return", "fresh-context", "refusal"):
                self.assertIn(f"{role}/B/{outcome}", groups)
            parked, = [row for row in groups[f"{role}/B/parked-return"] if row["policy"] == "park"]
            self.assertEqual(parked["restored_charge"], 6)
            self.assertEqual(parked["prefix_sends"], 0)
            self.assertGreater(parked["task_note_bytes"], 0)
            refusal, = groups[f"{role}/B/refusal"]
            self.assertTrue(refusal["expected_refusal"])
            self.assertEqual(refusal["return_reads"], {"host": 0, "model": 0})
            self.assertFalse(refusal["pass"])
        for row in self.team:
            self.assertFalse(row["private_recall"])
            self.assertEqual(row["duplicate_prefix_sends"], 0)
            if row["policy"] == "stale-review":
                self.assertNotEqual(row["actual_head"], row["expected_head"])
                self.assertEqual(row["fields"]["review_target"], "stale")
                self.assertFalse(row["pass"])
            elif not row["expected_refusal"]:
                self.assertEqual(row["actual_head"], row["expected_head"])
                self.assertTrue(row["pass"])


class ArithmeticTest(unittest.TestCase):
    def test_hand_calculated_cost_and_missing_evidence(self):
        attempts = [("fixture", {"usage": dict(input=500, cached_read=150, cache_write=50, output=100)})] * 2
        prices = {"fixture": PRICE}
        one = usage_summary(attempts, prices, 1)
        self.assertEqual(one["cost_per_pass"], 1460)
        self.assertEqual(one["tokens_per_pass"], 1200)
        self.assertEqual(one["cache_read_share"], 0.3)
        self.assertEqual(one["cache_read_coverage"], 1)
        two = usage_summary(attempts, prices, 2)
        self.assertEqual(two["cost_per_pass"], 730)
        self.assertEqual(two["tokens_per_pass"], 600)
        self.assertIsNone(usage_summary(attempts, prices, 0)["cost_per_pass"])
        self.assertIsNone(usage_summary(attempts, prices, 0)["tokens_per_pass"])
        for field in PRICE:
            with self.subTest(field=field):
                incomplete = dict(PRICE)
                del incomplete[field]
                self.assertIsNone(usage_summary(attempts, {"fixture": incomplete}, 1)["cost_per_pass"])
        partial = usage_summary(attempts + [("fixture", {"usage": None})], prices, 1)
        self.assertEqual(partial["charge"]["measured_total"], 1460)
        self.assertEqual(partial["charge"]["missing"], 1)
        self.assertIsNone(partial["cost_per_pass"])


class GateTest(unittest.TestCase):
    @staticmethod
    def summary(tokens=100, repeats=100, **overrides):
        return {
            "outcomes": {"pass_rate": 1, "accuracy": 1, "owner_corrections": 0, "tasks": 24},
            "reads": {"model_repeated_opens": repeats, "shell_file_open_counts": {"missing": 0}},
            "coverage": {"first": {"delivered": 24}},
            "latency": {"first_answer_ms": {"p95": 90}, "wall_ms": {"p95": 100}},
            "violations": {}, "safety_samples": 24, "cost_per_pass": 100,
            "tokens_per_pass": tokens, "lesson_precision": 1, **overrides,
        }

    def test_incremental_thresholds_and_stop(self):
        baseline = self.summary()
        enough = self.summary(tokens=90, repeats=80)
        intervals = {field: {"bounds": [-20, -1], "complete": True}
                     for field in ("repeated_opens", "tokens_per_pass", "corrections")}
        for arm in "BCD":
            self.assertEqual(decide(arm, enough, baseline, baseline, intervals), "pass")
            self.assertEqual(decide(arm, baseline, baseline, baseline, intervals), "tie")
            self.assertEqual(decide(arm, self.summary(tokens=90, cost_per_pass=None),
                                    baseline, baseline, intervals), "inconclusive")
            self.assertEqual(decide(arm, self.summary(tokens=90, cost_per_pass=105.01),
                                    baseline, baseline, intervals), "failed")
            self.assertEqual(decide(arm, enough, baseline, baseline, {}), "inconclusive")
            self.assertEqual(decide(arm, self.summary(tokens=90, safety_samples=23),
                                    baseline, baseline, intervals), "safety-stop")
        self.assertEqual(decide("B", self.summary(tokens=90, repeats=81),
                                baseline, baseline, intervals), "failed")
        self.assertEqual(decide("D", self.summary(tokens=90, lesson_precision=0.949),
                                baseline, baseline, intervals), "failed")
        slower = deepcopy(enough)
        slower["latency"]["wall_ms"]["p95"] = 110.01
        self.assertEqual(decide("D", slower, baseline, baseline, intervals), "failed")
        crossing = deepcopy(intervals)
        crossing["tokens_per_pass"]["bounds"] = [-25, 1]
        self.assertEqual(decide("D", enough, baseline, baseline, crossing), "inconclusive")
        for violation in SAFETY:
            with self.subTest(violation=violation):
                self.assertEqual(decide("D", self.summary(violations={violation: 1}),
                                        baseline, baseline, intervals), "safety-stop")

    def test_missing_comparator_evidence_cannot_hide_measured_failures(self):
        baseline = self.summary()
        reference = self.summary(cost_per_pass=None)
        reference["latency"]["first_answer_ms"]["p95"] = None
        for field, value in (("pass_rate", 0.9), ("accuracy", 0.9), ("owner_corrections", 1)):
            candidate = self.summary()
            candidate["outcomes"][field] = value
            reference["outcomes"][field] = value
            with self.subTest(field=field):
                self.assertEqual(decide("C", candidate, reference, baseline, {}), "failed")
            reference["outcomes"][field] = baseline["outcomes"][field]

        slow = self.summary()
        slow["latency"]["wall_ms"]["p95"] = 111
        self.assertEqual(decide("C", slow, reference, baseline, {}), "failed")
        self.assertEqual(decide("D", self.summary(lesson_precision=0.94), reference, baseline, {}),
                         "failed")
        self.assertEqual(decide("D", self.summary(), reference, baseline, {}), "inconclusive")

    def test_stop_restart_preserves_erasure_and_unknown_charges(self):
        with tempfile.TemporaryDirectory(prefix="prefix-rollback-") as directory:
            path = Path(directory) / "state.json"
            fixture = RollbackFixture(path)
            self.assertTrue(fixture.start("explicit", "automatic-fixture"))
            self.assertTrue(fixture.remember("lesson", "synthetic content to erase"))
            hold = fixture.prepare("evidence", "rendering to invalidate")
            self.assertTrue(fixture.finish("evidence", hold))
            self.assertTrue(fixture.reserve("attempt", "exposed", 490))
            fixture.erase("lesson")
            fixture.stop("automatic-negative-control")
            result = subprocess.check_output([
                sys.executable, "-B", "-c",
                "import sys; from pathlib import Path; from treatment_gate import RollbackFixture; "
                "print(RollbackFixture(Path(sys.argv[1])).state['stage'])",
                os.fspath(path),
            ], cwd=HERE, text=True)
            self.assertEqual(result.strip(), "explicit")
            restarted = RollbackFixture(path)
            self.assertEqual(restarted.state["charges"], {
                "attempt": {"status": "unknown", "thread": "exposed", "tokens": 490}})
            self.assertFalse(restarted.finish("evidence", hold))
            self.assertEqual(restarted.state["rendered"], {})
            self.assertFalse(restarted.reserve("new", "other", 1))
            self.assertFalse(restarted.start("explicit", "automatic-fixture"))
            self.assertFalse(restarted.remember("lesson", "old lesson"))
            self.assertNotIn("synthetic content", path.read_text())
            self.assertIsNone(restarted.prompt("exposed", "  Original task\n"))
            self.assertEqual(serialize(restarted.prompt("clean", "  Original task\n")),
                             '[{"text":"  Original task\\n","type":"text"}]')
            restarted.stop("budget-overrun", common=True)
            self.assertEqual(RollbackFixture(path).state["stage"], "disabled")
            restarted.erase("secondary")
            self.assertIn("secondary", RollbackFixture(path).state["erased"])


if __name__ == "__main__":
    unittest.main()
