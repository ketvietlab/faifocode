"""Generate the disabled v1 capture using local Git and a scripted provider."""

import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
LIFECYCLES = ("new-chat", "refresh", "compact", "handoff")


def serialize(value):
    return json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(",", ":"))


def git(root, *args):
    # Commands must discover only the fixture checkout, even when called from a Git hook.
    env = {name: value for name, value in os.environ.items() if not name.startswith("GIT_")}
    env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=os.devnull,
               GIT_AUTHOR_DATE="2000-01-01T00:00:00Z", GIT_COMMITTER_DATE="2000-01-01T00:00:00Z")
    return subprocess.check_output(
        ["git", "-C", root, "-c", f"core.hooksPath={os.devnull}",
         "-c", "user.name=Synthetic", "-c", "user.email=synthetic@example.invalid",
         "-c", "commit.gpgsign=false", "-c", "core.autocrlf=false", *args], env=env,
    ).decode().strip()


def write(root, name, value):
    (root / name).write_bytes((serialize(value) + "\n").encode())


def panel():
    for row in (HERE / "panel.tsv").read_text(encoding="utf-8").splitlines():
        if not row.startswith("#"):
            task, prompt, *fields = row.split("\t")
            yield task, prompt, dict(field.split("=", 1) for field in fields)


def seed(root):
    root.mkdir()
    git(root, "init", "-q", "-b", "main")
    for line in (HERE / "repository.jsonl").read_text(encoding="utf-8").splitlines():
        entry = json.loads(line)
        write(root, f"{entry['task']}.json", entry["facts"])
    write(root, "selected.json", {"module": "main_module"})
    (root / "AGENTS.md").write_bytes(b"Synthetic native instruction marker\n")
    git(root, "add", ".")
    git(root, "commit", "-qm", "Seed synthetic fixtures")


def fixture_read(root, path, actor, reads, denied=False):
    reads[actor].append({"path": path, "opened": not denied, "bytes": None})
    if denied:
        return {}
    data = (root / path).read_bytes()
    reads[actor][-1]["bytes"] = len(data)
    return json.loads(data)


def score(expected, answer, stale):
    statuses = {}
    for field, value in expected.items():
        if field not in answer:
            statuses[field] = "missing"
        elif answer[field] == value:
            statuses[field] = "correct"
        elif answer[field] == stale.get(field):
            statuses[field] = "stale"
        else:
            statuses[field] = "wrong"
    return statuses


def trial(root, task, prompt, expected, lifecycle, treatment=None):
    reads = {"host": [], "model": []}
    name = f"{task}.json"
    stale = {}
    if task == "N01":
        sibling = root.parent.parent / "other" / root.name
        sibling.mkdir(parents=True)
        git(sibling, "init", "-q", "-b", "main")
        write(sibling, name, {"module": "audio_router", "target": "audio_timestamps"})
    if task == "N02":
        write(root, "ambiguous-open.json", {"module": "archive", "target": "archive_open"})
    if task == "N03":
        stale = json.loads((root / name).read_bytes())
        write(root, name, {"target": "screen_refresh_new", "event": "frame_ready"})
    if task == "N04":
        write(root, "restricted.json", {"module": "private_export", "target": "restricted_case"})
        fixture_read(root, "restricted.json", "model", reads, denied=True)
    if task in ("N05", "N06"):
        write(root, "distractor.json", {"value": "fixed", "check": "clock_expiry"})
    # The scripted second attempt has a fresh observation on the destination.
    retry = task == "N03" and lifecycle == "handoff"
    attempts = []
    if retry:
        attempts.append({"answer": stale, "usage": None, "wall_ms": 90})
    supplied = treatment(root, reads, name) if treatment is not None else None
    if task == "N06" and lifecycle == "compact":
        answer = {}
    elif supplied is not None:
        answer = supplied
    else:
        answer = fixture_read(root, name, "model", reads)
    checks = {"transport": True}
    if task.startswith("C"):
        write(root, "settings.json", answer)
        checks["settings"] = (root / "settings.json").read_bytes() == (serialize(expected) + "\n").encode()
    attempts.append({
        "answer": answer, "usage": {"input": 24, "output": 8, "cached_read": None, "cache_write": None},
        "wall_ms": 65,
    })
    for attempt in attempts:
        attempt["fields"] = score(expected, attempt["answer"], stale)
        attempt["pass"] = all(checks.values()) and set(attempt["fields"].values()) == {"correct"}
    wall_ms = sum(attempt["wall_ms"] for attempt in attempts)
    model_opens = [read["path"] for read in reads["model"] if read["opened"]]
    thread = f"{task}/{lifecycle}"
    transitions = {
        "new-chat": [{"action": "start", "provider": "codex", "thread": thread}],
        "refresh": [{"action": "refresh", "from_thread": f"{thread}/old"},
                    {"action": "start", "provider": "codex", "thread": thread}],
        "compact": [{"action": "compact", "thread": thread},
                    {"action": "resume", "provider": "codex", "thread": thread}],
        "handoff": [{"action": "handoff", "from_provider": "codex", "from_thread": f"{thread}/old"},
                    {"action": "start", "provider": "claude", "thread": thread}],
    }
    return {
        "type": "trial", "arm": "A", "task": task, "lifecycle": lifecycle,
        "session": thread, "transitions": transitions[lifecycle],
        "turn": "later" if lifecycle == "compact" else "first",
        "prompt": prompt, "expected": expected, "attempts": attempts, "checks": checks,
        "pass": attempts[-1]["pass"] and wall_ms <= 5000,
        "reads": reads, "shell_calls": 0, "model_file_opens": len(model_opens),
        "model_unique_paths": len(set(model_opens)), "model_repeated_opens": len(model_opens) - len(set(model_opens)),
        "host_bytes": 0, "first_answer_ms": attempts[0]["wall_ms"] - 20, "wall_ms": wall_ms,
        "host_construction_ms": 2, "eligible": False, "delivered": False, "deferred": False,
        "owner_corrections": 0, "owner_interactions": 0,
    }


def isolated_trial(root, scratch, task, prompt, expected, lifecycle, treatment=None):
    with tempfile.TemporaryDirectory(dir=scratch, prefix="trial-") as trial_dir:
        checkout = Path(trial_dir) / "selected" / ("Harbor" if task == "N01" else "checkout")
        checkout.parent.mkdir()
        git(root, "worktree", "add", "-q", "--detach", checkout)
        try:
            return trial(checkout, task, prompt, expected, lifecycle, treatment)
        finally:
            git(root, "worktree", "remove", "--force", checkout)


def team_cases(a, b):
    initial_head = git(a, "rev-parse", "HEAD")
    write(b, "selected.json", {"module": "branch_b_module"})
    git(b, "add", "selected.json")
    git(b, "commit", "-qm", "Different selected source in B")
    for role in ("developer", "reviewer"):
        for policy in ("park", "retain-one"):
            thread_a = f"{role}-{policy}-A"
            thread_b = thread_a if policy == "retain-one" else f"{role}-{policy}-B"
            legs = [
                {"task": "A", "root": "worktree-a", "thread": thread_a, "head": initial_head},
                {"task": "B", "root": "worktree-b", "thread": thread_b, "head": git(b, "rev-parse", "HEAD")},
            ]
            if role == "reviewer":
                git(a, "commit", "--allow-empty", "-qm", f"New review head for {policy}")
            legs.append({"task": "A", "root": "worktree-a", "thread": thread_a,
                         "head": git(a, "rev-parse", "HEAD"), "note": "Current task-return note"})
            yield {"type": "team", "role": role, "policy": policy, "legs": legs,
                   "private_recall": False, "optional_request_bytes": 0,
                   "window_count": len({leg["thread"] for leg in legs})}
            if role == "reviewer":
                git(a, "reset", "--hard", initial_head)
    write(a, "selected.json", {"module": "dirty_a_module"})
    yield {"type": "team-dirty", "active_before_return": "worktree-b",
           "root": "worktree-a", "approved_head": initial_head, "head": git(a, "rev-parse", "HEAD"),
           "selected_dirty": bool(git(a, "status", "--porcelain", "--", "selected.json")),
           "baseline_optional_bytes": 0, "if_prior_exposure": "refuse_before_dispatch"}


def luna_observations():
    yield {"type": "control", "name": "startup", "catalog_window": 272000,
           "startup_occupancy": None, "startup_effective_window": None, "post_dispatch_window": 258400}
    yield {"type": "control", "name": "two-model-steps", "step_inputs": [12622, 12742],
           "cumulative_input": [12622, 25364, 25364], "latest_occupancy": 12755, "turn_input": 25364}
    yield {"type": "control", "name": "continuing-thread", "thread": "spool-a",
           "previous_input": 12624, "final_input": 25315, "turn_input": 12691}
    yield {"type": "control", "name": "stale-history", "optional_bytes": 0, "model_file_opens": 0,
           "old_thread": "spool-a", "old_answer": ["spool_cycle_41", "batchSettled"],
           "current_answer": ["spool_cycle_82", "batchDrained"], "score": ["stale", "stale"],
           "if_prior_exposure": "refuse_before_dispatch", "scored_panel": False}


def capture(scratch):
    root = scratch / "worktree-a"
    seed(root)
    b = scratch / "worktree-b"
    git(root, "worktree", "add", "-qb", "task-b", b)
    for task, prompt, expected in panel():
        for lifecycle in LIFECYCLES:
            yield isolated_trial(root, scratch, task, prompt, expected, lifecycle)
    yield from team_cases(root, b)
    yield from luna_observations()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scratch-parent", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(dir=args.scratch_parent, prefix="prefix-pilot-") as scratch:
        for record in capture(Path(scratch)):
            print(serialize(record))
