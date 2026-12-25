#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Fail when a dependency has a known vulnerability scored 7.0 or higher.

    python3 tools/ci/scan_dependencies.py source              # lock files and versions pinned here
    python3 tools/ci/scan_dependencies.py sbom SBOM.spdx.json # what a built package contains

npm packages and C/C++ libraries are looked up in OSV with osv-scanner, Qt and miniz in the NVD.
packaging/components.json says where each component is looked up. Every lookup also asks about an
old version that is known to be vulnerable: when that one comes back clean, the answer is worth
nothing and the component counts as not checked. Components no database follows are listed as such,
and so is code hidden inside another component ("untracked" there). Embedded data such as color
themes ("data") has no code to look up.

Exits 0 when nothing is found, 1 for findings and 2 when something could not be checked or the
input is wrong. An unreachable NVD is only a warning unless --require-all is given. See "Dependency
scan" in docs/testing.md.
"""
import argparse
import datetime
from fnmatch import fnmatch
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time
from urllib.parse import unquote

REPO = Path(__file__).resolve().parents[2]
THRESHOLD = 7.0
MAX_EXCEPTION_DAYS = 90
LOCK_FILES = ("apps/browser/package-lock.json",
              "apps/daemon/providers/claude-sidecar/package-lock.json")
# The SDK and Claude Code versions the app tells users to install. No package holds them.
CLAUDE_PAIRS = "apps/daemon/src/providers/claude/claude-pairs.json"
FETCH_FILES = ("core/cmake/BundledFonts.cmake", "core/cmake/Dependencies.cmake",
               "core/cmake/ThemeInput.cmake", "cmake/WebRtc.cmake", "cmake/Sparkle.cmake")
SOURCES = ("osv", "nvd", "none", "own", "data")
NPM = {"source": "osv", "ecosystem": "npm", "package": "zod", "version": "{version}", "control": "4.6.5"}
UBUNTU_OPENSSL = {"source": "osv", "ecosystem": "Ubuntu:24.04:LTS", "package": "openssl",
                  "version": "{version}", "control": "3.0.13-0ubuntu3"}
NVD_URL = "https://services.nvd.nist.gov/rest/json/cves/2.0?resultsPerPage=2000&virtualMatchString=cpe:2.3:a:"
RETRY_DELAYS = (5, 31)  # The NVD counts requests over 30 seconds.


class ScanError(Exception):
    """The input is wrong, or a database that must answer did not."""


def read_json(path):
    try:
        return json.loads(Path(path).read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise ScanError(f"{path} cannot be read as JSON") from error


# --- What to look up -----------------------------------------------------------------------------

def check_pins(repo, manifest):
    """The versions looked up must be the ones the build fetches."""
    problems = []
    for component in manifest["pinned"]:
        if not component["pins"]:
            problems.append(f"{component['id']} has no pin in packaging/components.json, so nothing would look it up")
        for pin in component["pins"]:
            if pin["text"] not in (repo / pin["file"]).read_text(encoding="utf-8"):
                problems.append(f"{component['id']}: {pin['file']} no longer contains the pin in packaging/components.json")
    known = " ".join(pin["text"] for component in manifest["pinned"] for pin in component["pins"])
    for name in FETCH_FILES:
        # Comments may name a commit; only commands fetch one.
        code = re.sub(r"#.*", "", (repo / name).read_text(encoding="utf-8"))
        for commit in sorted(set(re.findall(r"\b(?:[0-9a-f]{40}|[0-9a-f]{64})\b", code))):
            if commit not in known:
                problems.append(f"{name} fetches {commit}, which packaging/components.json does not list")
    problems += [f"{component['id']} has no known advisories source"
                 for component in manifest["pinned"] + manifest["libraries"]
                 if component["advisories"].get("source") not in SOURCES]
    if problems:
        raise ScanError("The component list does not match the build:\n  " + "\n  ".join(problems))


def item(name, version, advisories):
    return {"name": name, "version": version, "advisories": advisories}


def hidden(entry):
    return item(entry["name"], "", {"source": "none", "reason": entry["reason"]})


def claude_items(repo):
    pairs = read_json(repo / CLAUDE_PAIRS).get("pairs")
    if not pairs:
        raise ScanError(f"{CLAUDE_PAIRS} lists no pairs")
    items = []
    for pair in pairs:
        # On Linux FaifoCode takes the package of the system's C library.
        platforms = [name + libc for name in pair["platforms"]
                     for libc in (("", "-musl") if name.startswith("linux-") else ("",))]
        packages = [("claude-agent-sdk", pair["sdk"]), ("claude-code", pair["claude_code"])]
        packages += [(f"claude-agent-sdk-{name}", pair["sdk"]) for name in platforms]
        items += [item(f"@anthropic-ai/{name}", version, {**NPM, "package": f"@anthropic-ai/{name}"})
                  for name, version in packages]
    return items


def source_items(repo, manifest):
    check_pins(repo, manifest)
    items = []
    for component in manifest["pinned"]:
        versions = {pin.get("version") or component["version"] for pin in component["pins"]}
        items += [item(component["name"], version, component["advisories"]) for version in sorted(versions)]
    names = ", ".join(library["name"] for library in manifest["libraries"])
    items.append(item("Libraries of the build machine", "", {
        "source": "none", "reason": "Their versions are known only in a package; scan its SBOM. " + names}))
    items += claude_items(repo)
    return items + [hidden(entry) for entry in manifest.get("untracked", [])]


def sbom_items(paths, manifest):
    known = {component["id"]: component for component in manifest["pinned"] + manifest["libraries"]}
    bundled = {name: library for library in manifest["libraries"] for name in library.get("qtNames", [])}
    items, in_qt, contents = {}, set(), set()
    for path in paths:
        packages = read_json(path).get("packages")
        if not isinstance(packages, list) or not packages:
            raise ScanError(f"{path} lists no packages")
        for package in packages:
            name, version = package.get("name", ""), package.get("versionInfo", "NOASSERTION")
            purls = [ref["referenceLocator"] for ref in package.get("externalRefs", [])
                     if ref.get("referenceType") == "purl"]
            identifier = package.get("SPDXID", "")
            contents |= {name.lower()} | {
                unquote(ref["referenceLocator"].partition("#")[0]).rsplit("/", 1)[-1].lower()
                for ref in package.get("externalRefs", []) if ref.get("referenceType") == "native-file"}
            component = known.get(identifier.removeprefix("SPDXRef-Component-"))
            if identifier.startswith("SPDXRef-Qt-") and name.startswith("Chromium: "):
                continue  # Reported as a whole, see "untracked" in components.json.
            if identifier.startswith("SPDXRef-Qt-"):
                component = bundled.get(name)
                if not component or version == "NOASSERTION":
                    in_qt.add(f"{name} {version}".removesuffix(" NOASSERTION"))
                    continue
                name = component["name"]
            purl = purls[0] if purls else ""
            if version in ("", "NOASSERTION"):
                advisories = {"source": "none", "reason": "The package does not say which version it is."}
            elif purl.startswith("pkg:npm/"):
                advisories = {**NPM, "package": unquote(purl[len("pkg:npm/"):].rsplit("@", 1)[0])}
            elif purl.startswith("pkg:deb/ubuntu/openssl@"):
                advisories = UBUNTU_OPENSSL
            elif component:
                advisories = component["advisories"]
            elif identifier == "SPDXRef-Product":
                advisories = {"source": "own"}
            else:
                advisories = {"source": "none", "reason": "It has no entry in packaging/components.json."}
            items[name, version, json.dumps(advisories, sort_keys=True)] = item(name, version, advisories)
    if in_qt:
        items["qt"] = item("Code bundled in Qt", "", {
            "source": "none", "reason": f"Only Qt's own advisories cover it. {', '.join(sorted(in_qt))}"})
    return list(items.values()) + [hidden(entry) for entry in manifest.get("untracked", [])
                                   if any(fnmatch(name, entry["in"]) for name in contents)]


# --- OSV -----------------------------------------------------------------------------------------

def upstream(version):
    """1.5.7_1 is Homebrew's second build of 1.5.7."""
    return re.sub(r"_\d+$", "", version)


def osv_query(advisories, version):
    ecosystem = advisories["ecosystem"]
    if ecosystem == "commit":
        return {"name": advisories["package"], "commit": version}
    return {"name": advisories["package"], "version": version, "ecosystem": ecosystem}


def osv_version(entry):
    version = upstream(entry["version"])
    return entry["advisories"]["version"].format(version=version, dashed=re.sub(r"[._]", "-", version))


def run_osv(lock_files, queries):
    """Findings by query, and by lock file: {key: [(ids, score or None)]}."""
    with tempfile.TemporaryDirectory(prefix="dependency-scan-") as folder:
        # An empty configuration: an ignore list somewhere in the tree must not hide a finding.
        config = Path(folder) / "empty.toml"
        config.write_text("")
        custom = Path(folder) / "osv-scanner-custom.json"
        custom.write_text(json.dumps({"results": [{"packages": [{"package": query} for query in queries]}]}))
        command = ["osv-scanner", "scan", "source", f"--config={config}", "--all-packages",
                   "--format=json", "--verbosity=error", "-L", f"osv-scanner:{custom}"]
        for path in lock_files:
            command += ["-L", f"package-lock.json:{path}"]
        for delay in (*RETRY_DELAYS, None):
            try:
                result = subprocess.run(command, capture_output=True, text=True, timeout=120)
                code, output = result.returncode, result.stdout
            except FileNotFoundError:
                raise ScanError("osv-scanner is not installed") from None
            except subprocess.TimeoutExpired:
                code, output = None, ""
            # 0 is no vulnerability, 1 is some; anything else is an error of the scanner.
            if code in (0, 1):
                break
            if delay is None:
                raise ScanError(f"Not checked: osv-scanner failed three times (exit code {code})")
            time.sleep(delay)
    try:
        packages = [(package["package"], package.get("groups") or [])
                    for result in json.loads(output)["results"] for package in result["packages"]]
    except (ValueError, KeyError, TypeError) as error:
        raise ScanError("Not checked: osv-scanner wrote a report this script does not understand") from error
    found = {}
    for package, groups in packages:
        found[osv_key(package)] = [
            (sorted(set(group["ids"]) | set(group.get("aliases") or [])),
             float(group["max_severity"]) if group.get("max_severity") else None) for group in groups]
    return found


def osv_key(package):
    return package["name"], package.get("version") or package.get("commit") or ""


def locked_packages(path):
    """Every package a lock file installs, so that one the scanner skipped is noticed."""
    names = set()
    for location, entry in read_json(path).get("packages", {}).items():
        if location and not entry.get("link"):
            names.add((entry.get("name") or location.rsplit("node_modules/", 1)[-1], entry["version"]))
    if not names:
        raise ScanError(f"{path} locks no packages")
    return names


# --- NVD -----------------------------------------------------------------------------------------

def fetch_nvd(cpe):
    """Every CVE of a vendor or product, or None when the NVD gives no usable answer."""
    for delay in (*RETRY_DELAYS, None):
        result = subprocess.run(["curl", "--fail", "--silent", "--show-error", "--proto", "=https",
                                 "--max-time", "60", NVD_URL + cpe], capture_output=True, text=True)
        try:
            data = json.loads(result.stdout) if result.returncode == 0 else {}
            if data.get("vulnerabilities") and data["totalResults"] == len(data["vulnerabilities"]):
                return data
        except (ValueError, KeyError):
            pass
        if delay is not None:
            time.sleep(delay)
    return None


def numbers(version):
    return [int(part) for part in re.findall(r"\d+", version)]


def nvd_findings(data, cpe, version):
    """The CVEs whose version range holds this version.

    The NVD's own version search is no help: asked for a version its dictionary lacks it answers
    "none", so the ranges are compared here.
    """
    wanted, found = numbers(version), []
    limits = {"versionStartIncluding": lambda limit: wanted >= limit,
              "versionStartExcluding": lambda limit: wanted > limit,
              "versionEndIncluding": lambda limit: wanted <= limit,
              "versionEndExcluding": lambda limit: wanted < limit}
    for entry in data["vulnerabilities"]:
        cve = entry["cve"]
        matches = [match for configuration in cve.get("configurations", [])
                   for node in configuration["nodes"] for match in node["cpeMatch"]
                   if match["vulnerable"] and match["criteria"].startswith(f"cpe:2.3:a:{cpe}:")]
        for match in matches:
            exact = match["criteria"].split(":")[5]
            if (all(test(numbers(match[name])) for name, test in limits.items() if name in match)
                    if exact == "*" else numbers(exact) == wanted):
                found.append(([cve["id"]], nvd_score(cve)))
                break
    return found


def nvd_score(cve):
    metrics = cve.get("metrics", {})
    for names in (("cvssMetricV40", "cvssMetricV31", "cvssMetricV30"), ("cvssMetricV2",)):
        scores = [metric["cvssData"]["baseScore"] for name in names for metric in metrics.get(name, [])]
        if scores:
            return max(scores)
    return None


# --- Exceptions and verdict ----------------------------------------------------------------------

def read_exceptions(path, today):
    exceptions, problems = [], []
    for index, entry in enumerate(read_json(path)["exceptions"]):
        label = f"exception {index + 1} ({entry.get('id', 'no id')})"
        missing = [key for key in ("id", "component", "reason", "expires")
                   if not isinstance(entry.get(key), str) or not entry[key].strip()]
        if missing or set(entry) - {"id", "component", "reason", "expires"}:
            problems.append(f"{label} needs exactly id, component, reason and expires")
            continue
        try:
            expires = datetime.date.fromisoformat(entry["expires"])
        except ValueError:
            problems.append(f"{label}: expires must be a date such as 2027-01-31")
            continue
        if expires > today + datetime.timedelta(days=MAX_EXCEPTION_DAYS):
            problems.append(f"{label} may last {MAX_EXCEPTION_DAYS} days at most")
        exceptions.append({**entry, "expired": expires < today, "used": False})
    if problems:
        raise ScanError("The exception list is not valid:\n  " + "\n  ".join(problems))
    return exceptions


def judge(name, version, findings, exceptions):
    """(lines to print, number of findings that fail)."""
    lines, failed, low = [], 0, 0
    for ids, score in sorted(findings, key=lambda finding: -(finding[1] or 99)):
        if score is not None and score < THRESHOLD:
            low += 1
            continue
        text = f"{name} {version}: {', '.join(ids)}, " + (f"score {score}" if score is not None else "no score")
        entry = next((entry for entry in exceptions if entry["component"] == name and entry["id"] in ids), None)
        if entry:
            entry["used"] = True
        if entry and not entry["expired"]:
            lines.append(f"EXCEPTION    {text}, until {entry['expires']}: {entry['reason']}")
        else:
            failed += 1
            lines.append(f"VULNERABLE   {text}" + (f" (the exception expired on {entry['expires']})" if entry else ""))
    if low:
        lines.append(f"note         {name} {version}: {low} below {THRESHOLD}")
    return lines, failed


def scan(items, lock_files, exceptions, require_all):
    osv = [entry for entry in items if entry["advisories"]["source"] == "osv"]
    nvd = [entry for entry in items if entry["advisories"]["source"] == "nvd"]
    lines, failed, unchecked, clean = [], 0, [], 0
    results = []  # (name, version, findings)

    queries = {}
    controls = [entry["advisories"] for entry in osv] + ([NPM] if lock_files else [])
    for entry in osv:
        query = osv_query(entry["advisories"], osv_version(entry))
        queries[osv_key(query)] = query
    for advisories in controls:
        # One control for npm as a whole, one for every other package.
        control = NPM if advisories["ecosystem"] == "npm" else advisories
        query = osv_query(control, control["control"])
        queries[osv_key(query)] = query
    found = run_osv(lock_files, list(queries.values())) if queries else {}

    def control_answers(advisories):
        control = NPM if advisories["ecosystem"] == "npm" else advisories
        return bool(found.get((control["package"], control["control"])))

    for entry in osv:
        key = osv_key(osv_query(entry["advisories"], osv_version(entry)))
        if key not in found or not control_answers(entry["advisories"]):
            unchecked.append((entry["name"], entry["version"], "OSV", True))
        else:
            results.append((entry["name"], entry["version"], found[key]))
    for path in lock_files:
        for name, version in sorted(locked_packages(path)):
            if (name, version) not in found or not control_answers(NPM):
                unchecked.append((name, version, "OSV", True))
            else:
                results.append((name, version, found[name, version]))

    answers = {}
    for entry in nvd:
        cpe, control = entry["advisories"]["cpe"], entry["advisories"]["control"]
        if cpe not in answers:
            data = fetch_nvd(cpe)
            answers[cpe] = data if data and nvd_findings(data, cpe, control) else None
        if answers[cpe] is None:
            unchecked.append((entry["name"], entry["version"], "NVD", require_all))
        else:
            results.append((entry["name"], entry["version"], nvd_findings(answers[cpe], cpe, upstream(entry["version"]))))

    for name, version, findings in dict.fromkeys((n, v, json.dumps(f)) for n, v, f in results):
        printed, count = judge(name, version, json.loads(findings), exceptions)
        lines += printed
        failed += count
        clean += not json.loads(findings)
    for name, version, database, fatal in unchecked:
        lines.append(f"NOT CHECKED  {name} {version}: {database} gave no usable answer" + ("" if fatal else " (warning)"))
    for entry in items:
        if entry["advisories"]["source"] == "none":
            lines.append(f"NOT TRACKED  {entry['name']} {entry['version']}".rstrip() + f": {entry['advisories']['reason']}")
    lines += [f"note         the exception for {entry['component']} {entry['id']} matches nothing; remove it"
              for entry in exceptions if not entry["used"]]
    lines.append(f"{clean} without a known vulnerability, {failed} vulnerable, {len(unchecked)} not checked, "
                 f"{sum(entry['advisories']['source'] == 'none' for entry in items)} not tracked by any database")
    return lines, 1 if failed else 2 if any(fatal for *_, fatal in unchecked) else 0


def main(arguments=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("mode", choices=("source", "sbom"))
    parser.add_argument("sbom", nargs="*", type=Path, help="SPDX JSON files of built packages")
    parser.add_argument("--require-all", action="store_true",
                        help="fail when the NVD cannot be reached too: daily scan and before a release")
    parser.add_argument("--repo", type=Path, default=REPO)
    parser.add_argument("--exceptions", type=Path, help="default: tools/ci/dependency-exceptions.json")
    # Intermixed: an option may also stand between the mode and the files.
    args = parser.parse_intermixed_args(arguments)
    if (args.mode == "sbom") != bool(args.sbom):
        parser.error("name SBOM files with sbom, and only then")
    try:
        manifest = read_json(args.repo / "packaging/components.json")
        exceptions = read_exceptions(args.exceptions or args.repo / "tools/ci/dependency-exceptions.json",
                                     datetime.datetime.now(datetime.timezone.utc).date())
        if args.mode == "source":
            items, locks = source_items(args.repo, manifest), [args.repo / name for name in LOCK_FILES]
        else:
            items, locks = sbom_items(args.sbom, manifest), []
        lines, code = scan(items, locks, exceptions, args.require_all)
    except ScanError as error:
        print(error, file=sys.stderr)
        return 2
    print("\n".join(lines))
    if os.environ.get("GITHUB_STEP_SUMMARY"):
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as summary:
            summary.write("```\n" + "\n".join(lines) + "\n```\n")
    return code


if __name__ == "__main__":
    sys.exit(main())
