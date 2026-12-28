"""Checks that workflows keep only the artifacts listed here: see "Workflow artifacts"
in docs/testing.md. No network. Needs PyYAML, which the ubuntu runners already have."""
from fnmatch import fnmatchcase
from pathlib import Path
import re
import tempfile
import textwrap
import unittest

import yaml

ROOT = Path(__file__).resolve().parents[2]
RULE = 'see "Workflow artifacts" in docs/testing.md'
UPLOAD = re.compile(r"actions/upload-artifact(/[^@]*)?@", re.IGNORECASE)

_RECORDS = "${{ runner.temp }}/faifocode-pro-build/desktop/linux-packages/"
# (name pattern, every line `path` may hold, longest retention in days)
ALLOWED = [
    ("compiler-cache-*", {".cache/sccache.tar"}, 14),
    ("linux-pro-records-*", {_RECORDS + "BUILD-METADATA.json", _RECORDS + "SHA256SUMS",
                             _RECORDS + "SBOM-*.spdx.json", _RECORDS + "*-evidence/*.json"}, 7),
    ("build-*", {"build-tree.tar"}, 1),
    ("msix-ci-test-not-a-release-*", {"build/*.msix"}, 1),
    ("msix-smoke-evidence-*", {"msix-evidence"}, 14),
    ("walkthrough-evidence-*", {"walkthrough-evidence"}, 14),
    ("test-costs-*", {"build/Testing/Temporary/CTestCostData.txt"}, 14),
]


class _Loader(yaml.SafeLoader):
    """Keeps every key as written. PyYAML reads `on` and `yes` as the same boolean key,
    so one job would replace the other and its steps would never be checked."""

    def construct_mapping(self, node, deep=False):
        seen, pairs = set(), []
        for key, value in node.value:
            if isinstance(key, yaml.ScalarNode) and key.tag != "tag:yaml.org,2002:merge":
                if key.value in seen:
                    raise yaml.constructor.ConstructorError(
                        None, None, f"duplicate key '{key.value}'", key.start_mark)
                seen.add(key.value)
                key = yaml.ScalarNode("tag:yaml.org,2002:str", key.value,
                                      key.start_mark, key.end_mark)
            pairs.append((key, value))
        node.value = pairs
        return super().construct_mapping(node, deep)


def upload_steps(node, where=""):
    """Every mapping that uses upload-artifact, with its place in the document."""
    if isinstance(node, dict):
        uses = node.get("uses")
        if isinstance(uses, str) and UPLOAD.match(uses.strip()):
            yield where, node
        for key, value in node.items():
            yield from upload_steps(value, f"{where}.{key}" if where else str(key))
    elif isinstance(node, list):
        for index, value in enumerate(node):
            yield from upload_steps(value, f"{where}[{index}]")


def step_problems(step):
    inputs = step.get("with")
    inputs = inputs if isinstance(inputs, dict) else {}
    name = inputs.get("name")
    if not isinstance(name, str):
        return ["the artifact has no name"]
    entry = next((e for e in ALLOWED if fnmatchcase(name, e[0])), None)
    if entry is None:
        return [f"artifact name '{name}' is not on the allowed list"]
    pattern, paths, longest = entry
    problems = []
    path = inputs.get("path")
    lines = [line.strip() for line in path.splitlines()] if isinstance(path, str) else []
    lines = [line for line in lines if line]
    if not lines:
        problems.append(f"artifact '{name}' has no path")
    problems += [f"path '{line}' is not allowed for '{pattern}'"
                 for line in lines if line not in paths]
    days = inputs.get("retention-days")
    if days is None:
        problems.append(f"artifact '{name}' does not set retention-days")
    elif type(days) is not int or not 1 <= days <= longest:
        problems.append(f"retention-days '{days}' of '{name}' is not from 1 to {longest}")
    return problems


def check(root):
    """Returns (number of upload steps seen, problems) for the YAML under root/.github."""
    count, problems = 0, []
    for file in sorted((root / ".github").rglob("*")):
        if file.suffix.lower() not in (".yml", ".yaml") or file.is_dir():
            continue
        label = file.relative_to(root).as_posix()
        try:
            document = yaml.load(file.read_text(encoding="utf-8"), Loader=_Loader)
        except (OSError, UnicodeError, yaml.YAMLError) as error:
            problems.append(f"{label}: cannot be read as YAML, so its uploads are unchecked "
                            f"({RULE}): {error}")
            continue
        for where, step in upload_steps(document):
            count += 1
            title = step.get("name")
            title = f"step '{title}' ({where})" if title else f"unnamed step {where}"
            problems += [f"{label}: {title}: {problem}; {RULE}"
                         for problem in step_problems(step)]
    return count, problems


class RepositoryTest(unittest.TestCase):
    def test_every_upload_step_is_allowed(self):
        count, problems = check(ROOT)
        self.assertEqual(problems, [], "\n" + "\n".join(problems))
        self.assertGreater(count, 0, "no upload step found: the check is not looking")


def step(name="test-costs-linux", path="build/Testing/Temporary/CTestCostData.txt",
         days="14", uses="actions/upload-artifact@v4"):
    lines = ["- name: Keep it", f"  uses: {uses}", "  with:"]
    if name is not None:
        lines.append(f"    name: {name}")
    if path is not None:
        lines.append("    path: |")
        lines += [f"      {line}" for line in path.splitlines()]
    if days is not None:
        lines.append(f"    retention-days: {days}")
    return "\n".join(lines) + "\n"


def workflow(steps):
    return "jobs:\n  build:\n    steps:\n" + textwrap.indent(steps, "      ")


class SampleTest(unittest.TestCase):
    def check_file(self, text, path=".github/workflows/sample.yml"):
        with tempfile.TemporaryDirectory() as directory:
            file = Path(directory) / path
            file.parent.mkdir(parents=True)
            file.write_text(text, encoding="utf-8")
            return check(Path(directory))

    def assert_one_problem(self, text, *parts, path=".github/workflows/sample.yml"):
        _, problems = self.check_file(text, path)
        self.assertEqual(len(problems), 1, problems)
        for part in (path, "docs/testing.md", *parts):
            self.assertIn(part, problems[0])

    def test_accepts_a_listed_step(self):
        self.assertEqual(self.check_file(workflow(step())), (1, []))

    def test_accepts_expressions_in_the_name_and_a_shorter_retention(self):
        text = workflow(step(name="test-costs-${{ inputs.suite }}", days="1"))
        self.assertEqual(self.check_file(text), (1, []))

    def test_unknown_name(self):
        self.assert_one_problem(workflow(step(name="installer-macos")),
                                "Keep it", "installer-macos")

    def test_name_that_is_only_an_expression_or_missing(self):
        self.assert_one_problem(workflow(step(name="${{ inputs.name }}")), "not on the allowed")
        self.assert_one_problem(workflow(step(name=None)), "no name")

    def test_listed_name_with_a_package_as_path(self):
        self.assert_one_problem(workflow(step(path="build/FaifoCode.dmg")),
                                "Keep it", "build/FaifoCode.dmg")

    def test_listed_name_without_a_path(self):
        self.assert_one_problem(workflow(step(path=None)), "has no path")

    def test_multiline_path_checks_every_line(self):
        allowed = f"{_RECORDS}SHA256SUMS\n{_RECORDS}BUILD-METADATA.json"
        records = dict(name="linux-pro-records-x86_64", days="7")
        self.assertEqual(self.check_file(workflow(step(path=allowed, **records))), (1, []))
        self.assert_one_problem(
            workflow(step(path=allowed + f"\n{_RECORDS}faifocode.deb", **records)),
            "faifocode.deb")

    def test_missing_retention(self):
        self.assert_one_problem(workflow(step(days=None)), "does not set retention-days")

    def test_retention_too_long_or_not_a_fixed_number(self):
        for days in ("15", "0", "true", "${{ inputs.days }}"):
            with self.subTest(days=days):
                self.assert_one_problem(workflow(step(days=days)), "is not from 1 to 14")

    def test_yaml_suffix(self):
        self.assert_one_problem(workflow(step(name="installer")), "installer",
                                path=".github/workflows/sample.yaml")

    def test_composite_action(self):
        text = "runs:\n  using: composite\n  steps:\n" + textwrap.indent(
            step(name="installer"), "    ")
        for path in (".github/actions/keep/action.yml", ".github/actions/keep/action.yaml"):
            with self.subTest(path=path):
                self.assert_one_problem(text, "installer", path=path)

    def test_other_spellings_of_the_action(self):
        for uses in ("Actions/Upload-Artifact@v4", "actions/upload-artifact/merge@v4"):
            with self.subTest(uses=uses):
                self.assert_one_problem(workflow(step(name="installer", uses=uses)), "installer")

    def test_unnamed_step_is_located(self):
        text = "jobs:\n  build:\n    steps:\n      - uses: actions/upload-artifact@v4\n"
        self.assert_one_problem(text, "jobs.build.steps[0]")

    def test_job_ids_that_yaml_reads_as_one_value_are_all_checked(self):
        bad = textwrap.indent(step(name="installer", path="build/*.deb", days=None), "      ")
        good = textwrap.indent(step(), "      ")
        for first, second in (("on", "yes"), ("off", "no"), ("true", "True"), ("null", "Null")):
            with self.subTest(first=first, second=second):
                text = (f"jobs:\n  {first}:\n    steps:\n{bad}"
                        f"  {second}:\n    steps:\n{good}")
                count, problems = self.check_file(text)
                self.assertEqual(count, 2)
                self.assertTrue(any(f"jobs.{first}.steps[0]" in p and "installer" in p
                                    for p in problems), problems)

    def test_duplicate_key(self):
        text = workflow(step(name="installer")) + "jobs: {}\n"
        self.assert_one_problem(text, "cannot be read as YAML", "duplicate key 'jobs'")

    def test_broken_yaml(self):
        self.assert_one_problem("jobs:\n  build: [unclosed\n", "cannot be read as YAML")


if __name__ == "__main__":
    unittest.main()
