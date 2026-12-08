"""The product is FaifoCode (ADR 0141). Old product names must not come back in text people read.

Code identifiers, data paths and protocol constants still say ketplus until their own steps land;
this guard covers the names that are already gone. Diagnostics print paths and line numbers only.
"""
from pathlib import Path
import re
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[2]
OLD_NAMES = re.compile(
    r"KétPlus"
    r"|KetPlus(?:\.app|\.exe| Pro\b| App\b| Mobile\b| Computer\b| Terminal\b| CM\b)"
    r"|github\.com/ketvietlab/ketplus(?![-\w])"
)
# Records of what shipped under the old name, and the places that explain the rename.
HISTORY = (
    "docs/security-audit/artifacts/",
    "docs/evidence/",
    "benchmarks/results/",
    "core/benchmarks/results/",
)
EXPLAINS_RENAME = {
    "tests/hygiene/test_product_name.py",
    "docs/decisions/0141-faifocode-rename.md",
    "docs/project-status.md",
    "core/tests/TerminalAppTest.cpp",  # asserts the old name is gone from the window
}
# Settings names; they move with the settings migration (ADR 0141, step 3).
MIGRATES_LATER = {"core/src/main.cpp", "core/src/terminal_app/main.cpp"}


def old_name_lines(name, text):
    if name.startswith(HISTORY) or name in EXPLAINS_RENAME | MIGRATES_LATER:
        return []
    return [number for number, line in enumerate(text.splitlines(), 1) if OLD_NAMES.search(line)]


class ProductNameTest(unittest.TestCase):
    def test_rejects_old_product_names(self):
        for payload in ("Open KétPlus", "KetPlus.app/Contents", "KetPlus Pro", "Pair the KetPlus App",
                        "KetPlus Computer.app", "https://github.com/ketvietlab/ketplus/issues"):
            self.assertTrue(old_name_lines("docs/example.md", payload), payload)

    def test_allows_identifiers_and_constants(self):
        for payload in ("FaifoCodeCM::ui", "ketplus_daemon", "ketplus.control.v2", "Ketsuite/KetPlus",
                        "[KetPlus agent message]", "https://github.com/ketvietlab/ketplus-syntax",
                        "X-KetPlus-Control-Version", "KetPlus Syntax"):
            self.assertEqual(old_name_lines("src/example.cpp", payload), [], payload)

    def test_tracked_tree(self):
        names = subprocess.check_output(["git", "ls-files", "-z"], cwd=ROOT).decode().split("\0")
        failures = []
        for name in names:
            path = ROOT / name
            if not path.is_file():
                continue
            try:
                data = path.read_bytes()
                if b"\0" in data:
                    continue
                text = data.decode("utf-8")
            except (UnicodeError, OSError):
                continue
            failures.extend(f"{name}:{line}" for line in old_name_lines(name, text))
        self.assertEqual(failures, [], "Old product names (ADR 0141):\n" + "\n".join(failures))


if __name__ == "__main__":
    unittest.main()
