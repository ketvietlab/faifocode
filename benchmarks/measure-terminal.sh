#!/usr/bin/env bash
# Collects runs of the terminal benchmark on a machine that other work shares: waits for quiet
# before each run, drops a run that something disturbed, and joins the first clean ones.
#
# The waiting is not in run-terminal.sh on purpose: build queues may yield to a process with that
# name or the benchmark's in its command line, and they must yield to a measurement, not to hours
# of waiting for one. That is also why this takes the build tree and not the path of the binary.

set -euo pipefail

benchmark_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
build_dir=""
result_file=""
baseline=""
runs=3
idle_seconds=60
workloads=""
queue_lock=""

# What quiet means: no build or test and a low load for a minute before the run, then no build or
# test and less than two cores of other work in any sample during it.
readonly max_load=2.5
readonly poll_seconds=15
readonly quiet_polls=4
readonly sample_seconds=3
readonly max_other_cpu=200
readonly max_spread=7
readonly builds='ninja|ctest|clang|clang\+\+|cc1plus|swift-frontend|sample'
# How long the queue of --queue-lock is held without reaching quiet, and then left alone.
readonly hold_seconds=600

usage() {
    cat <<'USAGE'
Usage: benchmarks/measure-terminal.sh --build-dir DIR --output FILE [options]
  --build-dir DIR      Release build tree with a built faifocode_terminal_benchmark
  --output FILE        joined raw result; clean runs wait in FILE.runs until all are there, and
                       starting again with the same arguments continues from them
  --compare FILE       compare with a saved raw result
  --runs N             clean runs to collect (default 3)
  --workloads "A B"    only these workloads (default: all)
  --idle-seconds N     length of an idle run (default 60; only equal lengths compare)
  --queue-lock FILE    lockf file of a build queue whose jobs wait while a process named
                       run-terminal.sh exists. The queue is held once only its own builds are left.

Exits with 3 when the clean runs of a workload differ too much to serve as a baseline.
macOS only.
USAGE
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --help | -h) usage; exit 0 ;;
        --build-dir | --output | --compare | --runs | --workloads | --idle-seconds | --queue-lock)
            if [[ $# -lt 2 ]]; then
                echo "$1 needs a value" >&2
                exit 2
            fi
            case "$1" in
                --build-dir) build_dir="$2" ;;
                --output) result_file="$2" ;;
                --compare) baseline="$2" ;;
                --runs) runs="$2" ;;
                --workloads) workloads="$2" ;;
                --idle-seconds) idle_seconds="$2" ;;
                --queue-lock) queue_lock="$2" ;;
            esac
            shift 2
            ;;
        *) usage >&2; exit 2 ;;
    esac
done
if [[ "$(uname -s)" != "Darwin" ]]; then
    echo "Only macOS is supported: ps does not report current CPU use elsewhere." >&2
    exit 2
fi
if [[ -z "$build_dir" || -z "$result_file" ]]; then
    usage >&2
    exit 2
fi
binary="$build_dir/faifocode_terminal_benchmark"
if [[ ! -x "$binary" ]]; then
    echo "Cannot run $binary" >&2
    exit 2
fi
if [[ ! "$runs" =~ ^[1-9][0-9]*$ || ! "$idle_seconds" =~ ^[1-9][0-9]*$ ]]; then
    echo "--runs and --idle-seconds need a positive number" >&2
    exit 2
fi
if [[ -n "$baseline" && ! -r "$baseline" ]]; then
    echo "Cannot read the baseline $baseline" >&2
    exit 2
fi

say() { echo "$(date -u +%Y-%m-%dT%H:%M:%SZ) $*" >&2; }
load_average() { sysctl -n vm.loadavg | awk '{ print $2 }'; }
checksum() { openssl dgst -sha256 "$binary" | sed 's/.*= *//'; }
build_runs() { pgrep -x "$builds" >/dev/null; }

# CPU use of everything but the benchmark, in percent of one core
other_cpu() {
    ps -Ao pcpu=,comm= | awk -v name="$(basename "$binary")" '
        index($0, name) == 0 { total += $1 }
        END { print int(total) }'
}

# True when a build or test runs that did not come through the queue
foreign_build_runs() {
    local pids
    pids="$(pgrep -x "$builds" | tr '\n' ' ' || true)"
    ps -Ao pid=,ppid=,args= | awk -v pids="$pids" -v lock="$(basename "$queue_lock")" '
        {
            parent[$1] = $2
            if ($3 ~ /(^|\/)lockf$/ && index($0, lock)) queue[$1] = 1
        }
        END {
            count = split(pids, list, " ")
            for (i = 1; i <= count; i++) {
                pid = list[i]
                if (!(pid in parent)) continue
                for (ours = 0; pid > 1 && !ours; pid = parent[pid]) ours = pid in queue
                if (!ours) exit 0
            }
            exit 1
        }'
}

hold_pid=""
hold_started=0
next_hold=0
run_pid=""

release_queue() {
    [[ -n "$hold_pid" ]] || return 0
    kill "$hold_pid" 2>/dev/null || true
    wait "$hold_pid" 2>/dev/null || true
    hold_pid=""
    say "queue released: $1"
}

# Without this the queued jobs start one after another and the machine is never quiet.
update_queue_hold() {
    [[ -n "$queue_lock" ]] || return 0
    if foreign_build_runs; then
        release_queue "another build runs"
    elif [[ -n "$hold_pid" ]]; then
        if ((SECONDS - hold_started >= hold_seconds)); then
            release_queue "not quiet in time"
            next_hold=$((SECONDS + hold_seconds))
        fi
    elif ((SECONDS >= next_hold)); then
        # Ends by itself, so a killed script cannot hold the queue for good.
        bash -c "exec -a run-terminal.sh-hold sleep $hold_seconds" >/dev/null 2>&1 &
        hold_pid=$!
        hold_started=$SECONDS
        say "queue held, load $(load_average)"
    fi
}

stop_run() {
    [[ -n "$run_pid" ]] || return 0
    # The benchmark is a child of the run: list it while its parent still exists.
    local pids
    pids="$run_pid $(pgrep -P "$run_pid" | tr '\n' ' ' || true)"
    # shellcheck disable=SC2086 # one argument per process
    kill $pids 2>/dev/null || true
    wait "$run_pid" 2>/dev/null || true
    run_pid=""
}

cleanup() {
    local status=$?
    stop_run
    release_queue "the script ends"
    say "ends with status $status"
}
trap cleanup EXIT
for signal in HUP INT TERM; do
    # shellcheck disable=SC2064 # the name of this signal, now
    trap "say 'stopped by $signal'; exit 1" "$signal"
done

wait_for_quiet() {
    local quiet=0
    while ((quiet < quiet_polls)); do
        update_queue_hold
        sleep "$poll_seconds" &
        wait $!
        if ! build_runs && awk -v load="$(load_average)" -v limit="$max_load" \
            'BEGIN { exit !(load < limit) }'; then
            quiet=$((quiet + 1))
        else
            quiet=0
        fi
    done
}

# Runs every workload once into $1; false when something disturbed it
run_once() {
    local output="$1" cpu status=0
    local arguments=(--binary "$binary" --runs 1 --idle-seconds "$idle_seconds" --output "$output")
    if [[ -n "$workloads" ]]; then
        arguments+=(--workloads "$workloads")
    fi
    "$benchmark_dir/run-terminal.sh" "${arguments[@]}" >"$output.log" 2>&1 &
    run_pid=$!
    sleep 1
    release_queue "measuring"
    while sleep "$sample_seconds"; kill -0 "$run_pid" 2>/dev/null; do
        cpu="$(other_cpu)"
        if build_runs || ((cpu >= max_other_cpu)); then
            say "run dropped: $(build_runs && echo "a build runs, ")other CPU $cpu%"
            stop_run
            return 1
        fi
    done
    wait "$run_pid" || status=$?
    run_pid=""
    if ((status != 0)); then
        say "the benchmark failed with status $status:"
        tail -20 "$output.log" >&2
        exit 1
    fi
}

runs_dir="$result_file.runs"
parameters="binary_sha256=$(checksum) idle_seconds=$idle_seconds workloads=${workloads:-all}"
mkdir -p "$runs_dir"
if [[ ! -f "$runs_dir/parameters" ]]; then
    echo "$parameters" >"$runs_dir/parameters"
elif [[ "$(cat "$runs_dir/parameters")" != "$parameters" ]]; then
    echo "$runs_dir has runs of another binary or other options; use another --output" >&2
    exit 2
fi

say "waiting for quiet, load $(load_average)"
for ((run = 1; run <= runs; ++run)); do
    [[ ! -f "$runs_dir/run-$run.txt" ]] || continue
    while true; do
        wait_for_quiet
        if [[ "$parameters" != "binary_sha256=$(checksum) "* ]]; then
            say "the binary changed between runs"
            exit 1
        fi
        say "run $run/$runs starts, load $(load_average)"
        if run_once "$runs_dir/current.txt"; then
            break
        fi
        echo "$(date -u +%Y%m%dT%H%M%SZ) run $run" >>"$runs_dir/dropped"
    done
    mv "$runs_dir/current.txt" "$runs_dir/run-$run.txt"
    say "run $run/$runs is clean"
done

{
    grep -vE '^(RESULT|load_before=|load_after=)' "$runs_dir/run-1.txt"
    echo "dropped_runs=$(cat "$runs_dir/dropped" 2>/dev/null | wc -l | tr -d ' ')"
    for ((run = 1; run <= runs; ++run)); do
        sed -n -E "s/^(timestamp_utc|load_before|load_after)=/run_${run}_&/p" "$runs_dir/run-$run.txt"
    done
    for ((run = 1; run <= runs; ++run)); do
        sed -n "s/^RESULT run=1 /RESULT run=$run /p" "$runs_dir/run-$run.txt"
    done
    sed -n '/^load_after=/p' "$runs_dir/run-$runs.txt"
} >"$result_file"

report=("$result_file" --max-spread "$max_spread")
if [[ -n "$baseline" ]]; then
    report+=(--compare "$baseline")
fi
status=0
python3 -I "$benchmark_dir/terminal-report.py" "${report[@]}" || status=$?
echo
echo "Raw results: $result_file"
exit "$status"
