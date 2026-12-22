#!/usr/bin/env python3
"""Prints the medians of a raw result of run-terminal.sh, optionally against a saved one."""

import argparse
import statistics
import sys

# The CPU gate of epic #599: this much more CPU time on any workload stops the work.
GATE_PERCENT = 15.0
METRICS = ("cpu_ms", "user_ms", "system_ms", "wall_ms", "wakeups", "minstr")
# Differences here mean the two results did not measure the same thing.
SAME_SETUP = ("hardware", "os", "qt", "build_type", "idle_seconds")
SAME_WORK = ("operations", "rows", "columns", "history")


def load(path):
    setup, samples = {}, {}
    with open(path, encoding="utf-8") as lines:
        for line in lines:
            line = line.strip()
            if line.startswith("RESULT "):
                fields = dict(field.split("=", 1) for field in line.split()[1:])
                samples.setdefault(fields["workload"], []).append(fields)
            elif "=" in line and not line.startswith("#"):
                key, value = line.split("=", 1)
                setup[key] = value
    if not samples:
        sys.exit(f"{path}: no RESULT lines")
    medians = {}
    for workload, runs in samples.items():
        medians[workload] = {
            metric: statistics.median(float(run[metric]) for run in runs) for metric in METRICS
        }
        cpu = [float(run["cpu_ms"]) for run in runs]
        medians[workload]["spread"] = change(max(cpu), min(cpu))
        medians[workload]["runs"] = len(runs)
    return setup, samples, medians


def change(new, old):
    return (new - old) / old * 100 if old else (0.0 if not new else float("inf"))


def table(header, rows):
    print("| " + " | ".join(header) + " |")
    print("| --- |" + " ---: |" * (len(header) - 1))
    for row in rows:
        print("| " + " | ".join(row) + " |")


def print_result(setup, medians):
    runs = sorted({values["runs"] for values in medians.values()})
    print(f"Commit {setup.get('commit')}, {setup.get('build_type')}, {setup.get('hardware')}, "
          f"{setup.get('os')}, Qt {setup.get('qt')}; median of "
          f"{'/'.join(str(count) for count in runs)} runs")
    print()
    table(
        ("Workload", "CPU ms", "User ms", "System ms", "Wall ms", "Wakeups", "M instr.",
         "CPU spread"),
        [(workload, f"{v['cpu_ms']:.1f}", f"{v['user_ms']:.1f}", f"{v['system_ms']:.1f}",
          f"{v['wall_ms']:.1f}", f"{v['wakeups']:.0f}", f"{v['minstr']:.0f}",
          f"{v['spread']:.1f}%") for workload, v in medians.items()],
    )


def print_comparison(new, old):
    new_setup, new_samples, new_medians = new
    old_setup, old_samples, old_medians = old
    print()
    print(f"Change against {old_setup.get('commit')}:")
    print()
    rows, over = [], []
    for workload, values in new_medians.items():
        before = old_medians.get(workload)
        if before is None:
            rows.append((workload, "-", f"{values['cpu_ms']:.1f}", "new", "", "", "", ""))
            continue
        cpu = change(values["cpu_ms"], before["cpu_ms"])
        wakeups = change(values["wakeups"], before["wakeups"])
        marks = []
        if cpu >= GATE_PERCENT:
            marks.append("CPU over gate")
        # An idle terminal must not gain sustained work, which a new timer shows here first.
        if workload.startswith("idle") and wakeups >= GATE_PERCENT:
            marks.append("more idle wakeups")
        if marks:
            over.append(workload)
        rows.append((workload, f"{before['cpu_ms']:.1f}", f"{values['cpu_ms']:.1f}",
                     f"{cpu:+.1f}%", f"{change(values['wall_ms'], before['wall_ms']):+.1f}%",
                     f"{wakeups:+.1f}%", f"{change(values['minstr'], before['minstr']):+.1f}%",
                     "**" + ", ".join(marks) + "**" if marks else ""))
    table(("Workload", "Before CPU ms", "After CPU ms", "CPU", "Wall", "Wakeups", "Instr.",
           "Gate"), rows)
    print()

    for key in SAME_SETUP:
        if new_setup.get(key) != old_setup.get(key):
            print(f"WARNING: {key} differs ({old_setup.get(key)} before, {new_setup.get(key)} "
                  "now); the numbers do not compare.")
    for workload in new_medians:
        if workload in old_samples:
            differing = [key for key in SAME_WORK
                         if new_samples[workload][0][key] != old_samples[workload][0][key]]
            if differing:
                print(f"WARNING: {workload} did different work ({', '.join(differing)}).")
    for workload in old_medians:
        if workload not in new_medians:
            print(f"Not run: {workload}")
    if over:
        print(f"OVER THE GATE ({GATE_PERCENT:.0f}%): {', '.join(over)}. Stop and ask the owner "
              "before continuing (epic #599).")
    else:
        print(f"No measured workload is over the gate ({GATE_PERCENT:.0f}%).")


def spread_exceeds(medians, limit):
    wide = [f"{workload} {values['spread']:.1f}%" for workload, values in medians.items()
            if values["spread"] > limit]
    print()
    if wide:
        print(f"RUNS TOO FAR APART (over {limit:g}% CPU): {', '.join(wide)}. The gate cannot tell "
              "a change of that size from noise; do not use this as a baseline.")
    else:
        print(f"The runs of every workload are within {limit:g}% CPU of each other.")
    return bool(wide)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("result")
    parser.add_argument("--compare", metavar="BASELINE")
    parser.add_argument("--max-spread", metavar="PERCENT", type=float,
                        help="exit with 3 when the slowest run of a workload used this much more "
                             "CPU time than its fastest")
    arguments = parser.parse_args()
    result = load(arguments.result)
    print_result(result[0], result[2])
    if arguments.compare:
        print_comparison(result, load(arguments.compare))
    if arguments.max_spread is not None and spread_exceeds(result[2], arguments.max_spread):
        sys.exit(3)


if __name__ == "__main__":
    main()
