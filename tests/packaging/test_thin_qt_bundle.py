# SPDX-License-Identifier: MPL-2.0
"""packaging/macos/ThinQtBundle.cmake on stand-in libraries with two architectures."""
import os
import subprocess
import tempfile
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[2] / "packaging/macos/ThinQtBundle.cmake"
CMAKE = os.environ.get("FAIFOCODE_TEST_CMAKE", "cmake")


def archs(path):
    return sorted(subprocess.check_output(["/usr/bin/lipo", "-archs", str(path)], text=True).split())


class ThinQtBundle(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.app = Path(directory.name) / "FaifoCode.app"
        contents = self.app / "Contents"
        source = Path(directory.name) / "stand-in.c"
        source.write_text("int stand_in(void) { return 0; }\n")
        self.qt = contents / "Frameworks/QtCore.framework/Versions/A/QtCore"
        self.plugin = contents / "PlugIns/tls/libbackend.dylib"
        self.other = contents / "Frameworks/Sparkle.framework/Versions/B/Sparkle"
        for library in (self.qt, self.plugin, self.other):
            library.parent.mkdir(parents=True)
            subprocess.check_call(["/usr/bin/clang", "-arch", "arm64", "-arch", "x86_64",
                                   "-dynamiclib", str(source), "-o", str(library)])
        (self.qt.parent / "Info.plist").write_text("not a program\n")
        (contents / "Frameworks/QtCore.framework/QtCore").symlink_to("Versions/A/QtCore")

    def run_script(self, architectures):
        return subprocess.run([CMAKE, f"-DFAIFOCODE_APP_BUNDLE={self.app}",
                               f"-DFAIFOCODE_BUNDLE_ARCHITECTURES={architectures}", "-P", str(SCRIPT)],
                              capture_output=True, text=True)

    def test_one_architecture_thins_what_came_from_qt(self):
        result = self.run_script("arm64")
        self.assertEqual(result.returncode, 0, result.stderr)
        for library in (self.qt, self.plugin):
            self.assertEqual(archs(library), ["arm64"])
            subprocess.check_call(["/usr/bin/codesign", "--verify", "--strict", str(library)])
        self.assertEqual(archs(self.other), ["arm64", "x86_64"])

    def test_two_architectures_keep_the_bundle_universal(self):
        result = self.run_script("arm64;x86_64")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(archs(self.qt), ["arm64", "x86_64"])

    def test_a_missing_architecture_stops_the_install(self):
        result = self.run_script("ppc64")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("has no ppc64 code", result.stderr)


if __name__ == "__main__":
    unittest.main()
