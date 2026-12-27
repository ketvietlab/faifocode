# SPDX-License-Identifier: MPL-2.0
"""The SBOM gate of the release paths: what must stop a package, and what must not stop an install."""
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "packaging"))
import component_sbom  # noqa: E402

MANIFEST = {
    "schemaVersion": 1,
    "pinned": [
        {"id": "term", "name": "Term", "version": "1.0", "license": "MIT", "linkage": "static",
         "url": "https://example.invalid/term", "notices": ["Term-MIT.txt"], "products": ["desktop"]}],
    "libraries": [
        {"id": "qt", "name": "Qt", "license": "LGPL-3.0-only", "url": "https://example.invalid/qt",
         "notices": ["LGPL-3.0.txt", "Qt-Third-Party-Notices.txt"]},
        {"id": "icu", "name": "ICU", "license": "Unicode-3.0", "url": "https://example.invalid/icu",
         "files": ["libicu*.so.*"], "notices": ["ICU.txt"]}],
}
QT_NOTICES = "Yoga 2.0.1\n  License: MIT\n\nMD5\n  License: CC0-1.0\n\n== License texts defined by Qt\n"


def elf(build_id, extra=b""):
    """A 64-bit ELF file with a GNU build ID; `extra` stands for what patchelf or strip changes."""
    note = struct.pack("<III", 4, len(build_id), 3) + b"GNU\0" + build_id
    header = (b"\x7fELF\x02\x01\x01" + bytes(9) + struct.pack("<HHIQQQIHHHHHH", 3, 62, 1, 0, 64, 0, 0, 64, 56, 1, 0, 0, 0))
    return header + struct.pack("<IIQQQQQQ", 4, 4, 120, 0, 0, len(note), len(note), 4) + note + extra


def pe(version):
    """A Windows DLL as far as its version resource goes."""
    major, minor, build, revision = (int(part) for part in (version + ".0").split(".")[:4])
    return b"MZ" + bytes(62) + struct.pack("<IIII", 0xFEEF04BD, 0x10000, major << 16 | minor, build << 16 | revision)


def mach_o(uuid):
    """A 64-bit Mach-O file that carries only its LC_UUID."""
    header = b"\xcf\xfa\xed\xfe" + struct.pack("<iiIIIII", 0x0100000C, 0, 6, 1, 24, 0, 0)
    return header + struct.pack("<II", 0x1B, 24) + uuid


def universal(*slices):
    offsets = [4096 * (index + 1) for index in range(len(slices))]
    content = b"\xca\xfe\xba\xbe" + struct.pack(">I", len(slices))
    for offset, part in zip(offsets, slices):
        content += struct.pack(">iiIII", 0x0100000C, 0, offset, len(part), 12)
    for offset, part in zip(offsets, slices):
        content += bytes(offset - len(content)) + part
    return content


class ComponentSbomTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name).resolve()
        self.stage, self.sdk = self.root / "stage", self.root / "sdk"
        self.licenses = self.stage / "share/licenses/faifocode"
        self.write(self.stage / "bin/faifoengine", elf(b"own-program"))
        self.write(self.stage / "lib/libQt6Core.so.6.1.2", elf(b"qt-core", b"changed by patchelf"))
        self.write(self.stage / "lib/libicuuc.so.73.2", elf(b"icu"))
        self.write(self.sdk / "lib/libQt6Core.so.6.1.2", elf(b"qt-core"))
        self.write(self.sdk / "lib/libicuuc.so.73.2", elf(b"icu"))
        for name in ("LICENSE", "Term-MIT.txt", "LGPL-3.0.txt", "ICU.txt"):
            self.write(self.licenses / name, b"license text")
        self.write(self.licenses / "Qt-Third-Party-Notices.txt", QT_NOTICES.encode())

    @staticmethod
    def write(path, content):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content)

    def collect(self, product="desktop"):
        return component_sbom.collect(self.stage, product, "1.2.3", [f"qt@6.1.2={self.sdk}"], manifest=MANIFEST)

    def problems(self):
        return component_sbom.check(self.stage, MANIFEST)[0]

    def packages(self):
        document = json.loads((self.licenses / "SBOM.spdx.json").read_text())
        return {package["name"]: package for package in document["packages"]}

    def test_complete_package_passes(self):
        self.assertEqual(self.collect(), [])
        self.assertEqual(self.problems(), [])
        versions = {name: package["versionInfo"] for name, package in self.packages().items()}
        self.assertEqual(versions, {"FaifoCode": "1.2.3", "Term": "1.0", "Qt": "6.1.2", "ICU": "73.2",
                                    "Yoga": "2.0.1", "MD5": "NOASSERTION"})

    def test_missing_sbom_fails(self):
        self.assertEqual(self.problems(), ["The package has no SBOM.spdx.json"])

    def test_foreign_sbom_fails(self):
        for content in (b"{}", b"not json", b'{"packages": [], "comment": ""}'):
            self.write(self.licenses / "SBOM.spdx.json", content)
            self.assertEqual(self.problems(), ["SBOM.spdx.json is not one written by component_sbom.py"])

    def test_library_of_unknown_origin_fails(self):
        self.write(self.stage / "lib/libmystery.so.1", elf(b"mystery"))
        self.assertEqual(self.collect(), ["lib/libmystery.so.1"])
        self.assertEqual(self.problems(), ["Nobody knows which component lib/libmystery.so.1 belongs to"])

    def test_a_library_name_is_not_enough(self):
        # Another build of Qt under the same name is not the Qt whose version and notices are listed.
        self.write(self.stage / "lib/libQt6Core.so.6.1.2", elf(b"another"))
        self.assertEqual(self.collect(), ["lib/libQt6Core.so.6.1.2"])
        self.assertTrue(self.problems())

    def test_a_thinned_copy_of_a_universal_library_is_known(self):
        arm, intel = mach_o(b"a" * 16), mach_o(b"x" * 16)
        self.write(self.sdk / "lib/libqcocoa.dylib", universal(arm, intel))
        self.write(self.stage / "lib/libqcocoa.dylib", arm)
        self.assertEqual(self.collect(), [])
        self.assertEqual(self.problems(), [])

    def test_another_build_under_a_universal_library_name_fails(self):
        self.write(self.sdk / "lib/libqcocoa.dylib", universal(mach_o(b"a" * 16), mach_o(b"x" * 16)))
        self.write(self.stage / "lib/libqcocoa.dylib", mach_o(b"o" * 16))
        self.assertEqual(self.collect(), ["lib/libqcocoa.dylib"])

    def test_file_added_or_replaced_after_the_sbom_fails(self):
        self.collect()
        self.write(self.stage / "lib/libicuuc.so.73.2", elf(b"replaced"))
        self.write(self.stage / "lib/libnew.so", elf(b"new"))
        text = "{} is not the file the SBOM describes, or is not in it"
        self.assertEqual(self.problems(), [text.format("lib/libicuuc.so.73.2"), text.format("lib/libnew.so")])

    def test_missing_license_text_fails(self):
        self.collect()
        (self.licenses / "ICU.txt").unlink()
        self.assertEqual(self.problems(), [
            "ICU 73.2: the license text share/licenses/faifocode/ICU.txt is not installed"])

    def test_empty_license_text_fails(self):
        for content in (b"", b" \n\t\n"):
            self.write(self.licenses / "ICU.txt", content)
            self.collect()
            self.assertEqual(self.problems(), [
                "ICU 73.2: the license text share/licenses/faifocode/ICU.txt is empty"])

    def npm(self, folder, name, version):
        self.write(self.stage / "lib/node_modules" / folder / "package.json",
                   json.dumps({"name": name, "version": version, "license": "MIT"}).encode())
        self.write(self.stage / "lib/node_modules" / folder / "LICENSE", b"license text")

    def test_npm_packages_are_compared_with_the_sbom(self):
        self.npm("left", "left", "1.0.0")
        self.npm("@a/b", "@a/b", "2.0.0")
        self.collect()
        self.assertEqual(self.problems(), [])
        added = "lib/node_modules/{} holds the npm package {}, which is not in the SBOM"
        gone = "The SBOM lists the npm package {} in lib/node_modules/{}, which is not installed"
        # A new package, also one that is a copy of a listed package in another folder.
        for folder, name in (("new", "new"), ("new/node_modules/left", "left")):
            with self.subTest(folder):
                self.npm(folder, name, "1.0.0")
                self.assertEqual(self.problems(), [added.format(folder, f"{name} 1.0.0")])
                shutil.rmtree(self.stage / "lib/node_modules/new")
        # Another version or name in a listed folder.
        for name, version in (("left", "1.0.1"), ("right", "1.0.0")):
            with self.subTest(name=name, version=version):
                self.npm("left", name, version)
                self.assertEqual(self.problems(), [added.format("left", f"{name} {version}"),
                                                   gone.format("left 1.0.0", "left")])
        self.npm("left", "left", "1.0.0")
        shutil.rmtree(self.stage / "lib/node_modules/@a")
        self.assertIn(gone.format("@a/b 2.0.0", "@a/b"), self.problems())

    def test_embedded_data_is_listed(self):
        manifest = json.loads(json.dumps(MANIFEST))
        manifest["pinned"].append({**MANIFEST["pinned"][0], "id": "font", "name": "Font", "linkage": "embedded"})
        component_sbom.collect(self.stage, "desktop", "1.2.3", [f"qt@6.1.2={self.sdk}"], manifest=manifest)
        self.assertEqual(self.packages()["Font"]["comment"], "Embedded in the programs as data.")
        self.collect()
        self.assertEqual(component_sbom.check(self.stage, manifest)[0],
                         ["Font is built into the programs but not in the SBOM"])

    def test_empty_qt_notices_fail(self):
        self.write(self.licenses / "Qt-Third-Party-Notices.txt", b"Qt third-party notices")
        self.collect()
        self.assertEqual(self.problems(), ["Qt-Third-Party-Notices.txt lists nothing"])

    def test_missing_static_component_fails(self):
        self.collect()
        path = self.licenses / "SBOM.spdx.json"
        document = json.loads(path.read_text())
        document["packages"] = [package for package in document["packages"] if package["name"] != "Term"]
        path.write_text(json.dumps(document))
        self.assertEqual(self.problems(), ["Term is built into the programs but not in the SBOM"])

    def test_component_is_only_expected_in_its_products(self):
        self.collect("daemon")
        self.assertNotIn("Term", self.packages())
        self.assertEqual(self.problems(), [])

    def test_two_versions_of_a_library_are_refused(self):
        self.write(self.stage / "lib/libicudata.so.74.1", elf(b"icu-data"))
        self.write(self.sdk / "lib/libicudata.so.74.1", elf(b"icu-data"))
        with self.assertRaisesRegex(ValueError, "Two versions of icu"):
            self.collect()


class MicrosoftRuntimeTest(unittest.TestCase):
    """The Microsoft DLLs of a Windows package carry the versions of several products."""
    INSTALLED = {"d3dcompiler_47.dll": "10.0.26100.9457", "dxcompiler.dll": "10.0.19041.5609",
                 "dxil.dll": "101.6.2112.13",
                 "vcruntime140.dll": "14.44.35211", "msvcp140.dll": "14.44.35211",
                 "ucrtbase.dll": "10.0.26100.9457", "api-ms-win-crt-heap-l1-1-0.dll": "10.0.26100.9457"}

    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.stage = Path(directory.name).resolve() / "stage"
        self.licenses = self.stage / "share/licenses/faifocode"
        ComponentSbomTest.write(self.stage / "bin/faifoengine.exe", pe("1.2.3.0"))
        ComponentSbomTest.write(self.licenses / "LICENSE", b"license text")
        for name, version in self.INSTALLED.items():
            ComponentSbomTest.write(self.stage / "bin" / name, pe(version))
        source = json.loads((ROOT / "packaging/components.json").read_text(encoding="utf-8"))
        self.manifest = {"pinned": [], "libraries": source["libraries"]}

    def collect(self):
        return component_sbom.collect(self.stage, "daemon", "1.2.3", manifest=self.manifest)

    def test_each_library_is_listed_with_its_own_version(self):
        self.assertEqual(self.collect(), [])
        self.assertEqual(component_sbom.check(self.stage, self.manifest)[0], [])
        document = json.loads((self.licenses / "SBOM.spdx.json").read_text(encoding="utf-8"))
        listed = {reference["referenceLocator"].partition("#")[0]: package["versionInfo"]
                  for package in document["packages"] if package["SPDXID"] != "SPDXRef-Product"
                  for reference in package["externalRefs"] if reference["referenceType"] == "native-file"}
        self.assertEqual(listed, {f"bin/{name}": version for name, version in self.INSTALLED.items()})

    def test_two_versions_of_one_library_are_refused(self):
        ComponentSbomTest.write(self.stage / "bin/other/d3dcompiler_47.dll", pe("6.3.9600.16384"))
        with self.assertRaisesRegex(ValueError, "Two versions of d3dcompiler are installed"):
            self.collect()

    def test_every_library_with_two_versions_is_reported_at_once(self):
        ComponentSbomTest.write(self.stage / "bin/concrt140.dll", pe("14.29.30133"))
        ComponentSbomTest.write(self.stage / "bin/other/ucrtbase.dll", pe("10.0.19041.1"))
        with self.assertRaises(ValueError) as refused:
            self.collect()
        message = str(refused.exception)
        for expected in ("Two versions of msvc-runtime", "bin/concrt140.dll 14.29.30133",
                         "Two versions of universal-crt", "bin/other/ucrtbase.dll 10.0.19041.1",
                         "bin/ucrtbase.dll 10.0.26100.9457"):
            self.assertIn(expected, message)

    def test_two_versions_of_the_c_runtime_are_refused(self):
        ComponentSbomTest.write(self.stage / "bin/concrt140.dll", pe("14.29.30133"))
        with self.assertRaisesRegex(ValueError, "Two versions of msvc-runtime are installed"):
            self.collect()


class NoticeListTest(unittest.TestCase):
    def test_the_source_tree_has_what_the_component_list_names(self):
        notices = (ROOT / "THIRD_PARTY_NOTICES.md").read_text()
        manifest = json.loads((ROOT / "packaging/components.json").read_text())
        for component in manifest["pinned"] + manifest["libraries"]:
            with self.subTest(component["id"]):
                version = component.get("version", "")
                if len(version) == 40:
                    self.assertTrue(version in notices, f"THIRD_PARTY_NOTICES.md does not name {version}")
                for name in component.get("notices", []):
                    self.assertTrue((ROOT / "third_party/licenses" / name).is_file()
                                    or name in (component_sbom.QT_NOTICES, "Node.js-LICENSE"), name)

    def test_every_shipped_license_text_belongs_to_a_component(self):
        # A text nobody names is a component the SBOM forgot, such as an embedded font.
        manifest = json.loads((ROOT / "packaging/components.json").read_text())
        named = {name for component in manifest["pinned"] + manifest["libraries"] for name in component.get("notices", [])}
        own = {"FaifoCode-CM-MPL-2.0.txt"}
        self.assertEqual({path.name for path in (ROOT / "third_party/licenses").iterdir()} - named - own, set())


@unittest.skipUnless(shutil.which("cmake") and shutil.which("cpack"), "needs CMake")
class SbomCMakeTest(unittest.TestCase):
    """The real glue scripts in a tiny project: an install warns, a package stops."""

    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name).resolve()
        source = self.root / "source"
        source.mkdir()
        (source / "THIRD_PARTY_NOTICES.md").write_text("notices")
        # No native file is installed, so the only thing wrong is what the scripts find missing.
        (source / "CMakeLists.txt").write_text(f'''
cmake_minimum_required(VERSION 3.24)
project(sample VERSION 1.2.3 LANGUAGES NONE)
set(LICENSES share/licenses/faifocode CACHE STRING "")
install(FILES THIRD_PARTY_NOTICES.md DESTINATION ${{LICENSES}})
install(CODE [[
    set(SBOM_STAGE "${{CMAKE_INSTALL_PREFIX}}")
    set(SBOM_PYTHON "{sys.executable}")
    set(SBOM_PRODUCT desktop)
    set(SBOM_VERSION 1.2.3)
    set(SBOM_ORIGINS "qt@1={self.root}/missing")
    set(SBOM_QT_SBOM_DIR "{self.root}/missing")
    include("{ROOT}/packaging/CollectComponentSbom.cmake")
]])
set(CPACK_GENERATOR TGZ)
set(CPACK_FAIFOCODE_PYTHON "{sys.executable}")
set(CPACK_FAIFOCODE_PACKAGING_DIR "{ROOT}/packaging")
set(CPACK_PRE_BUILD_SCRIPTS "{ROOT}/packaging/CheckComponentSbom.cmake")
include(CPack)
''')
        self.source = source
        self.run_command("cmake", "-S", source, "-B", self.root / "build")

    def run_command(self, *command, code=0):
        result = subprocess.run([str(part) for part in command], cwd=self.root, text=True, capture_output=True)
        output = result.stdout + result.stderr
        self.assertEqual(result.returncode != 0, code != 0, output)
        return " ".join(output.split())

    def qt_tree(self, *files):
        """A staged tree with these Qt files, and the SBOMs of a Qt build."""
        stage, documents = self.root / "stage", self.root / "sbom"
        for name in files:
            (stage / name).parent.mkdir(parents=True, exist_ok=True)
            (stage / name).write_bytes(b"")
        documents.mkdir()
        for repository, shipped, library in (
                ("qtbase", "lib/libQt6Core.so.6.1.2", "PCRE2"), ("qtsvg", "lib/libQt6Svg.so.6.1.2", "XSVG"),
                ("qtimageformats", "plugins/imageformats/libqwebp.so", "WebP"),
                ("qtwebengine", "lib/libQt6WebEngineCore.so.6.1.2", "Engine")):
            (documents / f"{repository}-6.1.2.spdx").write_text(
                f"\nPackageName: {repository}\nSPDXID: SPDXRef-{repository}\n\nFileName: ./{shipped}\n"
                f"\nPackageName: Bundled{library}\nSPDXID: SPDXRef-{library}\nPackageVersion: 1.0\n"
                f"PackageLicenseConcluded: LicenseRef-{library}\n"
                f"PackageCopyrightText: <text>Copyright {library}</text>\n\nPackageName: end\nSPDXID: SPDXRef-end\n"
                f"\nLicenseID: LicenseRef-{library}\nExtractedText: <text>Terms of {library}</text>\n")
        (documents / "qtwebengine-chromium-webengine-6.1.2.spdx").write_text("".join(
            f"\n## Package Information\nPackageName: QtWebEngine-Chromium-WebEngine-city hash\n"
            f"SPDXID: SPDXRef-city-{number}\nPackageVersion: {version}\n"
            f"PackageLicenseConcluded: LicenseRef-city-{number}\n" for number, version in enumerate(("1.1", "N/A")))
            + "".join(f"\nLicenseID: LicenseRef-city-{number}\nExtractedText: <text>City terms {number}</text>\n"
                      for number in range(2)))
        return stage, documents

    def qt_notices(self, stage, documents, code=0):
        output = self.run_command("cmake", f"-DSTAGE={stage}", f"-DQT_SBOM_DIR={documents}",
                                  "-P", ROOT / "packaging/QtNotices.cmake", code=code)
        path = stage / "share/licenses/faifocode/Qt-Third-Party-Notices.txt"
        return path.read_text() if path.exists() else None, output

    def test_qt_notices_list_the_deployed_repositories(self):
        notices, _ = self.qt_notices(*self.qt_tree("lib/libQt6Core.so.6", "plugins/imageformats/libqwebp.so"))
        self.assertIn("BundledPCRE2 1.0\n  License: LicenseRef-PCRE2\n  Copyright PCRE2", notices)
        self.assertIn("BundledWebP 1.0", notices)
        self.assertIn("---- LicenseRef-WebP ----\nTerms of WebP\n", notices)
        self.assertNotIn("XSVG", notices)
        self.assertNotIn("Chromium", notices)

    def test_qt_notices_of_a_windows_tree(self):
        stage, documents = self.qt_tree("bin/Qt6Core.dll", "plugins/platforms/qwindows.dll")
        path = documents / "qtbase-6.1.2.spdx"
        text = path.read_text().replace("FileName: ./lib/libQt6Core.so.6.1.2",
                                        "FileName: ./bin/Qt6Core.dll\n\nFileName: ./plugins/platforms/qwindows.dll")
        path.write_bytes(text.replace("\n", "\r\n").encode())
        notices, _ = self.qt_notices(stage, documents)
        self.assertIn("BundledPCRE2 1.0\n  License: LicenseRef-PCRE2\n  Copyright PCRE2", notices)
        self.assertIn("Terms of PCRE2", notices)

    def test_qt_notices_list_chromium(self):
        stage, documents = self.qt_tree("lib/libQt6WebEngineCore.so.6")
        notices, _ = self.qt_notices(stage, documents)
        self.assertIn("\nChromium: city hash 1.1\n  License: LicenseRef-city-0\n", notices)
        self.assertIn("\nChromium: city hash\n  License: LicenseRef-city-1\n", notices)
        self.assertIn("City terms 1", notices)
        (documents / "qtwebengine-chromium-webengine-6.1.2.spdx").unlink()
        notices, output = self.qt_notices(stage, documents, code=1)
        self.assertIsNone(notices)
        self.assertIn("qtwebengine-chromium-webengine", output)

    def test_qt_notices_stop_when_one_repository_is_missing(self):
        stage, documents = self.qt_tree("lib/libQt6Core.so.6", "plugins/imageformats/libqwebp.so")
        self.assertIsNotNone(self.qt_notices(stage, documents)[0])
        (documents / "qtimageformats-6.1.2.spdx").unlink()
        # The notices of the first run must be gone too, or the package check would accept them.
        notices, output = self.qt_notices(stage, documents, code=1)
        self.assertIsNone(notices)
        self.assertIn("The notices would be incomplete", output)
        self.assertIn("libqwebp.so", output)

    def test_qt_notices_of_an_earlier_install_go_with_the_qt_documents(self):
        stage, documents = self.qt_tree("lib/libQt6Core.so.6")
        self.assertIsNotNone(self.qt_notices(stage, documents)[0])
        for directory in (documents.with_name("missing"), ""):
            with self.subTest(directory):
                self.assertIsNotNone(self.qt_notices(stage, documents)[0])
                notices, output = self.qt_notices(stage, directory, code=1)
                self.assertIsNone(notices)
                self.assertIn("The Qt SBOM directory was not found", output)

    def test_qt_notices_need_the_text_of_a_license(self):
        stage, documents = self.qt_tree("lib/libQt6Core.so.6")
        path = documents / "qtbase-6.1.2.spdx"
        good = path.read_text()
        entry = "LicenseID: LicenseRef-PCRE2\nExtractedText: <text>Terms of PCRE2</text>\n"
        self.assertIn(entry, good)
        following = "\nLicenseID: LicenseRef-Next\nExtractedText: <text>Terms of Next</text>\n"
        for case, broken in (
                ("no entry", entry.replace("LicenseRef-PCRE2", "LicenseRef-Other")),
                ("no text, last entry", "LicenseID: LicenseRef-PCRE2\n"),
                ("no text, another entry follows", "LicenseID: LicenseRef-PCRE2\n" + following),
                ("unfinished text", entry.replace("</text>", "") + following),
                ("empty text", entry.replace("Terms of PCRE2", "") + following),
                ("blank text", entry.replace("Terms of PCRE2", " \n\t\n") + following)):
            with self.subTest(case):
                path.write_text(good.replace(entry, broken))
                notices, output = self.qt_notices(stage, documents, code=1)
                self.assertIsNone(notices)
                self.assertIn("names the license LicenseRef-PCRE2 without its text", output)
        path.write_text(good.replace(entry, entry + following))
        notices, _ = self.qt_notices(stage, documents)
        self.assertIn("---- LicenseRef-PCRE2 ----\nTerms of PCRE2\n", notices)
        self.assertNotIn("Terms of Next", notices)

    def test_qt_notices_check_the_license_of_every_repository(self):
        # A LicenseRef belongs to its document: another repository may use the name for other terms.
        stage, documents = self.qt_tree("lib/libQt6Core.so.6", "lib/libQt6Svg.so.6")
        path = documents / "qtsvg-6.1.2.spdx"
        same_name = path.read_text().replace("LicenseRef-XSVG", "LicenseRef-PCRE2")
        path.write_text(same_name)
        notices, _ = self.qt_notices(stage, documents)
        self.assertIn("Terms of PCRE2", notices)
        self.assertIn("Terms of XSVG", notices)
        path.write_text(same_name.replace("Terms of XSVG", "Terms of PCRE2"))
        self.assertEqual(self.qt_notices(stage, documents)[0].count("Terms of PCRE2"), 1)
        path.write_text(same_name.replace("Terms of XSVG", ""))
        self.assertIn("without its text", self.qt_notices(stage, documents, code=1)[1])

    def test_install_without_sbom_only_warns(self):
        output = self.run_command("cmake", "--install", self.root / "build", "--prefix", self.root / "installed")
        self.assertIn("this tree cannot be released", output)

    def test_package_without_sbom_stops(self):
        # The gate has to find the package in both layouts: a prefix and a macOS bundle.
        for licenses in ("share/licenses/faifocode", "Sample.app/Contents/Resources/licenses"):
            with self.subTest(licenses):
                self.run_command("cmake", "-S", self.source, "-B", self.root / "build", f"-DLICENSES={licenses}")
                output = self.run_command("cpack", "--config", self.root / "build/CPackConfig.cmake",
                                          "-B", self.root / "packages", code=1)
                self.assertIn("The package has no SBOM.spdx.json", output)
                self.assertEqual(list((self.root / "packages").glob("*.tar.gz")), [])


if __name__ == "__main__":
    unittest.main()
