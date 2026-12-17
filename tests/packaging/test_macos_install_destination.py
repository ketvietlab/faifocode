"""Check the macOS staging guard without touching installed apps."""

import os
from pathlib import Path
import plistlib
import subprocess
import sys
import tempfile
import unittest


SCRIPT = (Path(__file__).resolve().parents[2]
          / "packaging/macos/CheckFaifoCodeInstallDestination.cmake")


@unittest.skipUnless(sys.platform == "darwin", "uses macOS PlistBuddy")
class InstallDestinationTest(unittest.TestCase):
    def test_bundle_identity(self):
        for identity, allowed in (
            (None, True),
            ("dev.faifocode.pro", True),
            ("dev.faifocode.lite", False),
            ("dev.example.foreign", False),
        ):
            with self.subTest(identity=identity), tempfile.TemporaryDirectory() as scratch:
                bundle = Path(scratch) / "Applications/FaifoCode.app"
                if identity:
                    plist = bundle / "Contents/Info.plist"
                    plist.parent.mkdir(parents=True)
                    plist.write_bytes(plistlib.dumps({"CFBundleIdentifier": identity}))
                result = self.run_guard(scratch)
                self.assertEqual(result.returncode == 0, allowed, result.stderr)
                if identity == "dev.faifocode.lite":
                    self.assertIn("old Lite editor", result.stderr)
                if identity:
                    self.assertEqual(plistlib.loads(plist.read_bytes())["CFBundleIdentifier"],
                                     identity)

    def test_dangling_symlink_is_rejected(self):
        with tempfile.TemporaryDirectory() as scratch:
            destination = Path(scratch) / "Applications/FaifoCode.app"
            destination.parent.mkdir()
            destination.symlink_to("absent.app")
            result = self.run_guard(scratch)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("physical install destination", result.stderr)

    def run_guard(self, scratch):
        return subprocess.run(
            [os.environ.get("FAIFOCODE_TEST_CMAKE", "cmake"),
             "-DCMAKE_INSTALL_PREFIX=/Applications", "-P", str(SCRIPT)],
            env=dict(os.environ, DESTDIR=scratch), capture_output=True, text=True, check=False,
        )


if __name__ == "__main__":
    unittest.main()
