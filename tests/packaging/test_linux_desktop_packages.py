# SPDX-License-Identifier: MPL-2.0
"""Offline negative checks for the packaging trust boundary."""
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("linux_packages", ROOT / "packaging/linux/build-packages.py")
packages = importlib.util.module_from_spec(spec)
spec.loader.exec_module(packages)


class LinuxDesktopPackagesTest(unittest.TestCase):
    def test_launcher_preserves_original_environment_for_real_children(self):
        names = ('LD_LIBRARY_PATH', 'QT_PLUGIN_PATH', 'QML_IMPORT_PATH', 'QML2_IMPORT_PATH',
                 'QTWEBENGINEPROCESS_PATH', 'QTWEBENGINE_RESOURCES_PATH', 'QTWEBENGINE_LOCALES_PATH')
        with tempfile.TemporaryDirectory() as directory:
            prefix = Path(directory)
            (prefix / 'bin').mkdir()
            launcher = prefix / 'faifocode-pro'
            shutil.copyfile(ROOT / 'packaging/linux/run-desktop.sh', launcher)
            launcher.chmod(0o755)
            # Every launcher route spawns another real process. No mocked environment API.
            program = '#!' + sys.executable + '\nimport subprocess, sys\nsubprocess.run([sys.executable, "-c", "import json, os; print(json.dumps(dict(os.environ)))"], check=True)\n'
            for name in ('faifocode-pro', 'faifoengine'):
                binary = prefix / 'bin' / name
                binary.write_text(program)
                binary.chmod(0o755)
            for value in (None, '', 'original user value with spaces'):
                environment = dict(os.environ)
                for name in names:
                    environment.pop(name, None)
                    if value is not None:
                        environment[name] = value
                for args in ([], ['--daemon'], ['--build-info']):
                    with self.subTest(value=value, args=args):
                        result = subprocess.run([str(launcher), *args], env=environment,
                                                text=True, capture_output=True, check=True)
                        actual = json.loads(result.stdout)
                        self.assertEqual({key: actual[key] for key in names if key in actual},
                                         {key: environment[key] for key in names if key in environment})

    def test_cached_runtime_is_verified_before_use(self):
        with tempfile.TemporaryDirectory() as directory:
            cache = Path(directory)
            runtime = cache / "runtime-x86_64"
            runtime.write_bytes(b"\x7fELFfixture")
            pin = {"assets": {"x86_64": {"sha256": packages.digest(runtime)}}}
            self.assertEqual(packages.verified_runtime(cache, "x86_64", pin), runtime)
            runtime.write_bytes(b"tampered")
            with self.assertRaisesRegex(ValueError, "SHA-256"):
                packages.verified_runtime(cache, "x86_64", pin)

    def test_unverified_download_is_not_cached(self):
        with tempfile.TemporaryDirectory() as directory:
            from io import BytesIO
            pin = {"assets": {"aarch64": {"url": "https://example.invalid/runtime",
                                            "sha256": "0" * 64}}}
            with patch.object(packages.urllib.request, "urlopen", return_value=BytesIO(b"\x7fELFwrong")):
                with self.assertRaisesRegex(ValueError, "SHA-256"):
                    packages.verified_runtime(Path(directory), "aarch64", pin)
            self.assertFalse((Path(directory) / "runtime-aarch64").exists())

    def test_cache_symlink_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            cache = Path(directory)
            (cache / "target").write_bytes(b"fixture")
            (cache / "runtime-x86_64").symlink_to("target")
            with self.assertRaisesRegex(ValueError, "symlink"):
                packages.verified_runtime(cache, "x86_64", {"assets": {"x86_64": {}}})

    def test_production_configuration_is_required(self):
        with tempfile.TemporaryDirectory() as directory:
            build = Path(directory)
            (build / "CMakeCache.txt").write_text("FAIFOCODE_EDITION:STRING=pro\nCMAKE_BUILD_TYPE:STRING=Release\nFAIFOCODE_PRODUCTION_RELEASE:BOOL=OFF\nFAIFOCODE_LINUX_DESKTOP_PACKAGE:BOOL=ON\n")
            with self.assertRaisesRegex(ValueError, "PRODUCTION_RELEASE"):
                packages.read_cache(build)

    def test_wrong_installed_identity_is_rejected(self):
        class Result:
            stdout = json.dumps({"control_url": "https://example.invalid", "control_url_overridable": True})
        with patch.object(packages, "run", return_value=Result()):
            with self.assertRaisesRegex(ValueError, "production control"):
                packages.build_info(Path("/unused"), "https://api.ketplus.app")

    def test_incomplete_runtime_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            with self.assertRaisesRegex(ValueError, "Incomplete installed runtime"):
                packages.validate_prefix(Path(directory))

    def test_a_runtime_holding_claude_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            prefix = Path(directory)
            packages.check_no_claude(prefix)
            (prefix / "lib/faifocode/claude-sidecar/node_modules").mkdir(parents=True)
            with self.assertRaisesRegex(ValueError, "does not ship"):
                packages.check_no_claude(prefix)

    def test_a_missing_desktop_session_plugin_is_named(self):
        self.assertIn("platforms/libqwayland.so", packages.SESSION_PLUGINS)
        for absent in packages.SESSION_PLUGINS:
            with self.subTest(absent=absent), tempfile.TemporaryDirectory() as directory:
                prefix = Path(directory)
                for name in packages.SESSION_PLUGINS:
                    if name != absent:
                        plugin = prefix / "plugins" / name
                        plugin.parent.mkdir(parents=True, exist_ok=True)
                        plugin.touch()
                with self.assertRaisesRegex(ValueError, "Incomplete installed runtime") as raised:
                    packages.validate_prefix(prefix)
                reported = [name for name in packages.SESSION_PLUGINS
                            if "plugins/" + name in str(raised.exception)]
                self.assertEqual(reported, [absent])

    def test_the_recipe_names_every_platform_plugin(self):
        recipe = (ROOT / "packaging/linux/DesktopRuntime.cmake").read_text()
        names = next(line for line in recipe.splitlines() if "INCLUDE_PLUGINS " in line).split()
        for plugin in ("qoffscreen", "qwayland", "qxcb"):
            self.assertIn(plugin, names)

    def openssl_fixture(self, root, origin):
        for name in ("ssl", "crypto"):
            (root / f"lib{name}.so.3").write_bytes(name.encode())
            (root / f"lib{name}.so").symlink_to(f"lib{name}.so.3")

        def run(*args, **_):
            text = origin if "--show" in args else f"libssl3t64:amd64: {args[-1]}\n"
            return subprocess.CompletedProcess(args, 0, stdout=text)
        cache = {"OPENSSL_SSL_LIBRARY": str(root / "libssl.so"),
                 "OPENSSL_CRYPTO_LIBRARY": str(root / "libcrypto.so")}
        return cache, patch.object(packages, "run", side_effect=run)

    def test_the_appimage_takes_the_openssl_the_build_linked(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            cache, run = self.openssl_fixture(root, "openssl 3.0.13-0ubuntu3.5\n")
            prefix = root / "usr"
            (prefix / "lib").mkdir(parents=True)
            with run as calls:
                libraries, origin = packages.openssl_libraries(cache)
                packages.bundle_openssl(prefix, libraries)
                self.assertEqual(calls.call_args.args,
                                 ("patchelf", "--set-rpath", "$ORIGIN", prefix / "lib/libssl.so.3"))
                with self.assertRaisesRegex(ValueError, "already contains libssl.so.3"):
                    packages.bundle_openssl(prefix, libraries)
            self.assertEqual(origin["version"], "3.0.13-0ubuntu3.5")
            self.assertEqual((prefix / "lib/libssl.so.3").read_bytes(), b"ssl")
            self.assertEqual((prefix / "lib/libcrypto.so.3").read_bytes(), b"crypto")

    def test_another_or_missing_openssl_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            cache, run = self.openssl_fixture(Path(directory), "openssl 4.0.3-1ubuntu1\n")
            with run:
                with self.assertRaisesRegex(ValueError, "must be version 3"):
                    packages.openssl_libraries(cache)
                (Path(directory) / "libcrypto.so.3").unlink()
                with self.assertRaisesRegex(ValueError, "libcrypto.so.3 was not found"):
                    packages.openssl_libraries(cache)
                with self.assertRaisesRegex(ValueError, "libssl.so.3 was not found"):
                    packages.openssl_libraries({})

    def test_dirty_build_identity_is_rejected(self):
        class Result:
            stdout = json.dumps({"control_url": "https://api.ketplus.app",
                                 "control_url_overridable": False,
                                 "build_revision": "0123456789ab-dirty"})
        with patch.object(packages, "run", return_value=Result()):
            with self.assertRaisesRegex(ValueError, "clean public source"):
                packages.build_info(Path("/unused"), "https://api.ketplus.app")

    def test_architecture_must_be_explicitly_supported(self):
        self.assertEqual(packages.architecture("aarch64"), ("aarch64", "arm64"))
        self.assertEqual(packages.architecture("x86_64"), ("x86_64", "amd64"))
        with self.assertRaises(ValueError):
            packages.architecture("riscv64")


if __name__ == "__main__":
    unittest.main()
