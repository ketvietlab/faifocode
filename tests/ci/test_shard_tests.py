"""Checks the CI test sharding in tools/ci/shard_tests.py. Needs no build tree."""
from pathlib import Path
import re
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "ci"))
import shard_tests  # noqa: E402


class PartitionTest(unittest.TestCase):
    def test_every_test_runs_in_exactly_one_shard(self):
        tests = [("t%03d" % i, float(i % 7 + 1)) for i in range(250)]
        for shards in (1, 2, 3, 10, 16, 300):
            split = shard_tests.partition(tests, shards)
            self.assertEqual(len(split), shards)
            flat = [name for shard in split for name in shard]
            self.assertEqual(sorted(flat), sorted(name for name, _ in tests))

    def test_long_tests_spread_before_short_ones(self):
        tests = [("long_a", 100.0), ("long_b", 90.0), ("long_c", 80.0)]
        tests += [("short_%02d" % i, 1.0) for i in range(30)]
        split = shard_tests.partition(tests, 3)
        self.assertEqual([shard[0] for shard in split], ["long_a", "long_b", "long_c"])
        loads = [sum(dict(tests)[name] for name in shard) for shard in split]
        self.assertLessEqual(max(loads) - min(loads), 20.0)

    def test_split_does_not_depend_on_input_order(self):
        tests = [("t%02d" % i, float(i % 4)) for i in range(40)]
        self.assertEqual(shard_tests.partition(tests, 6),
                         shard_tests.partition(list(reversed(tests)), 6))

    def test_rejects_bad_input(self):
        with self.assertRaises(ValueError):
            shard_tests.partition([("a", 1.0)], 0)
        with self.assertRaises(ValueError):
            shard_tests.partition([("a", 1.0), ("a", 2.0)], 2)


class RegexTest(unittest.TestCase):
    def test_matches_exactly_the_listed_names(self):
        pattern = re.compile(shard_tests.name_regex(["a_tests", "b.v2-tests"]))
        self.assertTrue(pattern.match("a_tests"))
        self.assertTrue(pattern.match("b.v2-tests"))
        self.assertFalse(pattern.match("a_tests_more"))
        self.assertFalse(pattern.match("bxv2-tests"))
        self.assertFalse(pattern.match("xa_tests"))

    def test_refuses_names_that_need_escaping(self):
        with self.assertRaises(ValueError):
            shard_tests.name_regex(["a|b"])


class ExcludeTest(unittest.TestCase):
    def read(self, text):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory, "excluded.txt")
            path.write_text(text)
            return shard_tests.read_excludes(str(path))

    def test_drops_only_the_listed_tests(self):
        excluded = self.read("# comment\n\nb_tests  fails on this system\n")
        self.assertEqual(excluded, {"b_tests": "fails on this system"})
        tests = [("a_tests", 1.0), ("b_tests", 2.0)]
        self.assertEqual(shard_tests.without_excluded(tests, excluded), [("a_tests", 1.0)])

    def test_every_name_needs_a_reason_and_must_exist(self):
        with self.assertRaises(ValueError):
            self.read("b_tests\n")
        with self.assertRaises(ValueError):
            self.read("b_tests one\nb_tests two\n")
        with self.assertRaises(ValueError):
            shard_tests.without_excluded([("a_tests", 1.0)], {"gone_tests": "stale"})

    def test_checked_in_lists_parse(self):
        for path in (ROOT / "tests").glob("ci-excluded-*.txt"):
            shard_tests.read_excludes(str(path))


class TargetsTest(unittest.TestCase):
    TARGETS = ["apps/daemon/daemon", "a_tests", "a_tests_more", "tests/b_tests", "fixture",
               "libcore.a"]

    def test_skips_only_the_executables_of_other_shards_tests(self):
        references = {
            "a_tests": {"a_tests"},
            "a_tests_more": {"a_tests_more"},
            "b_tests": {"tests/b_tests", "apps/daemon/daemon"},
        }
        self.assertEqual(shard_tests.shard_targets(self.TARGETS, references, ["a_tests"]),
                         ["apps/daemon/daemon", "a_tests", "fixture", "libcore.a"])

    def test_keeps_an_executable_a_test_of_the_shard_passes_on(self):
        references = {"a_tests": {"a_tests"},
                      "script": {"a_tests", "apps/daemon/daemon"},
                      "b_tests": {"tests/b_tests"}}
        wanted = shard_tests.shard_targets(self.TARGETS, references, ["script"])
        self.assertIn("a_tests", wanted)
        self.assertNotIn("tests/b_tests", wanted)

    def test_refuses_a_selected_test_it_cannot_look_up(self):
        with self.assertRaises(ValueError):
            shard_tests.shard_targets(self.TARGETS, {}, ["a_tests"])

    def test_reads_the_paths_of_each_ctest_entry(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            sub = root / "tests"
            sub.mkdir()
            (sub / "CTestTestfile.cmake").write_text(
                'add_test([=[a_tests]=] "%(sub)s/a_tests")\n'
                'set_tests_properties([=[a_tests]=] PROPERTIES ENVIRONMENT '
                '"HELPER=%(sub)s/fixture;QT_QPA_PLATFORM=offscreen" '
                '_BACKTRACE_TRIPLES "/elsewhere/CMakeLists.txt;2;add_test;")\n'
                'add_test("script" "/usr/bin/cmake" "-DX=%(sub)s/b_tests" "-P" "x.cmake")\n'
                % {"sub": sub})
            references = shard_tests.ctest_references(str(root))
        self.assertEqual(references, {"a_tests": {"tests/a_tests", "tests/fixture"},
                                      "script": {"tests/b_tests"}})


class CostFileTest(unittest.TestCase):
    def test_keeps_the_largest_cost_and_drops_short_and_failed(self):
        with tempfile.TemporaryDirectory() as directory:
            first = Path(directory, "one.txt")
            second = Path(directory, "two.txt")
            first.write_text("slow_tests 3 42.4\nquick_tests 9 0.5\n---\nslow_tests\n")
            second.write_text("slow_tests 1 61.6\nother_tests 2 12\n")
            costs = shard_tests.read_cost_data([str(first), str(second)])
        self.assertEqual(costs, {"slow_tests": 61.6, "quick_tests": 0.5, "other_tests": 12.0})
        text = shard_tests.cost_file(costs, 10.0)
        rows = [line for line in text.splitlines() if not line.startswith("#")]
        self.assertEqual(rows, ["slow_tests 62", "other_tests 12"])

    def test_checked_in_costs_match_the_cmake_pattern(self):
        pattern = re.compile(r"^[A-Za-z0-9_.-]+ +[0-9]+$")
        lines = (ROOT / "tests" / "test-costs.txt").read_text().splitlines()
        rows = [line for line in lines if line and not line.startswith("#")]
        self.assertTrue(rows)
        self.assertEqual([line for line in rows if not pattern.match(line)], [])


if __name__ == "__main__":
    unittest.main()
