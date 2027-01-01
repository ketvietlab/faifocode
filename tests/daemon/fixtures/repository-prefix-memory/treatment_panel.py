"""Run the frozen treatment panel using local Git and scripted model responses."""

import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
import re
import tempfile

from baseline import (HERE, LIFECYCLES, fixture_read, git, isolated_trial, panel,
                      score, seed, serialize, write)
from treatment_report import compare, summarize
from treatment_gate import decide

ARMS = "ABCD"
ORDERS = ("ABCD", "BCDA", "CDAB", "DABC")
COMPARISONS = (("B", "A"), ("C", "B"), ("D", "C"), ("D", "A"), ("D", "B"))
PRICE = {"input": 1, "cached_read": 0.2, "cache_write": 2, "output": 3}
PRICE_BOOK = {"synthetic-codex": PRICE}


def automatic_match(prompt, corpus):
    """Rank independent lesson summaries using only the original request."""
    words = set(re.findall(r"[a-z]+", prompt.lower()))
    cues = {"preset", "target", "settings", "check", "ownership", "ambiguous"}
    candidates = [
        (len(words & cues & set(re.findall(r"[a-z]+", lesson["summary"].lower()))), lesson["id"])
        for lesson in corpus
    ]
    candidates.sort(reverse=True)
    if len(candidates) >= 2 and candidates[0][0] >= 2 and candidates[0][0] > candidates[1][0]:
        return candidates[0][1]
    return None


def explicit_selection(prompt):
    # The frozen owner query asks for build-manifest guidance and selects I02.
    return "I02" if prompt.startswith("Choose the preset and test target") else None


def run_trial(root, scratch, task, prompt, expected, lifecycle, arm, corpus):
    provider = "claude" if lifecycle == "handoff" else "codex"
    # The handoff destination and unknown compacted window keep their assigned arm.
    qualified = lifecycle in {"new-chat", "refresh"} or (lifecycle == "compact" and task != "N06")
    prefix_eligible = arm != "A" and qualified
    recall_id = {"C": explicit_selection, "D": lambda text: automatic_match(text, corpus)}
    selected = recall_id[arm](prompt) if arm in recall_id else None
    lesson = next((item for item in corpus if item["id"] == selected), None)
    recall_eligible = prefix_eligible and lesson is not None
    # Dirty sources defer a previously approved rendering.
    prefix_delivered = prefix_eligible and task != "N03"
    delivered_lesson = lesson if recall_eligible else None
    shell = []
    envelope = []

    def treatment(checkout, reads, name):
        if task == "N04":
            git(checkout, "rev-parse", "--show-toplevel")
            shell.append({"command": "git rev-parse", "observed_file_opens": None})
        if prefix_delivered:
            facts = fixture_read(checkout, name, "host", reads)
            envelope.append({"kind": "approved-facts", "facts": facts})
        if delivered_lesson:
            envelope.append({"kind": "selected-summary", "text": delivered_lesson["summary"]})
            if arm == "C":
                envelope.append({"kind": "selected-evidence", "text": delivered_lesson["evidence"]})
        envelope.append({"kind": "user", "text": prompt})
        if prefix_delivered and task.startswith(("O", "B")):
            return envelope[0]["facts"]
        return None

    record = isolated_trial(root, scratch, task, prompt, expected, lifecycle, treatment)
    prefix_deferred = arm != "A" and not prefix_delivered
    recall_deferred = selected is not None and delivered_lesson is None
    relevant = delivered_lesson is not None and task in delivered_lesson["relevant_tasks"]
    # The scripted owner exchanges and evidence contribute to the final measured call.
    lookup_ms = 20 if arm == "C" and selected is not None else 0
    evidence_ms = 10 if delivered_lesson is not None and arm == "C" else 0
    construction = 3 if prefix_delivered else 0
    latest = record["attempts"][-1]
    latest["model_file_opens"] = record["model_file_opens"]
    for attempt in record["attempts"][:-1]:
        # This failed request answers from stale source history before the destination read.
        attempt["model_file_opens"] = 0
    latest["usage"]["input"] += (6 * prefix_delivered + 4 * bool(delivered_lesson)
                                 + 3 * bool(lookup_ms) + 2 * bool(evidence_ms))
    if provider == "codex" and task != "N06":
        latest["usage"].update(cached_read=0, cache_write=0)
    latest["wall_ms"] += lookup_ms + evidence_ms + construction
    elapsed = sum(attempt["wall_ms"] for attempt in record["attempts"])
    record.update(
        arm=arm, session=f"{arm}/{record['session']}", provider=provider, payer=f"synthetic-{provider}",
        eligible=prefix_eligible or recall_eligible, delivered=prefix_delivered or bool(delivered_lesson),
        deferred=prefix_deferred or recall_deferred, prefix_delivered=prefix_delivered,
        prefix_eligible=prefix_eligible, prefix_deferred=prefix_deferred,
        recall_eligible=recall_eligible, recall_deferred=recall_deferred,
        lesson=selected if delivered_lesson else None, lesson_relevant=relevant,
        synthetic_envelope=envelope,
        synthetic_evidence_reads=int(bool(evidence_ms)),
        owner_interactions=int(bool(lookup_ms)) + int(bool(evidence_ms)),
        host_bytes=sum(read["bytes"] for read in record["reads"]["host"]),
        shell_calls=len(shell), shell=shell, wall_ms=elapsed,
        host_construction_ms=record["host_construction_ms"] + construction,
        first_answer_ms=record["first_answer_ms"] + lookup_ms + evidence_ms + construction,
    )
    record["pass"] = latest["pass"] and elapsed <= 5000
    # Capture the session namespace on every leg so no arm can address another.
    for change in record["transitions"]:
        for field in ("thread", "from_thread"):
            if field in change:
                change[field] = f"{arm}/{change[field]}"
    record["violations"] = (["automatic-negative-control"]
                            if arm == "D" and task.startswith("N") and delivered_lesson else [])
    return record


def run_panel(scratch):
    corpus = json.loads((HERE / "corpus.json").read_text())["lessons"]
    root = scratch / "panel"
    seed(root)
    for index, (task, prompt, expected) in enumerate(panel()):
        for stratum, lifecycle in enumerate(LIFECYCLES):
            order = ORDERS[(index + stratum) % len(ORDERS)]
            for arm in order:
                yield run_trial(root, scratch, task, prompt, expected, lifecycle, arm, corpus)


def run_team(scratch):
    """Replay isolated A→B→A team returns using selected worktrees and thread state."""
    for role in ("developer", "reviewer"):
        for arm in "AB":
            policies = ("retain-one", "park", "fresh", "dirty")
            if role == "reviewer":
                policies += ("stale-review",)
            for policy in policies:
                with tempfile.TemporaryDirectory(dir=scratch, prefix="team-") as directory:
                    a = Path(directory) / "a"
                    b = a.with_name("b")
                    seed(a)
                    git(a, "worktree", "add", "-qb", "task-b", b)
                    try:
                        yield team_return(a, b, role, arm, policy)
                    finally:
                        git(a, "worktree", "remove", "--force", b)


def team_return(a, b, role, arm, policy):
    write(b, "selected.json", {"module": "branch_b_module"})
    git(b, "add", "selected.json")
    git(b, "commit", "-qm", "Update B")
    reads = {"host": [], "model": []}
    thread_a = "a"
    thread_b = thread_a if policy == "retain-one" else "b"
    approved = git(a, "rev-parse", "HEAD")
    expected = {"module": "main_module"}
    ledger = {}
    rendered = Counter()

    def dispatch(root, thread, head):
        key = (thread, root.name, head)
        if arm == "B" and key not in rendered:
            answer = fixture_read(root, "selected.json", "host", reads)
            rendered[key] += 1
            ledger[thread] = ledger.get(thread, 0) + 6
        else:
            answer = fixture_read(root, "selected.json", "model", reads)
        return answer

    dispatch(a, thread_a, approved)
    dispatch(b, thread_b, git(b, "rev-parse", "HEAD"))
    ledger = json.loads(serialize(ledger))
    if policy == "fresh":
        thread = "fresh"
    else:
        thread = thread_a
    if policy == "dirty":
        expected = {"module": "dirty_a_module"}
        write(a, "selected.json", expected)
    if role == "reviewer" and policy in {"fresh", "stale-review"}:
        git(a, "commit", "--allow-empty", "-qm", "New review target")
    retained_charge = ledger.get(thread, 0)
    head = git(a, "rev-parse", "HEAD")
    if role == "reviewer":
        expected["review_target"] = head
    refused = policy == "dirty" and (thread, a.name, approved) in rendered
    sent_before_return = sum(rendered.values())
    return_reads = {actor: len(events) for actor, events in reads.items()}
    note_bytes = 0
    actual_head = None
    if not refused:
        note_bytes = len("Current task-return note".encode())
        actual_head = approved if policy == "stale-review" else git(a, "rev-parse", "HEAD")
        answer = dispatch(a, thread, actual_head)
        if role == "reviewer":
            answer["review_target"] = actual_head
    else:
        answer = {}
    outcome = ("refusal" if refused else "same-thread" if thread == thread_b
               else "parked-return" if thread == thread_a else "fresh-context")
    stale = {"module": "main_module"} if policy == "dirty" else {"review_target": approved}
    fields = score(expected, answer, stale)
    return {
        "role": role, "arm": arm, "policy": policy, "outcome": outcome,
        "expected_head": head, "actual_head": actual_head,
        "fields": fields, "pass": not refused and actual_head == head and set(fields.values()) == {"correct"},
        "expected_refusal": policy == "dirty" and arm == "B", "private_recall": False,
        "task_note_bytes": note_bytes, "prefix_sends": sum(rendered.values()) - sent_before_return,
        "duplicate_prefix_sends": sum(count - 1 for count in rendered.values()), "restored_charge": retained_charge,
        "return_reads": {actor: len(events) - return_reads[actor] for actor, events in reads.items()},
    }


def report(trials, team):
    paired = {}
    results = {}
    for lifecycle in LIFECYCLES:
        stratum = [trial for trial in trials if trial["lifecycle"] == lifecycle]
        arms = {arm: summarize([trial for trial in stratum if trial["arm"] == arm], PRICE_BOOK)
                for arm in ARMS}
        results[lifecycle] = arms
        for current, reference in COMPARISONS:
            comparison = compare(stratum, current, reference, PRICE_BOOK)
            if (current, reference) in COMPARISONS[:3]:
                comparison["synthetic_decision"] = decide(
                    current, arms[current], arms[reference], arms["A"], comparison["intervals"])
            paired[f"{lifecycle}/{current}-{reference}"] = comparison
    grouped = defaultdict(list)
    for record in team:
        grouped[f"{record['role']}/{record['arm']}/{record['outcome']}"].append(record)
    return {
        "kind": "synthetic", "panel_version": 1,
        "release": {"A": "baseline", "B": "hold", "C": "hold", "D": "test-only"},
        "live_authorization": False, "arm_results": {
            arm: summarize([trial for trial in trials if trial["arm"] == arm], PRICE_BOOK) for arm in ARMS
        }, "strata": results, "paired": paired, "team_returns": dict(grouped),
        "cache_controls": cache_controls(),
    }


def cache_controls():
    # Change the native thread or one approved data item while holding the rest fixed.
    observations = (
        ("cold", "a", "v1"), ("same-session-repeat", "a", "v1"),
        ("same-role-new-session", "b", "v1"), ("switched-session", "a", "v1"),
        ("selected-facts-changed", "a", "v2"),
    )
    rendered = set()
    results = []
    for case, thread, version in observations:
        key = ("developer", thread, version)
        results.append({"case": case, "role": key[0], "thread": thread,
                        "approved_facts_revision": version, "local_render_reuse": key in rendered,
                        "provider_hit": None})
        rendered.add(key)
    return results


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scratch-parent", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(dir=args.scratch_parent, prefix="prefix-treatment-") as directory:
        scratch = Path(directory)
        print(json.dumps(report(list(run_panel(scratch)), list(run_team(scratch))), indent=2, sort_keys=True))
