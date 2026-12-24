"""Runs tools/ci/scan_secrets.py with the real gitleaks on throwaway repositories. No network.

The fake secrets are put together while the test runs, so no file here looks like one. Without
gitleaks the scans are skipped, except when REQUIRE_GITLEAKS is set, as in CI.
"""
import os
from pathlib import Path
import random
import shutil
import string
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "tools" / "ci" / "scan_secrets.py"
WORKFLOW = ROOT / ".github" / "workflows" / "public-tree-hygiene.yml"


def fake_token(seed=1):
    """The shape of a GitHub token, from a fixed random sequence. It was never issued."""
    letters = random.Random(seed).choices(string.ascii_letters + string.digits, k=36)
    return "gh" + "p_" + "".join(letters)


@unittest.skipUnless(shutil.which("gitleaks") or os.environ.get("REQUIRE_GITLEAKS"),
                     "gitleaks is not installed")
class ScanSecretsTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.repo = Path(folder.name) / "repo"
        self.repo.mkdir()
        self.git("init", "--quiet", "--initial-branch=integration")
        for name in (".gitleaks.toml", ".gitleaksignore"):
            shutil.copy(ROOT / name, self.repo / name)
        self.base = self.commit("base.txt", "nothing here\n")
        self.git("switch", "--quiet", "-c", "topic")

    def git(self, *args):
        # The settings of the person running the test, such as commit signing, do not apply.
        env = dict(os.environ, GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_SYSTEM=os.devnull)
        identity = ["-c", "user.name=Test", "-c", "user.email=test@example.invalid"]
        return subprocess.run(["git", *identity, *args], cwd=self.repo, env=env, check=True,
                              capture_output=True, text=True).stdout.strip()

    def commit(self, name, text, message="Change a file"):
        path = self.repo / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        self.git("add", "--all")
        self.git("commit", "--quiet", "-m", message)
        return self.git("rev-parse", "HEAD")

    def scan(self, base=None, head="HEAD", repo=None, env=None):
        return subprocess.run([sys.executable, str(SCRIPT), base or self.base, head,
                               "--repo", str(repo or self.repo)],
                              capture_output=True, text=True, env=env)

    def assertFinds(self, *expected, base=None):
        result = self.scan(base)
        output = result.stdout + result.stderr
        # Compare first, so a failure message cannot print the value either.
        self.assertFalse(any(fake_token(seed)[4:] in output for seed in (1, 2)),
                         "the scan printed a value")
        self.assertEqual(result.returncode, 1, output)
        for text in expected:
            self.assertIn(text, output)

    def assertClean(self, base=None):
        result = self.scan(base)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_new_commit_without_a_secret_passes(self):
        self.commit("src/a.cpp", "int main() { return 0; }\n")
        self.assertClean()

    def test_new_secret_fails_and_its_value_is_not_printed(self):
        # Two values on one line: hiding only the reported one would still print the other.
        commit = self.commit("src/a.cpp", f'auto a = "{fake_token(1)}", b = "{fake_token(2)}";\n')
        self.assertFinds("github-pat", '"src/a.cpp" line 1', commit[:12])

    def test_secret_removed_by_a_later_commit_still_fails(self):
        commit = self.commit("a.txt", fake_token() + "\n")
        self.commit("a.txt", "removed\n")
        self.assertFinds("github-pat", commit[:12])

    def test_secret_already_on_the_base_does_not_fail_new_commits(self):
        old = self.commit("old.txt", fake_token() + "\n")
        self.commit("new.txt", "clean\n")
        self.assertClean(base=old)

    def test_secret_added_while_merging_fails(self):
        self.commit("other.txt", "topic\n")
        self.commit("base.txt", "topic\n")
        self.git("switch", "--quiet", "integration")
        self.commit("other.txt", "integration\n")
        base = self.commit("base.txt", "integration\n")
        self.git("switch", "--quiet", "topic")
        with self.assertRaises(subprocess.CalledProcessError):
            self.git("merge", "--quiet", "integration")
        (self.repo / "base.txt").write_text("both\n", encoding="utf-8")
        # The second of two conflicts, so the whole merge is read and not only its first file.
        merge = self.commit("other.txt", fake_token() + "\n", "Merge integration")
        self.assertFinds("github-pat", "other.txt", merge[:12], base=base)

    def test_secret_in_a_commit_message_fails(self):
        self.commit("first.txt", "clean\n")
        commit = self.commit("a.txt", "clean\n", f"Use {fake_token()} for the call")
        self.assertFinds(f"github-pat: the message of commit {commit[:12]}")

    def test_file_name_that_repeats_the_value_is_not_printed(self):
        # A generic key: gitleaks does not recognise the value in the name alone.
        value = "".join(random.Random(5).choices(string.ascii_letters + string.digits, k=40))
        commit = self.commit(f"keys/{value}.txt", f'api_key = "{value}"\n')
        result = self.scan()
        self.assertFalse(value in result.stdout + result.stderr, "the scan printed a value")
        self.assertEqual(result.returncode, 1)
        self.assertIn(f"generic-api-key: line 1, commit {commit[:12]}, in a file whose name",
                      result.stdout)
        self.assertNotIn("fingerprint", result.stdout)

    def test_file_name_with_the_value_of_another_file_is_not_printed(self):
        self.commit(f"{fake_token(2)}.txt", fake_token(1) + "\n")
        self.commit("other.txt", fake_token(2) + "\n")
        self.assertFinds("github-pat")

    def test_secret_only_in_a_file_name_fails(self):
        commit = self.commit(f"{fake_token()}.txt", "clean\n")
        self.assertFinds(f"github-pat: a file name of commit {commit[:12]}")

    def test_moving_a_file_to_a_name_with_a_secret_fails(self):
        base = self.commit("a.txt", "clean\n")
        self.git("mv", "a.txt", f"{fake_token()}.txt")
        self.git("commit", "--quiet", "-m", "Move a file")
        self.assertFinds("github-pat: a file name of commit", base=base)

    def test_editing_a_file_whose_name_is_on_the_base_passes(self):
        base = self.commit(f"{fake_token()}.txt", "clean\n")
        self.commit(f"{fake_token()}.txt", "still clean\n")
        self.assertClean(base=base)

    def test_removing_or_moving_away_a_name_on_the_base_passes(self):
        self.commit(f"{fake_token(1)}.txt", "one\n")
        base = self.commit(f"{fake_token(2)}.txt", "two\n")
        self.git("rm", "--quiet", f"{fake_token(1)}.txt")
        self.git("commit", "--quiet", "-m", "Remove a file")
        self.git("mv", f"{fake_token(2)}.txt", "clean.txt")
        self.git("commit", "--quiet", "-m", "Move a file")
        self.assertClean(base=base)

    def test_solving_a_conflict_in_a_file_whose_name_is_on_the_base_passes(self):
        name = f"{fake_token()}.txt"
        self.git("switch", "--quiet", "integration")
        self.commit(name, "first\n")
        self.git("switch", "--quiet", "-C", "topic")
        self.commit(name, "topic\n")
        self.git("switch", "--quiet", "integration")
        base = self.commit(name, "integration\n")
        self.git("switch", "--quiet", "topic")
        with self.assertRaises(subprocess.CalledProcessError):
            self.git("merge", "--quiet", "integration")
        self.commit(name, "both\n", "Merge integration")
        self.assertClean(base=base)

    def test_name_on_the_base_that_holds_a_value_is_not_printed(self):
        base = self.commit(f"{fake_token(2)}.txt", "clean\n")
        self.commit(f"{fake_token(2)}.txt", fake_token(1) + "\n")
        self.assertFinds("github-pat: line 1", "in a file whose name", base=base)

    def test_file_name_with_the_value_of_a_message_is_not_printed(self):
        value = "".join(random.Random(6).choices(string.ascii_letters + string.digits, k=40))
        self.commit(f"{value}.txt", fake_token() + "\n", f'Set api_key = "{value}"')
        result = self.scan()
        self.assertFalse(value in result.stdout + result.stderr, "the scan printed a value")
        self.assertEqual(result.returncode, 1)
        self.assertIn("generic-api-key: the message of commit", result.stdout)

    def test_no_value_is_written_to_disk(self):
        # Stands in for gitleaks: runs the real one, then looks for the value in new files before
        # the scan can remove them.
        folder = self.repo.parent
        (folder / "bin").mkdir()
        (folder / "tmp").mkdir()
        wrapper = folder / "bin" / "gitleaks"
        wrapper.write_text(f"""#!{sys.executable}
import pathlib, subprocess, sys
code = subprocess.run([{shutil.which("gitleaks")!r}, *sys.argv[1:]]).returncode
folder = pathlib.Path({str(folder)!r})
with open(folder / "calls", "a") as calls:
    calls.write("call\\n")
reports = [a.split("=", 1)[1] for a in sys.argv if a.startswith("--report-path=")]
for path in [*(folder / "tmp").rglob("*"), *map(pathlib.Path, reports)]:
    if path.is_file() and (folder / "value").read_bytes() in path.read_bytes():
        (folder / "leaked").touch()
sys.exit(code)
""", encoding="utf-8")
        wrapper.chmod(0o700)
        (folder / "value").write_text(fake_token(2), encoding="utf-8")
        # One commit with a finding in a file and another value in its message.
        self.commit("a.txt", fake_token(1) + "\n", f"Use {fake_token(2)}")
        path = os.pathsep.join([str(folder / "bin"), os.environ["PATH"]])
        result = self.scan(env=dict(os.environ, PATH=path, TMPDIR=str(folder / "tmp")))
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertTrue((folder / "calls").exists(), "the stand-in did not run")
        self.assertFalse((folder / "leaked").exists(), "a report on disk held a value")

    def test_inline_comment_cannot_allow_a_secret(self):
        self.commit("a.txt", fake_token() + " # gitleaks" + ":allow\n")
        self.assertFinds("github-pat")

    def test_allowlist_covers_the_source_hash_and_nothing_else(self):
        digits = "".join(random.Random(3).choices("0123456789abcdef", k=64))
        line = f'  "tokens_source_sha256": "{digits}"\n'
        base = self.commit("core/resources/mermaid/SOURCE.json", "{\n" + line + "}\n")
        self.assertClean()
        self.commit("core/resources/mermaid/OTHER.json", "{\n" + line + "}\n")
        self.assertFinds("generic-api-key", "OTHER.json", base=base)
        base = self.git("rev-parse", "HEAD")
        self.commit("core/resources/mermaid/SOURCE.json", f'{{\n"note": "{fake_token()}"\n}}\n')
        self.assertFinds("github-pat", "SOURCE.json", base=base)

    def test_scan_that_cannot_run_is_not_a_pass(self):
        self.commit("a.txt", "clean\n")
        self.assertEqual(self.scan(base="no-such-commit").returncode, 2)
        shallow = self.repo.parent / "shallow"
        self.git("clone", "--quiet", "--depth=1", self.repo.as_uri(), str(shallow))
        self.git("-C", str(shallow), "fetch", "--quiet", "--depth=1", "origin", self.base)
        self.assertEqual(self.scan(repo=shallow).returncode, 2)
        tools = self.repo.parent / "bin"
        tools.mkdir()
        (tools / "git").symlink_to(shutil.which("git"))
        result = self.scan(env=dict(os.environ, PATH=str(tools)))
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
        (self.repo / ".gitleaks.toml").write_text("not a configuration", encoding="utf-8")
        self.assertEqual(self.scan().returncode, 2)


class WorkflowTest(unittest.TestCase):
    def test_gitleaks_is_pinned_checked_and_runs_read_only(self):
        text = WORKFLOW.read_text(encoding="utf-8")
        self.assertRegex(text, r"GITLEAKS_VERSION: \d+\.\d+\.\d+\n")
        self.assertRegex(text, r"GITLEAKS_SHA256: [0-9a-f]{64}\n")
        self.assertLess(text.index("sha256sum --check"), text.index("tar -x"))
        self.assertIn("permissions:\n  contents: read\n", text)
        self.assertEqual(text.count("permissions:"), 1)
        self.assertNotIn("pull_request_target", text)


if __name__ == "__main__":
    unittest.main()
