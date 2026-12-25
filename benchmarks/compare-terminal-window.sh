#!/usr/bin/env bash
# Measures ten FaifoTerm tabs in a Git repository at two commits, and the same window without its
# questions to Git. The window workloads are not in the repository: they come from a patch.

set -euo pipefail

benchmark_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repository_dir="$(cd "$benchmark_dir/.." && pwd)"
before=""
after=""
patch_file=""
work_dir=""
measure_lock=""
jobs=4

readonly main_workloads="window-10-git window-10-git-commands window-10-noask window-10-noask-commands"
readonly large_workloads="window-10-git20k window-10-git20k-commands window-10-noask20k-commands"
readonly full_workloads="window-10-resume-idle"

usage() {
    cat <<'USAGE'
Usage: benchmarks/compare-terminal-window.sh build|check|measure --work-dir DIR [options]
  build    check out and build both commits with the patch, in Release
  check    run every workload once for a few seconds and see that Git was asked, or was not
  measure  collect three clean runs of each set with measure-terminal.sh; starting again continues

  --work-dir DIR       holds the checkouts, the builds and the results; outside the repository
  --before COMMIT      build: the commit before the change
  --after COMMIT       build: the commit with the change
  --patch FILE         build: the patch with the window workloads
  --jobs N             build: parallel compiler processes (default 4)
  --measure-lock FILE  measure: lockf file that keeps two measurements from running together

QT_ROOT must point to a Qt 6 installation for a build. macOS only.
USAGE
}

fail() {
    echo "$1" >&2
    exit "${2:-1}"
}
say() { echo "$(date -u +%Y-%m-%dT%H:%M:%SZ) $*" >&2; }

command="${1:-}"
case "$command" in
    --help | -h) usage; exit 0 ;;
    build | check | measure) shift ;;
    *) usage >&2; exit 2 ;;
esac
while [[ $# -gt 0 ]]; do
    case "$1" in
        --help | -h) usage; exit 0 ;;
        --work-dir | --before | --after | --patch | --jobs | --measure-lock)
            [[ $# -ge 2 ]] || fail "$1 needs a value" 2
            case "$1" in
                --work-dir) work_dir="$2" ;;
                --before) before="$2" ;;
                --after) after="$2" ;;
                --patch) patch_file="$2" ;;
                --jobs) jobs="$2" ;;
                --measure-lock) measure_lock="$2" ;;
            esac
            shift 2
            ;;
        *) usage >&2; exit 2 ;;
    esac
done
[[ "$(uname -s)" == "Darwin" ]] || fail "Only macOS is supported." 2
[[ -n "$work_dir" ]] || fail "--work-dir is needed" 2
[[ "$jobs" =~ ^[1-9][0-9]*$ ]] || fail "--jobs needs a positive number" 2

build_commit() {
    local item="$work_dir/$1" commit="$2"
    say "build $1, $commit"
    if [[ ! -d "$item/src" ]]; then
        git -C "$repository_dir" worktree add -q --detach "$item/src" "$commit"
        git -C "$item/src" apply "$patch_file"
    elif [[ "$(git -C "$item/src" rev-parse HEAD)" != "$commit" ]]; then
        fail "$item/src is another commit; use another --work-dir"
    fi
    cmake -S "$item/src" -B "$item/build" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_PREFIX_PATH="$QT_ROOT" \
        -DFAIFOCODE_BUILD_TESTS=OFF \
        -DFAIFOCODE_BUILD_BENCHMARKS=ON
    cmake --build "$item/build" --target faifocode_terminal_window_benchmark --parallel "$jobs"
    # measure-terminal.sh looks for this name, beside the cache that names the checkout.
    mkdir -p "$item/bin"
    cp "$item/build/faifocode_terminal_window_benchmark" "$item/bin/faifocode_terminal_benchmark"
    cp "$item/build/CMakeCache.txt" "$item/bin/CMakeCache.txt"
}

check_workload() {
    local item="$work_dir/$1" workload="$2" output processes
    output="$item/check-$workload.txt"
    say "check $1 $workload"
    QT_QPA_PLATFORM=offscreen "$item/bin/faifocode_terminal_benchmark" --workload "$workload" \
        --idle-seconds 21 --capture "$item/$workload.png" >"$output" 2>&1 ||
        fail "$workload failed: $output"
    processes="$(sed -n 's/^RESULT .* git_processes=\([0-9]*\).*/\1/p' "$output")"
    [[ -n "$processes" ]] || fail "$workload has no result: $output"
    case "$workload" in
        *-noask*)
            ((processes == 0)) || fail "$workload asked Git: $output"
            ;;
        *-git*)
            grep -q 'visible tab: .*bench-branch' "$output" || fail "no branch on the tab: $output"
            [[ "$workload" != *-commands ]] || ((processes > 0)) ||
                fail "$workload did not ask Git: $output"
            ;;
    esac
}

check_commit() {
    local workload
    for workload in $main_workloads $large_workloads $full_workloads; do
        check_workload "$1" "$workload"
    done
}

measure_set() {
    local item="$work_dir/$1" set="$2" workloads="$3" status=0
    local arguments=("$benchmark_dir/measure-terminal.sh" --build-dir "$item/bin"
        --output "$item/$set.txt" --workloads "$workloads")
    [[ ! -e "$item/$set.txt" ]] || return 0
    if [[ -n "$measure_lock" ]]; then
        arguments=(/usr/bin/lockf -k "$measure_lock" "${arguments[@]}")
    fi
    say "measure $1 $set"
    "${arguments[@]}" >"$item/$set.log" 2>&1 </dev/null || status=$?
    # 3: the runs are complete, and differ more than a baseline may
    case "$status" in
        0) say "measured $1 $set" ;;
        3) say "measured $1 $set, but its runs differ too much: $item/$set.log" ;;
        *) fail "measuring $1 $set ended with status $status: $item/$set.log" ;;
    esac
}

case "$command" in
    build)
        [[ -n "$before" && -n "$after" ]] || fail "--before and --after are needed" 2
        [[ -r "$patch_file" ]] || fail "--patch needs a readable file" 2
        [[ -n "${QT_ROOT:-}" ]] || fail "QT_ROOT must point to a Qt 6 installation." 2
        before="$(git -C "$repository_dir" rev-parse --verify "$before^{commit}")"
        after="$(git -C "$repository_dir" rev-parse --verify "$after^{commit}")"
        patch_file="$(cd "$(dirname "$patch_file")" && pwd)/$(basename "$patch_file")"
        mkdir -p "$work_dir"
        work_dir="$(cd "$work_dir" && pwd)"
        build_commit before "$before"
        build_commit after "$after"
        ;;
    check)
        # Both commits at once: these times are not results.
        check_commit before &
        before_pid=$!
        check_commit after &
        after_pid=$!
        status=0
        wait "$before_pid" || status=1
        wait "$after_pid" || status=1
        ((status == 0)) || exit "$status"
        ;;
    measure)
        # The question that matters first; the rest can wait for a longer quiet time.
        measure_set before git "$main_workloads"
        measure_set after git "$main_workloads"
        measure_set after full "$full_workloads"
        measure_set before git20k "$large_workloads"
        measure_set after git20k "$large_workloads"
        ;;
esac
say "$command is done"
