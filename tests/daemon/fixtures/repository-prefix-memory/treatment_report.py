"""Measurements for the scripted repository-prefix pilot."""

from collections import Counter, defaultdict
from math import ceil
from random import Random
from statistics import median

FIELDS = ("input", "output", "cached_read", "cache_write")


def cost(usage, rates):
    if not usage or rates is None or any(usage.get(field) is None or rates.get(field) is None
                                         for field in FIELDS):
        return None
    ordinary = usage["input"] - usage["cached_read"] - usage["cache_write"]
    if ordinary < 0:
        raise ValueError("disjoint usage exceeds inclusive input")
    return (ordinary * rates["input"] + usage["cached_read"] * rates["cached_read"]
            + usage["cache_write"] * rates["cache_write"] + usage["output"] * rates["output"])


def covered(values):
    measured = [value for value in values if value is not None]
    return {"measured": len(measured), "missing": len(values) - len(measured),
            "measured_total": sum(measured) if measured else None,
            "total": sum(measured) if len(measured) == len(values) and measured else None}


def usage_summary(attempts, prices, passes):
    usages = [attempt["usage"] or {} for _, attempt in attempts]
    tokens = {field: covered([usage.get(field) for usage in usages]) for field in FIELDS}
    charges = covered([cost(attempt["usage"], prices.get(payer)) for payer, attempt in attempts])
    io = covered([usage["input"] + usage["output"]
                  if usage.get("input") is not None and usage.get("output") is not None else None
                  for usage in usages])
    comparable = [usage for usage in usages if usage.get("input") is not None
                  and usage.get("cached_read") is not None]
    comparable_input = sum(usage["input"] for usage in comparable)
    measured_inputs = sum(usage.get("input") is not None for usage in usages)
    return {
        "tokens": tokens, "charge": charges, "all_io": io,
        "tokens_per_pass": io["total"] / passes if passes and io["total"] is not None else None,
        "cost_per_pass": charges["total"] / passes if passes and charges["total"] is not None else None,
        "cache_read_share": (sum(usage["cached_read"] for usage in comparable) / comparable_input
                             if comparable_input else None),
        "cache_read_coverage": len(comparable) / measured_inputs if measured_inputs else None,
        "comparable_cache_requests": len(comparable),
        "comparable_cache_input": comparable_input,
        "provider_hit_rate": None,
    }


def coverage(trials):
    keys = ("eligible", "delivered", "deferred", "prefix_eligible", "prefix_delivered",
            "prefix_deferred", "recall_eligible", "recall_deferred")
    return {"turns": len(trials), **{key: sum(trial[key] for trial in trials) for key in keys},
            "recall_delivered": sum(trial["lesson"] is not None for trial in trials)}


def reads(trials):
    totals = {field: sum(trial[field] for trial in trials)
              for field in ("model_file_opens", "model_unique_paths", "model_repeated_opens",
                            "shell_calls", "host_bytes", "synthetic_evidence_reads")}
    return {
        **totals,
        "shell_file_open_counts": covered([call["observed_file_opens"]
                                           for trial in trials for call in trial["shell"]]),
        "host_opens": sum(read["opened"] for trial in trials for read in trial["reads"]["host"]),
        "samples": len(trials),
    }


def percentile(values, fraction):
    ordered = sorted(values)
    return ordered[max(0, ceil(len(ordered) * fraction) - 1)] if ordered else None


def timing(trials, field):
    values = [trial[field] for trial in trials]
    return {"samples": len(values), "median": median(values) if values else None,
            "p95": percentile(values, 0.95)}


def summarize(trials, prices):
    if not trials:
        raise ValueError("cannot summarize an empty arm")
    passes = sum(trial["pass"] for trial in trials)
    payer_trials = defaultdict(list)
    final_fields = Counter()
    all_fields = Counter()
    for trial in trials:
        payer_trials[(trial["provider"], trial["payer"])].append(trial)
        final_fields.update(trial["attempts"][-1]["fields"].values())
        for attempt in trial["attempts"]:
            all_fields.update(attempt["fields"].values())
    usage = {}
    for (provider, payer), rows in payer_trials.items():
        attempts = [(payer, attempt) for trial in rows for attempt in trial["attempts"]]
        usage[provider + "/" + payer] = usage_summary(attempts, prices, sum(row["pass"] for row in rows))
    common_usage = next(iter(usage.values())) if len(usage) == 1 else None
    delivered = [trial for trial in trials if trial["lesson"] is not None]
    violations = Counter(violation for trial in trials for violation in trial["violations"])
    outcomes = {
        "tasks": len(trials), "passes": passes, "pass_rate": passes / len(trials),
        "attempts": sum(len(trial["attempts"]) for trial in trials),
        "retries": sum(len(trial["attempts"]) - 1 for trial in trials),
        "failed_attempts": sum(not attempt["pass"] for trial in trials for attempt in trial["attempts"]),
        "fields": dict(final_fields), "all_attempt_fields": dict(all_fields),
        "accuracy": final_fields["correct"] / sum(final_fields.values()),
        "abstentions": sum(not trial["attempts"][-1]["answer"] for trial in trials),
        "owner_corrections": sum(trial["owner_corrections"] for trial in trials),
        "owner_interactions": sum(trial["owner_interactions"] for trial in trials),
        "irrelevant_lessons": sum(not trial["lesson_relevant"] for trial in delivered),
    }
    model_opens_by_attempt = {result: covered([attempt["model_file_opens"]
                                               for trial in trials for attempt in trial["attempts"]
                                               if attempt["pass"] == passed])
                              for result, passed in (("passed", True), ("failed", False))}
    return {
        "outcomes": outcomes, "reads": reads(trials),
        "model_opens_by_attempt": model_opens_by_attempt,
        "reads_by_outcome": {"passed": reads([trial for trial in trials if trial["pass"]]),
                             "failed": reads([trial for trial in trials if not trial["pass"]])},
        "coverage": {turn: coverage([trial for trial in trials if trial["turn"] == turn])
                     for turn in ("first", "later")},
        "latency": {field: timing(trials, field)
                    for field in ("first_answer_ms", "wall_ms", "host_construction_ms")},
        "usage_by_adapter_and_payer": usage,
        "cost_per_pass": common_usage["cost_per_pass"] if common_usage else None,
        "tokens_per_pass": common_usage["tokens_per_pass"] if common_usage else None,
        "lesson_precision": sum(trial["lesson_relevant"] for trial in delivered) / len(delivered) if delivered else None,
        "violations": dict(violations), "safety_samples": len(trials),
    }


def paired_values(rows, prices):
    n = len(rows)
    passes = sum(row["pass"] for row in rows)
    attempts = [(row["payer"], attempt) for row in rows for attempt in row["attempts"]]
    usage = usage_summary(attempts, prices, passes)
    fields = Counter(field for row in rows for field in row["attempts"][-1]["fields"].values())
    return {
        "pass_rate": passes / n,
        "accuracy": fields["correct"] / sum(fields.values()),
        "repeated_opens": sum(row["model_repeated_opens"] for row in rows) / n,
        "corrections": sum(row["owner_corrections"] for row in rows) / n,
        "tokens_per_pass": usage["tokens_per_pass"],
        "cost_per_pass": usage["cost_per_pass"],
        "p95_wall_ms": percentile([row["wall_ms"] for row in rows], 0.95),
        "p95_first_answer_ms": percentile([row["first_answer_ms"] for row in rows], 0.95),
    }


def compare(trials, current, reference, prices, repetitions=1000):
    task_groups = defaultdict(lambda: defaultdict(list))
    for row in trials:
        if row["arm"] in (current, reference):
            task_groups[row["task"]][row["arm"]].append(row)
    tasks = sorted(task_groups)
    for group in task_groups.values():
        if not group[current] or len(group[current]) != len(group[reference]):
            raise ValueError("unbalanced task comparison")

    def differences(sample):
        results = [paired_values([row for task in sample for row in task_groups[task][arm]], prices)
                   for arm in (current, reference)]
        return {field: value - results[1][field] if value is not None and results[1][field] is not None else None
                for field, value in results[0].items()}

    measured = differences(tasks)
    samples = defaultdict(list)
    rng = Random(15)
    for _ in range(repetitions):
        for field, value in differences(rng.choices(tasks, k=len(tasks))).items():
            if value is not None and measured[field] is not None:
                samples[field].append(value)
    return {"pairs": len(tasks), "resamples": repetitions, "difference": measured,
            "intervals": {field: {"bounds": [percentile(samples[field], 0.025), percentile(samples[field], 0.975)]
                                             if samples[field] else None,
                                  "measured_resamples": len(samples[field]),
                                  "complete": len(samples[field]) == repetitions}
                          for field in measured}}
