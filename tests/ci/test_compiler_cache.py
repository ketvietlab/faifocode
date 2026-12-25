#!/usr/bin/env python3
"""Tests for tools/ci/compiler_cache.sh with stand-ins for gh and sccache."""

import io
import json
import os
import shutil
import subprocess
import tarfile
import tempfile
import time
import unittest
import zipfile
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[2] / "tools/ci/compiler_cache.sh"

# Answers the listing through the script's own jq filter, and a download with the archive.
GH = """#!/usr/bin/env bash
echo "$2" >> "$FAKE/calls"
case "$2" in
  */zip) cat "$FAKE/archive.zip" ;;
  *) [ -f "$FAKE/list.json" ] && jq -r "$4" "$FAKE/list.json" ;;
esac
"""


def artifact(identifier, branch="integration", head=1, expired=False):
    run = {"head_branch": branch, "head_repository_id": head, "repository_id": 1}
    return {"id": identifier, "expired": expired, "workflow_run": run}


@unittest.skipUnless(shutil.which("jq"), "needs jq")
class CompilerCacheTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name).resolve()
        self.fake = self.root / "fake"
        self.fake.mkdir()
        for name, text in (("gh", GH), ("sccache", "#!/bin/sh\nexit 0\n")):
            (self.fake / name).write_text(text)
            (self.fake / name).chmod(0o755)
        self.objects = self.root / ".cache/sccache"

    def run_script(self, *arguments, ref="refs/heads/feature", tools=None):
        env = dict(
            os.environ,
            PATH=f"{self.fake}{os.pathsep}{tools or os.environ['PATH']}",
            FAKE=str(self.fake),
            SCCACHE_PATH=str(self.fake / "sccache"),
            RUNNER_OS="Linux",
            GITHUB_REF=ref,
            GITHUB_REPOSITORY="owner/name",
            GITHUB_ENV=str(self.root / "env"),
            GITHUB_OUTPUT=str(self.root / "output"),
        )
        done = subprocess.run(
            ["bash", str(SCRIPT), *arguments], cwd=self.root, env=env, text=True, capture_output=True
        )
        self.assertEqual(done.returncode, 0, done.stderr)
        return done.stdout

    def store(self, artifacts, broken=False):
        (self.fake / "list.json").write_text(json.dumps({"artifacts": artifacts}))
        packed = io.BytesIO()
        with tarfile.open(fileobj=packed, mode="w") as tar:
            info = tarfile.TarInfo("sccache/a/old")
            info.size, info.mtime = 3, 1_700_000_000
            tar.addfile(info, io.BytesIO(b"old"))
        with zipfile.ZipFile(self.fake / "archive.zip", "w") as archive:
            archive.writestr("sccache.tar", b"no tar" if broken else packed.getvalue())

    def calls(self):
        path = self.fake / "calls"
        return path.read_text().splitlines() if path.exists() else []

    def test_restores_the_newest_objects_of_integration(self):
        self.store([artifact(9, branch="feature"), artifact(8, head=2), artifact(7, expired=True),
                    artifact(6), artifact(5)])
        self.assertIn("restored 1 objects from artifact 6", self.run_script("restore", "cache-x"))
        self.assertEqual((self.objects / "a/old").read_text(), "old")
        self.assertEqual(self.calls()[-1], "repos/owner/name/actions/artifacts/6/zip")
        self.assertIn(f"SCCACHE_DIR={self.objects}", (self.root / "env").read_text())

    def test_restores_without_unzip(self):
        tools = self.root / "tools"
        tools.mkdir()
        for name in ("bash", "cat", "find", "jq", "mkdir", "python3", "rm", "tar", "touch", "tr", "wc"):
            (tools / name).symlink_to(shutil.which(name))
        self.store([artifact(6)])
        restored = self.run_script("restore", "cache-x", tools=tools)
        self.assertIn("restored 1 objects from artifact 6", restored)

    def test_starts_empty_without_stored_objects(self):
        self.store([artifact(9, branch="feature")])
        self.assertIn("has stored none", self.run_script("restore", "cache-x"))
        self.assertTrue(self.objects.is_dir())

    def test_a_failing_service_or_archive_only_warns(self):
        self.assertIn("has stored none", self.run_script("restore", "cache-x"))
        self.store([artifact(6)], broken=True)
        self.assertIn("::warning::", self.run_script("restore", "cache-x"))
        self.assertEqual(list(self.objects.iterdir()), [])

    def test_the_production_branch_restores_nothing(self):
        self.store([artifact(6)])
        self.run_script("restore", "cache-x", ref="refs/heads/main")
        self.assertEqual(self.calls(), [])

    def test_only_integration_stores_and_drops_unused_objects(self):
        self.store([artifact(6)])
        self.run_script("restore", "cache-x")
        time.sleep(0.05)
        (self.objects / "new").write_text("new")
        for ref in ("refs/heads/feature", "refs/pull/1/merge"):
            self.run_script("pack", ref=ref)
            self.assertFalse((self.root / "output").exists())
        self.run_script("pack", ref="refs/heads/integration")
        self.assertEqual((self.root / "output").read_text(), "save=true\n")
        with tarfile.open(self.root / ".cache/sccache.tar") as tar:
            self.assertEqual([m.name for m in tar if m.isfile()], ["sccache/new"])


if __name__ == "__main__":
    unittest.main()
