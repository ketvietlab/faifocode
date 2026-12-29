#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""The install of the Linux browser runtime refuses a runtime with something missing."""
import json
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
APP = ROOT / "apps/browser"
SKILL = ".claude/skills/faifocode-browser"


class BrowserRuntimeFilesTest(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.scratch = Path(scratch.name)
        self.runtime = self.scratch / "runtime"
        shutil.copytree(APP / "src", self.runtime / "src")
        shutil.copytree(APP / SKILL, self.runtime / SKILL)
        for name in ("package.json", "package-lock.json"):
            shutil.copy(APP / name, self.runtime / name)
        lock = json.loads((APP / "package-lock.json").read_text())
        self.packages = [name for name, entry in lock["packages"].items()
                         if name and not entry.keys() & {"dev", "optional", "devOptional", "peer"}]
        for name in self.packages:
            self.write(f"{name}/package.json", "{}")
        self.write("bin/node", "")
        self.write("licenses/Node.js-LICENSE", "")
        self.write("licenses/dependency-LICENSE", "")
        self.write("THIRD_PARTY_NOTICES.md",
                   "Texts are in `licenses/`.\n| a | licenses/dependency-LICENSE |\n")

    def write(self, name, text):
        path = self.runtime / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    def check(self):
        script = self.scratch / "check.cmake"
        script.write_text(
            f'include("{(ROOT / "cmake/FaifoCodeBrowserRuntime.cmake").as_posix()}")\n'
            f'faifocode_browser_check_runtime_files("{APP.as_posix()}" "{self.runtime.as_posix()}")\n')
        return subprocess.run(["cmake", "-P", str(script)], capture_output=True, text=True)

    def test_complete_runtime_passes(self):
        result = self.check()
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_each_missing_part_is_refused(self):
        self.assertTrue(self.packages)
        parts = ["bin/node", "src/mcp.mjs", "src/origin-proxy.mjs", f"{SKILL}/SKILL.md",
                 "package.json", "THIRD_PARTY_NOTICES.md", "licenses/Node.js-LICENSE",
                 "licenses/dependency-LICENSE", *(f"{name}/package.json" for name in self.packages)]
        for part in parts:
            with self.subTest(part=part):
                path = self.runtime / part
                kept = path.read_bytes()
                path.unlink()
                result = self.check()
                path.write_bytes(kept)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("is incomplete", " ".join(result.stderr.split()))

    def test_install_checks_before_removing_the_old_runtime(self):
        recipe = (ROOT / "packaging/linux/BrowserRuntime.cmake").read_text()
        self.assertLess(recipe.index("faifocode_browser_check_runtime_files("),
                        recipe.index("file(REMOVE_RECURSE"))


if __name__ == "__main__":
    unittest.main()
