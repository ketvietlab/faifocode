#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Packages must not hold Claude: packaging/CheckNoClaude.cmake and the sidecar staging."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
CHECK = ROOT / "packaging/CheckNoClaude.cmake"
STAGE = ROOT / "apps/daemon/providers/claude-sidecar/package-sidecar.mjs"
SIDECAR = "lib/faifocode/claude-sidecar"


class CheckNoClaude(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        # A tree under a folder whose name matches must not count against its content.
        self.tree = Path(folder.name) / "claude-agent-sdk-checkout/stage"
        self.tree.mkdir(parents=True)

    def add(self, name):
        path = self.tree / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.touch()

    def check(self, define="TREE"):
        return subprocess.run(["cmake", f"-D{define}={self.tree}", "-P", str(CHECK)],
                              capture_output=True, text=True)

    def test_our_own_files_pass(self):
        for name in (f"{SIDECAR}/index.mjs", f"{SIDECAR}/package.json", f"{SIDECAR}/runtime.json",
                     "lib/faifocode/faifocode-browser/.claude/skills/faifocode-browser/SKILL.md",
                     "lib/faifocode/faifocode-browser/node_modules/playwright-core/package.json",
                     "share/icons/claude.svg"):
            self.add(name)
        result = self.check()
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_each_form_of_claude_is_named(self):
        for name in (f"{SIDECAR}/node_modules/standardwebhooks/package.json",
                     "Contents/Resources/claude-sidecar/node_modules/zod/package.json",
                     "x/node_modules/@anthropic-ai/sdk/package.json",
                     "x/claude-agent-sdk-linux-x64/LICENSE",
                     "x/node_modules/@zed-industries/claude-code-acp/index.js",
                     "x/node_modules/@agentclientprotocol/claude-agent-acp/index.js",
                     "x/node_modules/@vendor/claude-code/cli.js",
                     "bin/claude", "bin/claude.exe"):
            with self.subTest(name=name):
                shutil.rmtree(self.tree)
                self.tree.mkdir()
                self.add(name)
                result = self.check()
                self.assertNotEqual(result.returncode, 0, name)
                self.assertIn("does not ship", result.stderr)

    def test_cpack_checks_its_own_staging_folder(self):
        self.add("bin/claude")
        self.assertNotEqual(self.check("CPACK_TEMPORARY_DIRECTORY").returncode, 0)

    @unittest.skipUnless(shutil.which("node"), "staging needs Node")
    def test_the_sidecar_without_the_sdk_passes_and_needs_no_npm(self):
        out = self.tree / SIDECAR
        result = subprocess.run(["node", str(STAGE), "--out", str(out), "--without-sdk"],
                                capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        names = {path.name for path in out.iterdir()}
        self.assertLessEqual({"index.mjs", "package.json", "runtime.json"}, names)
        self.assertNotIn("node_modules", names)
        self.assertNotIn("package-lock.json", names)
        self.assertNotIn("sdk", (out / "runtime.json").read_text())
        self.assertEqual(self.check().returncode, 0)


if __name__ == "__main__":
    unittest.main()
