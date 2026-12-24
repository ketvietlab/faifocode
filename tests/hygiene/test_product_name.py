"""The product is FaifoCode (ADR 0141). The old name must not come back.

Only two kinds of KetPlus names stay: protocol constants shared with the hosted relay and the
mobile app, and the names of the external KetPlus Syntax dependency. Diagnostics print paths and
line numbers only.
"""
from pathlib import Path
import re
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[2]
OLD_NAME = re.compile(r"k[eé]tplus", re.I)
KEPT = re.compile(
    # Protocol constants shared with the hosted relay and the mobile app (ADR 0141).
    r"ketplus\.(?:control\.v2|atlas\.v1|cloud-item-key\.v1|relay)"
    r"|ketplus-session-key-v1"
    r"|dev\.ketplus\.remote\.control\."
    r"|X-KetPlus-[\w-]*"
    r"|ketplus://"
    r"|ketplus_device_"
    r"|\\?\"ketplus\\?\""  # the canonical tuple's first element, also escaped
    r"|api\.ketplus\.app"
    r"|ketplus-staging\.ketviet\.vn"
    # The external KetPlus Syntax library and the FaifoQt profile named after it.
    r"|ketplus::syntax"
    r"|ketplus/syntax/"
    r"|KETPLUS_SYNTAX_\w*"
    r"|ketplus[-_]syntax"
    r"|KetPlus[- ]Syntax"
    r"|faifo::Profile::ketPlus"
)
# Records of what shipped under the old name, and the files that explain the rename.
HISTORY = (
    "docs/security-audit/",
    "docs/evidence/",
    "benchmarks/results/",
    "core/benchmarks/results/",
)
EXPLAINS_RENAME = {
    ".gitleaksignore",  # names files as they were called in old commits
    "tests/hygiene/test_product_name.py",
    "tests/hygiene/test_public_tree.py",  # names private repositories so they stay out
    "TRADEMARKS.md",  # the earlier names stay trademarks
    "docs/decisions/0141-faifocode-rename.md",
}


def exempt(name):
    return name.startswith(HISTORY) or "/evidence/" in name or name in EXPLAINS_RENAME


def has_old_name(text):
    return bool(OLD_NAME.search(KEPT.sub("", text)))


def old_name_lines(name, text):
    if exempt(name):
        return []
    return [number for number, line in enumerate(text.splitlines(), 1) if has_old_name(line)]


class ProductNameTest(unittest.TestCase):
    def test_rejects_old_names(self):
        for payload in ("Open KétPlus", "KetPlus.app/Contents", "ketplus_daemon", "KETPLUS_EDITION",
                        "Ketsuite/KetPlus", "dev.ketplus.editor", "[KetPlus agent message]",
                        "https://github.com/ketvietlab/ketplus/issues", "ketPlusVersion"):
            self.assertTrue(old_name_lines("src/example.cpp", payload), payload)

    def test_allows_protocol_constants_and_dependency_names(self):
        for payload in ("ketplus.control.v2", "X-KetPlus-Control-Version", "ketplus://pair?code=1",
                        "QStringLiteral(\"ketplus\")", "[\\\"ketplus\\\",2,", "dev.ketplus.remote.control.sessions",
                        "ketplus::syntax::Token", "https://github.com/ketvietlab/ketplus-syntax.git",
                        "KetPlus-Syntax-MPL-2.0.txt", "faifo::Profile::ketPlus"):
            self.assertEqual(old_name_lines("src/example.cpp", payload), [], payload)

    def test_tracked_tree(self):
        names = subprocess.check_output(["git", "ls-files", "-z"], cwd=ROOT).decode().split("\0")
        failures = []
        for name in filter(None, names):
            if not exempt(name) and has_old_name(name):
                failures.append(f"{name}: path")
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
        self.assertEqual(failures, [], "Old product name (ADR 0141):\n" + "\n".join(failures))


if __name__ == "__main__":
    unittest.main()
