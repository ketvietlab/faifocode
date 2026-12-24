#!/usr/bin/env python3
"""Scan the commits of a pull request for secrets with gitleaks.

    python3 tools/ci/scan_secrets.py origin/integration HEAD

Reads the changes, new file names and messages of the commits in HEAD that BASE does not have, so
older history never fails a pull request. Prints where a finding is, never its value: a file name that may
hold the value is left out. Exits 0 when nothing is found, 1 for findings and 2 when the scan could
not run. See "Secret scan" in docs/testing.md.
"""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys

LEAKS_FOUND = 3  # gitleaks also exits 1 for its own errors, so findings get their own code.
SHARED_TEXT = 8  # A name with this many characters in a row from a reported line is not printed.


class ScanError(Exception):
    pass


def git(repo, *args):
    result = subprocess.run(["git", "-C", str(repo), *args], capture_output=True)
    if result.returncode != 0:
        # What git says can quote a file name, and a file name can hold a secret.
        raise ScanError(f"git {args[0]} failed with exit code {result.returncode}")
    return result.stdout


def gitleaks(repo, *args, stdin=None):
    """Runs one scan and returns its findings.

    The report is read from a pipe and never written to disk: --redact does not cover its commit
    messages and file names.
    """
    # Settings from the environment could replace the configuration of the repository.
    env = {k: v for k, v in os.environ.items() if not k.startswith("GITLEAKS_")}
    command = ["gitleaks", *args, "--no-banner", "--redact=100", "--ignore-gitleaks-allow",
               "--log-level=error", f"--exit-code={LEAKS_FOUND}", "--report-format=json",
               "--report-path=-"]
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
    try:
        findings = json.loads(result.stdout) or []
    except ValueError:
        raise ScanError("gitleaks did not write a readable report") from None
    if bool(findings) != (result.returncode == LEAKS_FOUND):
        raise ScanError("the gitleaks report does not match its exit code")
    return findings


def scan_each(repo, commits, read, place):
    """Scans the text read(commit) returns: all commits at once, then one by one to place a finding.

    Returns the lines to print and the texts with a finding.
    """
    if not gitleaks(repo, "stdin", stdin=b"\n".join(map(read, commits))):
        return [], []
    lines, texts = [], []
    for commit in commits:
        text = read(commit)
        for finding in gitleaks(repo, "stdin", stdin=text):
            lines.append(f"{finding['RuleID']}: {place} of commit {commit[:12]}")
            texts.append(text.decode("utf-8", "replace"))
    if not lines:
        raise ScanError(f"a finding in the {place} of the new commits could not be placed")
    return lines, texts


def reported_lines(repo, finding):
    """The lines of a finding and one line around them, or None when they cannot be read."""
    name = finding["File"]
    # For a conflict solved in a merge commit, gitleaks keeps the "b/" that git diff puts first.
    for path in (name, name.removeprefix("b/")):
        try:
            text = git(repo, "show", f"{finding['Commit']}:{path}").decode("utf-8", "replace")
        except ScanError:
            continue
        return "\n".join(text.split("\n")[max(finding["StartLine"] - 2, 0):finding["EndLine"] + 1])
    return None


def may_hold_value(name, texts):
    """Whether a file name repeats a part of a text that holds a secret."""
    name = name.casefold()
    parts = {name[i:i + SHARED_TEXT] for i in range(max(len(name) - SHARED_TEXT, 0) + 1)}
    return any(part in text.casefold() for text in texts for part in parts)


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

    def message(commit):
        return git(repo, "show", "--no-patch", "--format=%B", commit)

    def names(commit, *options):
        # Without rename detection, a moved file is its old name removed and its new name added.
        return git(repo, "show", "--diff-merges=remerge", "--no-renames", "--format=",
                   "--name-only", "-z", *options, commit).replace(b"\0", b"\n")

    def new_names(commit):
        # Editing or removing a file does not bring in its name.
        return names(commit, "--diff-filter=A")

    # remerge shows what a merge commit changed by hand; git leaves merge commits out by default.
    findings = gitleaks(repo, "git", f"--log-opts=--diff-merges=remerge {base}..{head}", ".")
    message_lines, message_texts = scan_each(repo, commits, message, "the message")
    name_lines, _ = scan_each(repo, commits, new_names, "a file name")

    texts = [reported_lines(repo, finding) for finding in findings]
    # Without every text that holds a value, or with a value in some name, no name is known safe.
    # That includes the older names of files these commits only edit or remove.
    hide_all = None in texts or bool(
        findings and gitleaks(repo, "stdin", stdin=b"\n".join(map(names, commits))))
    lines = []
    for finding in findings:
        place = f"line {finding['StartLine']}, commit {finding['Commit'][:12]}"
        if hide_all or may_hold_value(finding["File"], texts + message_texts):
            lines.append(f"{finding['RuleID']}: {place}, in a file whose name is not printed "
                         "because it may hold the value")
            continue
        # json.dumps keeps a line break in a file name from starting a line of its own in the log.
        lines.append(f"{finding['RuleID']}: {json.dumps(finding['File'])} {place}\n"
                     f"  fingerprint: {json.dumps(finding['Fingerprint'])}")
    return len(commits), lines + message_lines + name_lines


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
