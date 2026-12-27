#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""tools/ci/scan_dependencies.py: what fails, what may pass, and what counts as not checked.

Runs without network against stand-ins for osv-scanner and the NVD. With REQUIRE_OSV_SCANNER=1 it
also checks that the real scanner still reports a version known to be vulnerable.
"""
import contextlib
import datetime
import importlib.util
import io
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest
from unittest import mock

REPO = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("scan_dependencies", REPO / "tools/ci/scan_dependencies.py")
scan = importlib.util.module_from_spec(spec)
spec.loader.exec_module(scan)

COMMIT = "a" * 40
OSV_CONTROL = {"source": "osv", "ecosystem": "GIT", "package": "https://example.org/ssl",
               "version": "ssl-{version}", "control": "ssl-1.0"}


def day(offset):
    return (datetime.datetime.now(datetime.timezone.utc).date() + datetime.timedelta(days=offset)).isoformat()


def cve(identifier, score, criteria="cpe:2.3:a:qt:qt:*:*:*:*:*:*:*:*", **limits):
    return {"cve": {"id": identifier,
                    "metrics": {"cvssMetricV31": [{"cvssData": {"baseScore": score}}]} if score else {},
                    "configurations": [{"nodes": [{"cpeMatch": [
                        {"vulnerable": True, "criteria": criteria, **limits}]}]}]}}


class DependencyScanTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.repo = Path(folder.name)
        self.vulnerable = {("zod", "4.6.5"): [("GHSA-control", "8.2")],
                           ("https://example.org/ssl", "ssl-1.0"): [("CVE-control", "9.0")]}
        self.skipped = set()
        self.scanner_exit = None
        self.nvd = [cve("CVE-old", 9.8, versionEndExcluding="6.5.9")]
        self.write("packaging/components.json", {"pinned": [
            {"id": "ssl", "name": "SSL", "version": "2.0", "advisories": OSV_CONTROL,
             "pins": [{"file": "core/cmake/Dependencies.cmake", "text": COMMIT}]},
            {"id": "qt", "name": "Qt", "advisories": {"source": "nvd", "cpe": "qt", "control": "6.5.0"},
             "pins": [{"file": "Dockerfile", "text": "qt 6.11.1", "version": "6.11.1"}]},
            {"id": "vterm", "name": "VTerm", "version": "0.3",
             "pins": [{"file": "Dockerfile", "text": "install"}],
             "advisories": {"source": "none", "reason": "Nobody follows it."}}],
            "libraries": [{"id": "png", "name": "PNG", "qtNames": ["LibPNG"], "advisories": OSV_CONTROL}],
            "untracked": [{"name": "Chromium in Qt", "in": "*webenginecore*", "reason": "Read its releases."},
                          {"name": "Inside the CLI", "in": "@a/cli-*", "reason": "It does not say."}]})
        self.write("Dockerfile", "install qt 6.11.1")
        for name in scan.FETCH_FILES:
            self.write(name, "")
        self.write("core/cmake/Dependencies.cmake", f"GIT_TAG {COMMIT}\n")
        self.write(scan.CLAUDE_PAIRS, {"pairs": [{"sdk": "0.3.2", "claude_code": "2.1.2",
                                                  "platforms": {"linux-x64": {}}}]})
        for name in scan.LOCK_FILES:
            self.write(name, {"packages": {"": {}, "node_modules/left": {"version": "1.0.0"}}})
        self.exceptions()

    def write(self, name, content):
        path = self.repo / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content if isinstance(content, str) else json.dumps(content))

    def exceptions(self, *entries):
        self.write("tools/ci/dependency-exceptions.json", {"exceptions": list(entries)})

    def exception(self, **changes):
        self.exceptions({"id": "CVE-new", "component": "SSL", "reason": "Waiting for 2.1.",
                         "expires": day(30), **changes})

    def fake_run(self, command, **_):
        if command[0] == "curl":
            data = self.nvd
            return subprocess.CompletedProcess(command, 22 if data is None else 0, "" if data is None else
                json.dumps({"totalResults": len(data), "vulnerabilities": data}), "")
        packages = []
        for argument in command[1:]:
            kind, _, path = argument.partition(":")
            if kind == "osv-scanner":
                packages += [package["package"] for result in json.loads(Path(path).read_text())["results"]
                             for package in result["packages"]]
            elif kind == "package-lock.json":
                packages += [{"name": name, "version": version} for name, version in scan.locked_packages(path)]
        report = []
        for package in packages:
            key = scan.osv_key(package)
            if key not in self.skipped:
                report.append({"package": package, "groups": [
                    {"ids": [name], "aliases": [], "max_severity": score} for name, score in self.vulnerable.get(key, [])]})
        code = self.scanner_exit if self.scanner_exit is not None else 1
        return subprocess.CompletedProcess(command, code, json.dumps({"results": [{"packages": report}]}), "")

    def run_scan(self, *arguments):
        output = io.StringIO()
        with mock.patch.object(scan.subprocess, "run", self.fake_run), \
                mock.patch.object(scan.time, "sleep"), \
                mock.patch.dict(os.environ, {"GITHUB_STEP_SUMMARY": ""}), \
                contextlib.redirect_stdout(output), contextlib.redirect_stderr(output):
            code = scan.main([*(arguments or ("source",)), "--repo", str(self.repo)])
        return code, output.getvalue()

    def check(self, code, *texts, arguments=()):
        actual, output = self.run_scan(*arguments)
        self.assertEqual(actual, code, output)
        for text in texts:
            self.assertIn(text, output)
        return output

    def affect(self, score, version="ssl-2.0"):
        self.vulnerable["https://example.org/ssl", version] = [("CVE-new", score)]

    # What fails.
    def test_clean_tree_passes_and_names_what_nobody_follows(self):
        self.check(0, "NOT TRACKED  VTerm 0.3: Nobody follows it.", "0 vulnerable, 0 not checked, 4 not tracked")

    def test_score_decides(self):
        for score, code in (("9.8", 1), ("7.0", 1), ("6.9", 0)):
            with self.subTest(score=score):
                self.affect(score)
                self.check(code)

    def test_missing_score_fails(self):
        self.affect("")
        self.check(1, "VULNERABLE   SSL 2.0: CVE-new, no score")

    def test_locked_npm_package_fails(self):
        self.vulnerable["left", "1.0.0"] = [("GHSA-left", "7.5")]
        self.check(1, "VULNERABLE   left 1.0.0: GHSA-left, score 7.5")

    def test_qt_version_range(self):
        for limits, code in (({"versionEndExcluding": "6.11.1"}, 0), ({"versionEndIncluding": "6.11.1"}, 1),
                             ({"versionStartIncluding": "6.9.0", "versionEndExcluding": "6.12.0"}, 1),
                             ({"versionStartExcluding": "6.11.1"}, 0), ({}, 1)):
            with self.subTest(limits=limits):
                self.nvd = [cve("CVE-old", 9.8, versionEndExcluding="6.5.9"), cve("CVE-qt", 7.5, **limits)]
                self.check(code)

    # Exceptions.
    def test_exception_lets_one_finding_pass(self):
        self.affect("9.8")
        self.exception()
        self.check(0, "EXCEPTION    SSL 2.0: CVE-new", "Waiting for 2.1.")
        self.vulnerable["https://example.org/ssl", "ssl-2.0"].append(("CVE-other", "8.0"))
        self.check(1, "VULNERABLE   SSL 2.0: CVE-other")

    def test_expired_exception_fails(self):
        self.affect("9.8")
        self.exception(expires=day(-1))
        self.check(1, "the exception expired on")

    def test_exception_of_another_component_does_not_count(self):
        self.affect("9.8")
        self.exception(component="Qt")
        self.check(1, "matches nothing")

    def test_incomplete_exceptions_are_refused(self):
        for changes in ({"reason": " "}, {"expires": day(91)}, {"expires": "soon"}, {"id": ""}, {"extra": "x"}):
            with self.subTest(changes=changes):
                self.exception(**changes)
                self.check(2, "The exception list is not valid")

    # No answer is not a clean answer.
    def test_scanner_error_is_not_a_pass(self):
        self.scanner_exit = 127
        self.check(2, "Not checked: osv-scanner failed")

    def test_package_the_scanner_skipped_is_not_a_pass(self):
        self.skipped.add(("left", "1.0.0"))
        self.check(2, "NOT CHECKED  left 1.0.0")

    def test_clean_control_is_not_a_pass(self):
        del self.vulnerable["https://example.org/ssl", "ssl-1.0"]
        self.check(2, "NOT CHECKED  SSL 2.0: OSV gave no usable answer")

    def test_clean_npm_control_is_not_a_pass(self):
        del self.vulnerable["zod", "4.6.5"]
        self.check(2, "NOT CHECKED  left 1.0.0")

    def test_unreachable_nvd_warns_unless_required(self):
        self.nvd = None
        self.check(0, "NOT CHECKED  Qt 6.11.1: NVD gave no usable answer (warning)", "1 not checked")
        self.check(2, "NOT CHECKED  Qt 6.11.1", arguments=("source", "--require-all"))

    def test_nvd_that_no_longer_lists_the_control_is_not_a_pass(self):
        self.nvd = [cve("CVE-old", 9.8, versionEndExcluding="5.0")]
        self.check(2, "NOT CHECKED  Qt", arguments=("source", "--require-all"))

    # The component list follows the build.
    def test_changed_pin_is_refused(self):
        self.write("Dockerfile", "install qt 6.13.0")
        self.check(2, "qt: Dockerfile no longer contains the pin")

    def test_component_without_a_pin_is_refused(self):
        manifest = scan.read_json(self.repo / "packaging/components.json")
        manifest["pinned"][0]["pins"] = []
        self.write("packaging/components.json", manifest)
        self.check(2, "ssl has no pin")

    def test_unlisted_download_is_refused(self):
        for command, digest in (("GIT_TAG ", "b" * 40), ("URL_HASH SHA256=", "c" * 64)):
            self.write("cmake/WebRtc.cmake", f"{command}{digest} # new\n")
            self.check(2, "cmake/WebRtc.cmake fetches " + digest)

    def test_unknown_advisories_source_is_refused(self):
        manifest = scan.read_json(REPO / "packaging/components.json")
        manifest["pinned"][0]["advisories"]["source"] = "ovs"
        with self.assertRaisesRegex(scan.ScanError, "has no known advisories source"):
            scan.check_pins(REPO, manifest)

    def test_every_file_that_downloads_is_read(self):
        found = {path.relative_to(REPO).as_posix() for folder in ("cmake", "core/cmake", "modules", "apps")
                 for pattern in ("*.cmake", "CMakeLists.txt") for path in (REPO / folder).rglob(pattern)
                 if "node_modules" not in path.parts and re.search(r"^\s*FetchContent_Declare\(", path.read_text(encoding="utf-8"), re.M)}
        self.assertEqual(found, set(scan.FETCH_FILES))

    def test_this_repository_lists_what_it_fetches(self):
        manifest = scan.read_json(REPO / "packaging/components.json")
        scan.check_pins(REPO, manifest)
        scan.read_exceptions(REPO / "tools/ci/dependency-exceptions.json", datetime.date.today())
        identifiers = [component["id"] for component in manifest["pinned"] + manifest["libraries"]]
        self.assertEqual(len(identifiers), len(set(identifiers)))

    def test_workflow_runs_when_a_scanned_file_changes(self):
        manifest = scan.read_json(REPO / "packaging/components.json")
        workflow = (REPO / ".github/workflows/dependency-scan.yml").read_text(encoding="utf-8")
        paths = workflow.partition("    paths:\n")[2].partition("  schedule:")[0]
        for name in {*scan.LOCK_FILES, *scan.FETCH_FILES, "packaging/components.json",
                     scan.CLAUDE_PAIRS, "tools/ci/dependency-exceptions.json", "tools/ci/scan_dependencies.py",
                     "tools/ci/install_osv_scanner.sh",
                     *(pin["file"] for component in manifest["pinned"] for pin in component["pins"])}:
            self.assertIn(f"      - {name}\n", paths)

    # Packages.
    def sbom(self, *packages):
        self.write("sbom.json", {"packages": list(packages)})
        return "sbom", str(self.repo / "sbom.json")

    def test_sbom_components_are_looked_up(self):
        self.affect("9.8", "ssl-2.5")
        arguments = self.sbom({"SPDXID": "SPDXRef-Component-ssl", "name": "SSL", "versionInfo": "2.5_1"})
        self.check(1, "VULNERABLE   SSL 2.5_1: CVE-new", arguments=arguments)

    def test_sbom_npm_and_ubuntu_packages_are_looked_up(self):
        purl = lambda value: [{"referenceType": "purl", "referenceLocator": value}]
        self.vulnerable["@a/b", "1.0.0"] = [("GHSA-ab", "8.0")]
        self.vulnerable["openssl", "3.0.13-0ubuntu3"] = [("USN-control", "9.8")]
        self.vulnerable["openssl", "3.0.13-0ubuntu3.1"] = [("USN-1", "9.8")]
        arguments = self.sbom(
            {"SPDXID": "SPDXRef-1", "name": "@a/b", "versionInfo": "1.0.0", "externalRefs": purl("pkg:npm/%40a/b@1.0.0")},
            {"SPDXID": "SPDXRef-Component-ssl", "name": "SSL", "versionInfo": "3.0.13-0ubuntu3.1",
             "externalRefs": purl("pkg:deb/ubuntu/openssl@3.0.13-0ubuntu3.1")})
        self.check(1, "VULNERABLE   @a/b 1.0.0", "VULNERABLE   SSL 3.0.13-0ubuntu3.1: USN-1", arguments=arguments)

    def test_sbom_component_without_an_entry_is_listed(self):
        arguments = self.sbom({"SPDXID": "SPDXRef-x", "name": "Mystery", "versionInfo": "1"},
                              {"SPDXID": "SPDXRef-Component-ssl", "name": "SSL", "versionInfo": "NOASSERTION"})
        self.check(0, "NOT TRACKED  Mystery 1", "NOT TRACKED  SSL NOASSERTION", arguments=arguments)

    def test_sbom_code_bundled_in_qt(self):
        self.affect("9.8", "ssl-1.6")
        arguments = self.sbom({"SPDXID": "SPDXRef-Qt-1", "name": "LibPNG", "versionInfo": "1.6"},
                              {"SPDXID": "SPDXRef-Qt-2", "name": "Yoga", "versionInfo": "2.0.1"},
                              {"SPDXID": "SPDXRef-Qt-3", "name": "MD5", "versionInfo": "NOASSERTION"})
        self.check(1, "VULNERABLE   PNG 1.6: CVE-new", "NOT TRACKED  Code bundled in Qt: Only Qt's own advisories "
                   "cover it. MD5, Yoga 2.0.1", arguments=arguments)

    def test_code_hidden_in_a_component_is_reported(self):
        texts = ("NOT TRACKED  Chromium in Qt: Read its releases.", "NOT TRACKED  Inside the CLI: It does not say.")
        self.check(0, *texts)
        output = self.check(0, arguments=self.sbom({"SPDXID": "SPDXRef-x", "name": "Other", "versionInfo": "1"}))
        self.assertNotIn("Chromium in Qt", output)
        self.assertNotIn("Inside the CLI", output)
        engine = [{"referenceType": "native-file", "referenceLocator": "lib/libQt6WebEngineCore.so.6#id"}]
        output = self.check(0, *texts, arguments=self.sbom(
            {"SPDXID": "SPDXRef-Component-vterm", "name": "VTerm", "versionInfo": "0.3", "externalRefs": engine},
            {"SPDXID": "SPDXRef-Qt-1", "name": "Chromium: zlib", "versionInfo": "1.3"},
            {"SPDXID": "SPDXRef-Npm-1", "name": "@a/cli-linux", "versionInfo": "1"}))
        self.assertNotIn("zlib", output)

    def test_this_repository_reports_chromium_and_the_claude_cli(self):
        manifest = scan.read_json(REPO / "packaging/components.json")
        names = {entry["name"] for entry in scan.source_items(REPO, manifest) if entry["advisories"]["source"] == "none"}
        self.assertLessEqual({"Chromium in Qt WebEngine", "Libraries inside the Claude CLI"}, names)

    def test_the_claude_pairs_users_are_told_to_install_are_looked_up(self):
        self.vulnerable["@anthropic-ai/claude-code", "2.1.2"] = [("GHSA-cli", "8.8")]
        self.check(1, "VULNERABLE   @anthropic-ai/claude-code 2.1.2: GHSA-cli")
        names = {(entry["name"], entry["version"]) for entry in scan.claude_items(self.repo)}
        self.assertEqual(names, {("@anthropic-ai/claude-agent-sdk", "0.3.2"),
                                 ("@anthropic-ai/claude-code", "2.1.2"),
                                 ("@anthropic-ai/claude-agent-sdk-linux-x64", "0.3.2"),
                                 ("@anthropic-ai/claude-agent-sdk-linux-x64-musl", "0.3.2")})

    def test_linux_packages_are_scanned_in_ci(self):
        workflow = (REPO / ".github/workflows/linux-pro-packages.yml").read_text(encoding="utf-8")
        job = " ".join(workflow.partition("\n  scan-sbom:\n")[2].split())
        command = job.partition("python3 tools/ci/scan_dependencies.py ")[2].split(" - ")[0].split()
        self.assertIn("--require-all", command)
        # Run that very command: a vulnerable library in either package must fail the job.
        os.chdir(self.repo)
        self.addCleanup(os.chdir, REPO)
        self.affect("9.8", "ssl-2.5")
        clean, vulnerable = ({"packages": [{"SPDXID": "SPDXRef-Component-ssl", "name": "SSL", "versionInfo": version}]}
                             for version in ("2.4", "2.5"))
        for deb, appimage, code in ((clean, clean, 0), (vulnerable, clean, 1), (clean, vulnerable, 1)):
            self.write("packages/SBOM-deb.spdx.json", deb)
            self.write("packages/SBOM-appimage.spdx.json", appimage)
            self.check(code, arguments=command)

    def test_empty_sbom_is_refused(self):
        self.check(2, "lists no packages", arguments=self.sbom())

    @unittest.skipUnless(shutil.which("osv-scanner") or os.environ.get("REQUIRE_OSV_SCANNER"),
                         "osv-scanner is not installed")
    def test_real_scanner_reports_a_vulnerable_version(self):
        lock = self.repo / "package-lock.json"
        lock.write_text(json.dumps({"name": "x", "lockfileVersion": 3, "packages": {
            "": {"name": "x"}, "node_modules/cross-spawn": {"version": "7.0.6"}}}))
        query = {"name": "https://github.com/openssl/openssl", "version": "openssl-3.0.0", "ecosystem": "GIT"}
        found = scan.run_osv([lock], [query])
        self.assertGreaterEqual(max(score for _, score in found["cross-spawn", "7.0.6"] if score), scan.THRESHOLD)
        self.assertTrue(found["https://github.com/openssl/openssl", "openssl-3.0.0"])


if __name__ == "__main__":
    unittest.main()
