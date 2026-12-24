#!/usr/bin/env python3
"""Scan the commits of a pull request for secrets with gitleaks.

    python3 tools/ci/scan_secrets.py origin/integration HEAD

Reads the changes and messages of the commits in HEAD that BASE does not have, so older history
never fails a pull request. Prints where a finding is, never its value. Exits 0 when nothing is
found, 1 for findings and 2 when the scan could not run. See "Secret scan" in docs/testing.md.
"""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

LEAKS_FOUND = 3  # gitleaks also exits 1 for its own errors, so findings get their own code.


class ScanError(Exception):
    pass


def git(repo, *args):
    result = subprocess.run(["git", "-C", str(repo), *args], capture_output=True)
    if result.returncode != 0:
        raise ScanError(f"git {args[0]} failed: {result.stderr.decode('utf-8', 'replace').strip()}")
    return result.stdout


def gitleaks(repo, *args, stdin=None):
    """Runs one scan and returns its findings. The report stays in a private temporary folder."""
    # Settings from the environment could replace the configuration of the repository.
    env = {k: v for k, v in os.environ.items() if not k.startswith("GITLEAKS_")}
    with tempfile.TemporaryDirectory() as folder:
        report = Path(folder) / "report.json"
        command = ["gitleaks", *args, "--no-banner", "--redact=100", "--ignore-gitleaks-allow",
                   "--log-level=error", f"--exit-code={LEAKS_FOUND}", "--report-format=json",
                   f"--report-path={report}"]
        config = repo / ".gitleaks.toml"
        if config.is_file():
            command.append(f"--config={config}")
        ignore = repo / ".gitleaksignore"
        if ignore.is_file():
            command.append(f"--gitleaks-ignore-path={ignore}")
        try:
            result = subprocess.run(command, cwd=repo, env=env, input=stdin,
                                    stdin=subprocess.DEVNULL if stdin is None else None,
                                    capture_output=True)
        except FileNotFoundError:
            raise ScanError("gitleaks is not installed") from None
        # gitleaks can log an error of git and still exit 0: a scan that logged one is not a pass.
        if result.returncode not in (0, LEAKS_FOUND) or result.stderr.strip():
            raise ScanError(f"gitleaks failed with exit code {result.returncode}")
        findings = json.loads(report.read_text(encoding="utf-8")) or []
        if bool(findings) != (result.returncode == LEAKS_FOUND):
            raise ScanError("the gitleaks report does not match its exit code")
        return findings


def scan(repo, base, head):
    """Returns the number of commits read and one line of text for each finding."""
    base, head = (git(repo, "rev-parse", "--verify", "--end-of-options", f"{name}^{{commit}}")
                  .decode().strip() for name in (base, head))
    commits = git(repo, "rev-list", f"{base}..{head}").decode().split()
    if not commits:
        return 0, []
    shallow = repo / git(repo, "rev-parse", "--git-path", "shallow").decode().rstrip("\n")
    if shallow.is_file() and not set(commits).isdisjoint(shallow.read_text().split()):
        raise ScanError("the history of the new commits is cut off; fetch all of it first")
    lines = []
    # remerge shows what a merge commit changed by hand; git leaves merge commits out by default.
    for finding in gitleaks(repo, "git", f"--log-opts=--diff-merges=remerge {base}..{head}", "."):
        # json.dumps keeps a line break in a file name from starting a line of its own in the log.
        lines.append(f"{finding['RuleID']}: {json.dumps(finding['File'])} line "
                     f"{finding['StartLine']}, commit {finding['Commit'][:12]}\n"
                     f"  fingerprint: {json.dumps(finding['Fingerprint'])}")
    messages = git(repo, "log", "--format=%B", f"{base}..{head}")
    if gitleaks(repo, "stdin", stdin=messages):
        found = [f"{finding['RuleID']}: message of commit {commit[:12]}" for commit in commits
                 for finding in gitleaks(repo, "stdin", stdin=git(
                     repo, "show", "--no-patch", "--format=%B", commit))]
        lines.extend(found or ["a commit message; no single message matches on its own"])
    return len(commits), lines


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("base", help="commit the pull request merges into")
    parser.add_argument("head", help="last commit of the pull request")
    parser.add_argument("--repo", type=Path, default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    try:
        count, findings = scan(args.repo.resolve(), args.base, args.head)
    except ScanError as error:
        print(f"Secret scan could not run: {error}", file=sys.stderr)
        return 2
    print(f"Secret scan read {count} new commits: {len(findings)} findings.")
    if not findings:
        return 0
    print("\n".join(findings))
    print("If a value is real, revoke it first: a pushed commit stays public after it is changed.\n"
          "For a false positive, follow \"Secret scan\" in docs/testing.md.")
    return 1


if __name__ == "__main__":
    sys.exit(main())
