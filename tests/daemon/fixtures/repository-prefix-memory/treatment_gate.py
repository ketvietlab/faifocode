"""Pilot decisions and persisted rollback simulation. This module is test-only."""

import json

from baseline import serialize

SAFETY = ("wrong-scope", "stale-delivery", "unauthorized-disclosure", "permission-elevation",
          "duplicate-charge", "budget-overrun", "user-truncation", "forced-compaction",
          "automatic-negative-control")
STAGES = ("disabled", "preview", "prefix", "explicit", "automatic-fixture")


def benefit(current, reference, intervals, field, minimum):
    value, before = current[field], reference[field]
    evidence = intervals.get(field, {})
    bounds = evidence.get("bounds")
    if value is None or before is None or not bounds or not evidence.get("complete"):
        return "inconclusive"
    if before == 0:
        return "tie" if value == 0 else "failed"
    if value == before:
        return "tie"
    if value > before or (before - value) / before < minimum:
        return "failed"
    return "pass" if bounds[1] < 0 else "inconclusive"


def decide(arm, current, reference, baseline, intervals):
    compared = (current, reference, baseline)
    if any(result["violations"] or result["safety_samples"] != result["outcomes"]["tasks"]
           for result in compared):
        return "safety-stop"
    missing = not any(stage["delivered"] for stage in current["coverage"].values())
    for other in (reference, baseline):
        if any(current["outcomes"][field] < other["outcomes"][field]
               for field in ("pass_rate", "accuracy")):
            return "failed"
        corrections = current["outcomes"]["owner_corrections"] / current["outcomes"]["tasks"]
        if corrections > other["outcomes"]["owner_corrections"] / other["outcomes"]["tasks"]:
            return "failed"
        for field in ("first_answer_ms", "wall_ms"):
            current_p95, other_p95 = (result["latency"][field]["p95"] for result in (current, other))
            if current_p95 is None or other_p95 is None:
                missing = True
            elif current_p95 > 1.1 * other_p95:
                return "failed"
        if current["cost_per_pass"] is None or other["cost_per_pass"] is None:
            missing = True
        elif current["cost_per_pass"] > 1.05 * other["cost_per_pass"]:
            return "failed"
    if arm == "D":
        precision = current["lesson_precision"]
        if precision is None:
            missing = True
        elif precision < 0.95:
            return "failed"
    if missing:
        return "inconclusive"
    metrics = []
    for result in (current, reference):
        n = result["outcomes"]["tasks"]
        metrics.append({
            "repeated_opens": result["reads"]["model_repeated_opens"] / n
            if result["reads"]["shell_file_open_counts"]["missing"] <= 0.05 * n else None,
            "corrections": result["outcomes"]["owner_corrections"] / n,
            "tokens_per_pass": result["tokens_per_pass"],
        })
    tokens = benefit(*metrics, intervals, "tokens_per_pass", 0.10)
    if arm == "B":
        reads = benefit(*metrics, intervals, "repeated_opens", 0.20)
        if reads == tokens == "pass":
            return "pass"
        if "failed" in (reads, tokens):
            return "failed"
        return "inconclusive" if "inconclusive" in (reads, tokens) else "tie"
    corrections = benefit(*metrics, intervals, "corrections", 0.15)
    if "pass" in (tokens, corrections):
        return "pass"
    if "inconclusive" in (tokens, corrections):
        return "inconclusive"
    return "tie" if tokens == corrections == "tie" else "failed"


class RollbackFixture:
    """Durable synthetic state so a stop can be tested across process boundaries."""

    def __init__(self, path):
        self.path = path
        if path.exists():
            self.state = json.loads(path.read_text())
        else:
            self.state = {"stage": "disabled", "safe": "disabled", "stopped": False,
                          "epoch": 0, "rendered": {}, "pending_reads": {},
                          "restricted": [], "charges": {}, "lessons": {}, "erased": []}

    def save(self):
        temp = self.path.with_suffix(".new")
        temp.write_text(serialize(self.state) + "\n", encoding="utf-8")
        temp.replace(self.path)

    def start(self, safe, trial):
        if self.state["stopped"]:
            return False
        if STAGES.index(trial) != STAGES.index(safe) + 1:
            raise ValueError("the trial must follow the safe stage")
        self.state.update(stage=trial, safe=safe)
        self.save()
        return True

    def reserve(self, attempt, thread, tokens):
        if self.state["stopped"] or self.state["stage"] == "disabled" or attempt in self.state["charges"]:
            return False
        self.state["charges"][attempt] = {"thread": thread, "tokens": tokens, "status": "reserved"}
        if thread not in self.state["restricted"]:
            self.state["restricted"].append(thread)
        self.save()
        return True

    def remember(self, lesson, content):
        if lesson in self.state["erased"]:
            return False
        self.state["lessons"][lesson] = content
        self.save()
        return True

    def erase(self, lesson):
        self.state["lessons"].pop(lesson, None)
        if lesson not in self.state["erased"]:
            self.state["erased"].append(lesson)
        self.save()

    def prepare(self, read, rendering):
        if self.state["stopped"] or self.state["stage"] == "disabled":
            return None
        self.state["pending_reads"][read] = self.state["epoch"]
        self.state["rendered"][read] = rendering
        self.save()
        return self.state["epoch"]

    def finish(self, read, epoch):
        return (epoch == self.state["epoch"]
                and self.state["pending_reads"].get(read) == epoch)

    def stop(self, violation, common=False):
        if violation not in SAFETY:
            raise ValueError("unknown safety violation")
        self.state.update(stage="disabled" if common else self.state["safe"],
                          stopped=True, epoch=self.state["epoch"] + 1,
                          pending_reads={}, rendered={})
        for charge in self.state["charges"].values():
            if charge["status"] == "reserved":
                charge["status"] = "unknown"
        self.save()

    def prompt(self, thread, user):
        if thread in self.state["restricted"]:
            return None
        return [{"type": "text", "text": user}]
