#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""The SBOM a package carries: which third-party components are really in it.

  component_sbom.py collect --stage DIR --product desktop --version 1.2.3 --origin qt@6.11.3=/opt/qt
  component_sbom.py check --stage DIR

`collect` runs after everything is installed. It finds out where each program and library came
from by comparing identities with the files of the build machine: the UUID (macOS) or build ID
(Linux) the linker wrote, which survive signing and run path changes, or the SHA-256 (Windows).
It writes SBOM.spdx.json beside the license texts and copies license texts that come with the
libraries. A file of unknown origin is recorded as unknown.

`check` is the gate of every release path. It needs only the package, and fails when the SBOM is
missing, misses a native file, an npm package or a component, names an unknown component, or when a
license text it names is not installed or empty. artifact_inventory.py makes the file-by-file evidence
for the release review.
"""
import argparse
import datetime
import fnmatch
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import shutil
import struct
import sys
from urllib.parse import quote, unquote
import uuid

from artifact_inventory import digest, inventory

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "packaging/linux"))
from notice_supplements import install_supplements  # noqa: E402

SBOM = "SBOM.spdx.json"
QT_NOTICES = "Qt-Third-Party-Notices.txt"
BUILT_IN = {"static": "Linked statically.", "embedded": "Embedded in the programs as data."}
PRODUCTS = {"desktop": "FaifoCode", "daemon": "FaifoEngine", "runner": "faifocode-runner"}
OWN = {"FaifoCode", "faifocode-pro", "faifoengine", "faifoctl", "faifocode_job_executor",
       "faifocode-runner", "FaifoComputer", "faifocomputer-mcp"}
LICENSE_FILE = re.compile(r"(LICENSE|LICENCE|COPYING|NOTICE)", re.I)
MACH_O, FAT = (b"\xcf\xfa\xed\xfe", b"\xce\xfa\xed\xfe"), (b"\xca\xfe\xba\xbe", b"\xca\xfe\xba\xbf")


# --- Identity of a native file ----------------------------------------------------------------

def identity(path):
    """What stays the same between the build machine's file and the installed copy."""
    with open(path, "rb") as stream:
        magic = stream.read(4)
        found = None
        if magic in MACH_O:
            found = mach_o_uuid(stream, 0)
        elif magic in FAT:
            count = struct.unpack(">I", stream.read(4))[0]
            wide = magic == FAT[1]
            entries = [struct.unpack(">iiQQII" if wide else ">iiIII", stream.read(32 if wide else 20))
                       for _ in range(count)]
            slices = [mach_o_uuid(stream, entry[2]) for entry in entries]
            found = "+".join(sorted(slices)) if all(slices) else None
        elif magic == b"\x7fELF":
            found = elf_build_id(stream)
    return found or "sha256:" + digest(Path(path))


def mach_o_uuid(stream, base):
    stream.seek(base)
    head = stream.read(32)
    if head[:4] not in MACH_O:
        return None
    count, size = struct.unpack_from("<II", head, 16)
    stream.seek(base + (32 if head[:4] == MACH_O[0] else 28))
    commands, offset = stream.read(size), 0
    for _ in range(count):
        command, length = struct.unpack_from("<II", commands, offset)
        if command == 0x1B:  # LC_UUID
            return "uuid:" + commands[offset + 8:offset + 24].hex()
        offset += length
    return None


def elf_build_id(stream):
    stream.seek(0)
    head = stream.read(64)
    if head[4:6] != b"\x02\x01":  # Only 64-bit little-endian systems are packaged.
        return None
    offset, (size, count) = struct.unpack_from("<Q", head, 32)[0], struct.unpack_from("<HH", head, 54)
    for index in range(count):
        stream.seek(offset + index * size)
        kind, _, start, _, _, length = struct.unpack("<IIQQQQ", stream.read(40))
        if kind != 4:  # PT_NOTE
            continue
        stream.seek(start)
        notes, at = stream.read(length), 0
        while at + 12 <= len(notes):
            name_size, data_size, note = struct.unpack_from("<III", notes, at)
            name = at + 12
            data = name + (name_size + 3 & ~3)
            if note == 3 and notes[name:name + 4] == b"GNU\0":
                return "build-id:" + notes[data:data + data_size].hex()
            at = data + (data_size + 3 & ~3)
    return None


def windows_version(path):
    """The version resource of a DLL, such as 3.5.4."""
    data = Path(path).read_bytes()
    at = data.find(b"\xbd\x04\xef\xfe") if data[:2] == b"MZ" else -1
    if at < 0:
        return None
    high, low = struct.unpack_from("<II", data, at + 8)
    parts = [high >> 16, high & 0xFFFF, low >> 16, low & 0xFFFF]
    return ".".join(map(str, parts if parts[3] else parts[:3]))


# --- Where libraries came from ------------------------------------------------------------------

class Origins:
    """Files of the build machine by name, each with the component and version it belongs to."""

    def __init__(self, arguments, manifest, wanted):
        self.files, self.manifest, self.wanted = {}, manifest, wanted
        for argument in arguments:
            name, separator, path = argument.partition("=")
            component, _, version = name.partition("@")
            if not separator or not Path(path).exists():
                raise ValueError(f"--origin needs COMPONENT[@VERSION]=PATH of something that exists: {argument}")
            if component == "homebrew":
                self.add_homebrew(Path(path))
            elif Path(path).is_dir():
                self.add_tree(Path(path), component, version, None)
            else:
                self.add(Path(path), component, version, None)

    def add_homebrew(self, prefix):
        formulae = {formula: library["id"] for library in self.manifest["libraries"]
                    for formula in library.get("formulae", [])}
        for keg in sorted((prefix / "opt").iterdir()):
            component = formulae.get(keg.name) or ("qt" if re.fullmatch(r"qt[a-z0-9]*", keg.name) else None)
            if component:
                real = keg.resolve()
                self.add_tree(real, component, real.name, real)

    def add_tree(self, root, component, version, keg):
        for directory, _, names in os.walk(root):
            for name in self.wanted.intersection(names):
                path = Path(directory) / name
                if path.is_file():
                    self.add(path, component, version, keg)

    def add(self, path, component, version, keg):
        self.files.setdefault(path.name, []).append((path, component, version, keg))

    def find(self, path):
        candidates = self.files.get(path.name, [])
        wanted = identity(path) if candidates else None
        for source, component, version, keg in candidates:
            # A universal source thinned at install keeps one of its slices' UUIDs.
            if not set(wanted.split("+")) <= set(identity(source).split("+")):
                continue
            named = by_name(self.manifest, path.name)
            if named and named != component:
                # Qt's SDK brings a few libraries of others, with their own version.
                component, version = named, ""
            if not version:
                suffix = re.search(r"\.so\.([0-9.]+)$", source.resolve().name)
                version = suffix.group(1) if suffix else windows_version(source)
            return component, version, keg
        return None


def by_name(manifest, name):
    for library in manifest["libraries"]:
        if any(fnmatch.fnmatch(name.lower(), pattern) for pattern in library.get("files", [])):
            return library["id"]
    return None


# --- Package layout ----------------------------------------------------------------------------

def layout(stage):
    """(platform, folder of the license texts)"""
    if (stage / "Contents").is_dir():
        return "macos", stage / "Contents/Resources/licenses"
    platform = "windows" if any((stage / "bin").glob("*.exe")) else "linux"
    return platform, stage / "share/licenses/faifocode"


def native_files(stage):
    listing = inventory(stage, "NOASSERTION", "stage", 0)
    natives = {entry["path"]: entry["component"] for entry in listing["files"] if "native" in entry["kinds"]}
    npm = {key: value for key, value in listing["components"].items() if key.startswith("npm:")}
    return natives, npm


def installed_notices(component, licenses, stage):
    """Installed license texts of a component: the listed ones and those copied from the library."""
    names = [licenses / name for name in component.get("notices", [])]
    names += sorted((licenses / component["id"]).glob("*"))
    if component["id"] == "node":
        names = sorted(path for path in stage.rglob("Node.js-LICENSE"))[:1] or names
    return [path.relative_to(stage).as_posix() for path in names]


def expected_static(manifest, platform, product):
    return [component for component in manifest["pinned"] if component["linkage"] in BUILT_IN
            and platform in component.get("platforms", [platform])
            and product in component.get("products", [product])]


def upstream(version):
    """A version without the revision Homebrew appends."""
    return re.sub(r"_\d+$", "", version)


# --- Collect -------------------------------------------------------------------------------------

def collect(stage, product, version, origins=(), extra=(), manifest=None, epoch=0):
    """Write the SBOM of an installed tree and return the names of files of unknown origin."""
    stage = Path(stage).resolve(strict=True)
    manifest = manifest or json.loads((REPO / "packaging/components.json").read_text(encoding="utf-8"))
    platform, licenses = layout(stage)
    known = {component["id"]: component for component in manifest["pinned"] + manifest["libraries"]}
    supplements = json.loads((REPO / "packaging/linux/npm-notice-supplements.json").read_text(encoding="utf-8"))
    if platform == "macos":
        for item in supplements["supplements"]:
            item["packageRoot"] = item["packageRoot"].replace("lib/faifocode/", "Contents/Resources/", 1)
    install_supplements(stage, REPO, supplements)
    natives, npm = native_files(stage)
    sources = Origins(origins, manifest, {Path(name).name for name in natives})
    found, own, unknown = {}, [], []

    def use(component, component_version, name=None, keg=None):
        entry = found.setdefault(component, {"versions": set(), "files": [], "kegs": set(), "sources": []})
        entry["versions"].add(component_version or "NOASSERTION")
        entry["sources"].append((name or "(built into the programs)", component_version or "NOASSERTION"))
        entry["files"] += [name] if name else []
        entry["kegs"] |= {keg} if keg else set()

    for name, owner in sorted(natives.items()):
        path = stage / name
        if owner.startswith("npm:"):
            continue
        if name.endswith(("faifocode-browser/bin/node", "faifocode-browser/bin/node.exe")):
            use("node", json.loads((path.parent.parent / "runtime.json").read_text())["nodeVersion"][1:], name)
        elif "/Sparkle.framework/" in name:
            plist = stage / "Contents/Frameworks/Sparkle.framework/Resources/Info.plist"
            use("sparkle", plistlib.loads(plist.read_bytes())["CFBundleShortVersionString"], name)
        elif path.stem in OWN and path.suffix in ("", ".exe"):
            own.append(name)
        else:
            match = sources.find(path)
            if match:
                use(match[0], match[1], name, match[2])
            elif by_name(manifest, path.name) in {library["id"] for library in manifest["libraries"]
                                                 if library.get("trustName")}:
                use(by_name(manifest, path.name), windows_version(path), name)
            else:
                unknown.append(name)
    for component in expected_static(manifest, platform, product):
        use(component["id"], component["version"])
    for component in extra:
        use(component, known[component]["version"])

    for component, entry in found.items():
        for keg in entry["kegs"]:
            texts = [path for path in sorted(keg.iterdir()) if path.is_file() and LICENSE_FILE.match(path.name)]
            if component != "qt" and texts:
                (licenses / component).mkdir(parents=True, exist_ok=True)
                for text in texts:
                    shutil.copyfile(text, licenses / component / text.name)

    mixed = []
    for component, entry in sorted(found.items()):
        versions = {upstream(value) for value in entry["versions"]}
        if len(versions) != 1:
            mixed.append(f"Two versions of {component} are installed: {', '.join(sorted(versions))}" + "".join(
                f"\n  {name} {upstream(value)}" for name, value in sorted(entry["sources"])))
    if mixed:
        raise ValueError("\n".join(mixed))

    packages = [spdx_package("SPDXRef-Product", PRODUCTS[product], version, "MPL-2.0",
                             "https://github.com/ketvietlab/faifocode", stage, own,
                             [(licenses / "LICENSE").relative_to(stage).as_posix()])]
    contains = []
    for component, entry in sorted(found.items()):
        details = known[component]
        component_version = upstream(next(iter(entry["versions"])))
        url, purl = details["url"], None
        if component == "openssl" and "ubuntu" in component_version:
            # A distribution fixes vulnerabilities without changing the upstream version.
            url = "https://launchpad.net/ubuntu/+source/openssl/" + component_version
            purl = "pkg:deb/ubuntu/openssl@" + component_version
        packages.append(spdx_package(
            "SPDXRef-Component-" + component, details["name"], component_version, details["license"],
            url, stage, entry["files"], installed_notices(details, licenses, stage),
            linkage=BUILT_IN[details["linkage"]] if details.get("linkage") in BUILT_IN else
            "From Homebrew: " + ", ".join(sorted(f"{keg.parent.name} {keg.name}" for keg in entry["kegs"])) + "."
            if entry["kegs"] else "", purl=purl))
    if "qt" in found:
        for name, value, license_text in qt_bundled(licenses / QT_NOTICES):
            identifier = "SPDXRef-Qt-" + hashlib.sha256(f"{name} {value}".encode()).hexdigest()[:16]
            packages.append(spdx_package(identifier, name, value, license_text, "NOASSERTION", stage, [],
                                         [(licenses / QT_NOTICES).relative_to(stage).as_posix()],
                                         linkage="Bundled in Qt, from the SBOM of the Qt build."))
            contains.append(("SPDXRef-Component-qt", identifier))
    for key, value in sorted(npm.items()):
        purl = f"pkg:npm/{quote(value['name'], safe='/')}@{value['version']}"
        packages.append(spdx_package(
            "SPDXRef-Npm-" + hashlib.sha256(key.encode()).hexdigest()[:16], value["name"], value["version"],
            value["declaredLicense"], value["source"], stage,
            [name for name in value["files"] if name in natives], value["notices"], purl=purl,
            folder=key.removeprefix("npm:")))
    for name in unknown:
        packages.append(spdx_package("SPDXRef-Unknown-" + hashlib.sha256(name.encode()).hexdigest()[:16],
                                     Path(name).name, "NOASSERTION", "NOASSERTION", "NOASSERTION", stage, [name], []))
    contains += [("SPDXRef-Product", package["SPDXID"]) for package in packages[1:]
                 if not package["SPDXID"].startswith("SPDXRef-Qt-")]
    seed = json.dumps(packages, sort_keys=True)
    document = {
        "spdxVersion": "SPDX-2.3", "dataLicense": "CC0-1.0", "SPDXID": "SPDXRef-DOCUMENT",
        "name": f"{PRODUCTS[product]}-{version}-{platform}",
        "documentNamespace": "urn:uuid:" + str(uuid.uuid5(uuid.NAMESPACE_URL, seed)),
        "creationInfo": {"created": datetime.datetime.fromtimestamp(epoch, datetime.timezone.utc)
                         .strftime("%Y-%m-%dT%H:%M:%SZ"), "creators": ["Tool: FaifoCode component SBOM"]},
        "comment": f"product={product}", "packages": packages,
        "relationships": [relationship("SPDXRef-DOCUMENT", "DESCRIBES", "SPDXRef-Product")]
        + [relationship(owner, "CONTAINS", part) for owner, part in contains]}
    licenses.mkdir(parents=True, exist_ok=True)
    (licenses / SBOM).write_text(json.dumps(document, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    return unknown


def relationship(owner, kind, part):
    return {"spdxElementId": owner, "relationshipType": kind, "relatedSpdxElement": part}


def spdx_package(identifier, name, version, license_text, url, stage, files, notices, linkage="", purl=None,
                 folder=None):
    # Only an expression made of standard identifiers can stand in the license field.
    standard = license_text and not re.search(r"LicenseRef|SEE LICENSE|[^\w.+() -]", license_text)
    comment = " ".join(part for part in (linkage, "" if standard else f"Declared license: {license_text}.") if part)
    references = [{"referenceCategory": "PACKAGE-MANAGER", "referenceType": "purl", "referenceLocator": purl}] if purl else []
    references += [{"referenceCategory": "OTHER", "referenceType": "npm-folder",
                    "referenceLocator": quote(folder)}] if folder else []
    references += [{"referenceCategory": "OTHER", "referenceType": "native-file",
                    "referenceLocator": f"{quote(file)}#{identity(stage / file)}"} for file in sorted(files)]
    references += [{"referenceCategory": "OTHER", "referenceType": "license-text",
                    "referenceLocator": quote(file)} for file in notices]
    return {"SPDXID": identifier, "name": name, "versionInfo": version, "downloadLocation": url or "NOASSERTION",
            "filesAnalyzed": False, "licenseConcluded": "NOASSERTION",
            "licenseDeclared": license_text if standard else "NOASSERTION", "copyrightText": "NOASSERTION",
            **({"comment": comment} if comment else {}), **({"externalRefs": references} if references else {})}


def qt_bundled(path):
    """(name, version, license) of every entry of Qt-Third-Party-Notices.txt."""
    if not path.is_file():
        return []
    listing = path.read_text(encoding="utf-8").partition("\n== License texts defined by")[0]
    entries = {}
    for title, license_text in re.findall(r"^(\S.*)\n  License: (.+)$", listing, re.M):
        name, _, version = title.rpartition(" ")
        if not name or not re.match(r"v?\d|[0-9a-f]{40}$", version):
            name, version = title, "NOASSERTION"
        entries[name.removesuffix(" commit"), version] = license_text
    return [(name, version, license_text) for (name, version), license_text in sorted(entries.items())]


# --- Check ---------------------------------------------------------------------------------------

def check(stage, manifest=None):
    """(what makes the package unfit for release, what a person still has to know)"""
    stage = Path(stage).resolve(strict=True)
    manifest = manifest or json.loads((REPO / "packaging/components.json").read_text(encoding="utf-8"))
    platform, licenses = layout(stage)
    path = licenses / SBOM
    if not path.is_file():
        return [f"The package has no {SBOM}"], []
    problems, notes = [], []
    try:
        document = json.loads(path.read_text(encoding="utf-8"))
        packages = {package["SPDXID"]: package for package in document["packages"]}
        product = re.search(r"product=(\w+)", document["comment"]).group(1)
    except (ValueError, KeyError, TypeError, AttributeError):
        return [f"{SBOM} is not one written by component_sbom.py"], []
    known = {component["id"]: component for component in manifest["pinned"] + manifest["libraries"]}
    listed, listed_npm = set(), set()
    for identifier, package in packages.items():
        label = f"{package['name']} {package['versionInfo']}"
        references = {}
        for reference in package.get("externalRefs", []):
            references.setdefault(reference["referenceType"], []).append(reference["referenceLocator"])
        listed.update(references.get("native-file", []))
        listed_npm.update((unquote(folder), package["name"], package["versionInfo"])
                          for folder in references.get("npm-folder", []))
        texts = [unquote(text) for text in references.get("license-text", [])]
        missing = [text for text in texts if not (stage / text).is_file()]
        empty = [text for text in texts if text not in missing and not (stage / text).read_bytes().strip()]
        if identifier.startswith("SPDXRef-Unknown-"):
            file = unquote(references["native-file"][0].partition("#")[0])
            problems.append(f"Nobody knows which component {file} belongs to")
            continue
        if missing:
            problems.append(f"{label}: the license text {', '.join(missing)} is not installed")
        if empty:
            problems.append(f"{label}: the license text {', '.join(empty)} is empty")
        if identifier.startswith("SPDXRef-Component-"):
            component = known.get(identifier[len("SPDXRef-Component-"):])
            if component is None:
                problems.append(f"{label} is not in packaging/components.json")
                continue
            if package["versionInfo"] == "NOASSERTION":
                problems.append(f"{label}: the version is unknown")
            if not texts and not component.get("noticeGap"):
                problems.append(f"{label} has no license text")
            if component.get("noticeGap"):
                notes.append(f"{label}: {component['noticeGap']}")
        elif identifier.startswith("SPDXRef-Npm-") and not texts:
            notes.append(f"{label}: the npm package has no license file")
    natives, npm = native_files(stage)
    installed_npm = {(key.removeprefix("npm:"), value["name"], value["version"]) for key, value in npm.items()}
    for folder, name, version in sorted(installed_npm - listed_npm):
        problems.append(f"{folder} holds the npm package {name} {version}, which is not in the SBOM")
    for folder, name, version in sorted(listed_npm - installed_npm):
        problems.append(f"The SBOM lists the npm package {name} {version} in {folder}, which is not installed")
    for name in sorted(natives):
        if f"{quote(name)}#{identity(stage / name)}" not in listed:
            problems.append(f"{name} is not the file the SBOM describes, or is not in it")
    for component in expected_static(manifest, platform, product):
        if "SPDXRef-Component-" + component["id"] not in packages:
            problems.append(f"{component['name']} is built into the programs but not in the SBOM")
    if "SPDXRef-Component-qt" in packages and not qt_bundled(licenses / QT_NOTICES):
        problems.append(f"{QT_NOTICES} lists nothing")
    return problems, notes


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    writer = commands.add_parser("collect")
    writer.add_argument("--stage", type=Path, required=True, help="install prefix, or the .app")
    writer.add_argument("--product", choices=PRODUCTS, required=True)
    writer.add_argument("--version", required=True)
    writer.add_argument("--origin", action="append", default=[], metavar="COMPONENT[@VERSION]=PATH",
                        help="folder or file of the build machine; homebrew=PREFIX reads its kegs")
    gate = commands.add_parser("check")
    gate.add_argument("--stage", type=Path, required=True)
    args = parser.parse_args()
    if args.command == "collect":
        epoch = int(os.environ.get("SOURCE_DATE_EPOCH") or datetime.datetime.now().timestamp())
        unknown = collect(args.stage, args.product, args.version, args.origin, epoch=epoch)
        for name in unknown:
            print(f"unknown component: {name}")
        print(f"{SBOM} written; {len(unknown)} files of unknown origin")
        return 0
    problems, notes = check(args.stage)
    print("\n".join([f"NOTE  {note}" for note in notes] + [f"ERROR {problem}" for problem in problems]
                    + [f"component SBOM: {len(problems)} errors"]))
    return 1 if problems else 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (ValueError, OSError, struct.error) as error:
        sys.exit(f"component SBOM: {error}")
