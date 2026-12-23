#!/usr/bin/env bash
# Builds and runs the terminal benchmark, saves the raw results and prints one table.
# With --compare it also prints the change against a saved result (the CPU gate of epic #599).

set -euo pipefail

benchmark_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repository_dir="$(cd "$benchmark_dir/.." && pwd)"
build_dir="$repository_dir/build/benchmark"
binary=""
runs=3
idle_seconds=60
result_file=""
baseline=""
workloads=""

usage() {
    cat <<'USAGE'
Usage: benchmarks/run-terminal.sh [options]
  --compare FILE       compare with a saved raw result
  --output FILE        raw result (default: build directory, terminal-<time>-<commit>.txt)
  --runs N             runs of every workload (default 3)
  --workloads "A B"    only these workloads (default: all)
  --idle-seconds N     length of an idle run (default 60; only equal lengths compare)
  --build-dir DIR      build tree (default build/benchmark, configured as Release if missing)
  --binary FILE        measure this benchmark in its build tree as it is, without building

Compare two saved results without running anything:
  python3 -I benchmarks/terminal-report.py RESULT --compare BASELINE

On a machine that others use, benchmarks/measure-terminal.sh waits for quiet before each run.
USAGE
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --help | -h) usage; exit 0 ;;
        --compare | --output | --runs | --workloads | --idle-seconds | --build-dir | --binary)
            if [[ $# -lt 2 ]]; then
                echo "$1 needs a value" >&2
                exit 2
            fi
            case "$1" in
                --compare) baseline="$2" ;;
                --output) result_file="$2" ;;
                --runs) runs="$2" ;;
                --workloads) workloads="$2" ;;
                --idle-seconds) idle_seconds="$2" ;;
                --build-dir) build_dir="$2" ;;
                --binary) binary="$2" ;;
            esac
            shift 2
            ;;
        *) usage >&2; exit 2 ;;
    esac
done
if [[ ! "$runs" =~ ^[1-9][0-9]*$ || ! "$idle_seconds" =~ ^[1-9][0-9]*$ ]]; then
    echo "--runs and --idle-seconds need a positive number" >&2
    exit 2
fi
if [[ -n "$baseline" && ! -r "$baseline" ]]; then
    echo "Cannot read the baseline $baseline" >&2
    exit 2
fi

if [[ -n "$binary" ]]; then
    if [[ ! -x "$binary" || ! -f "$(dirname "$binary")/CMakeCache.txt" ]]; then
        echo "$binary is not an executable at the top of a build tree" >&2
        exit 2
    fi
    build_dir="$(cd "$(dirname "$binary")" && pwd)"
    binary="$build_dir/$(basename "$binary")"
    # The commit that is recorded is the one checked out where the binary was built.
    repository_dir="$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$build_dir/CMakeCache.txt")"
elif [[ ! -f "$build_dir/CMakeCache.txt" ]]; then
    if [[ -z "${QT_ROOT:-}" ]]; then
        if ! command -v brew >/dev/null 2>&1; then
            echo "QT_ROOT must point to a Qt 6 installation." >&2
            exit 2
        fi
        QT_ROOT="$(brew --prefix qt)"
        export QT_ROOT
    fi
    cmake -S "$repository_dir" -B "$build_dir" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_PREFIX_PATH="$QT_ROOT" \
        -DFAIFOCODE_BUILD_TESTS=OFF \
        -DFAIFOCODE_BUILD_BENCHMARKS=ON
fi
if ! grep -q '^CMAKE_BUILD_TYPE:STRING=Release$' "$build_dir/CMakeCache.txt"; then
    echo "$build_dir is not a Release build" >&2
    exit 2
fi
if [[ -z "$binary" ]]; then
    cmake --build "$build_dir" --target faifocode_terminal_benchmark --parallel
    binary="$build_dir/faifocode_terminal_benchmark"
fi

timestamp="$(date -u +%Y%m%dT%H%M%SZ)"
commit="$(git -C "$repository_dir" rev-parse --short=9 HEAD)"
if [[ -n "$(git -C "$repository_dir" status --porcelain --untracked-files=no)" ]]; then
    commit="$commit-dirty"
fi
result_file="${result_file:-$build_dir/terminal-$timestamp-$commit.txt}"
mkdir -p "$(dirname "$result_file")"
if [[ -z "$workloads" ]]; then
    workloads="$("$binary" --list)"
fi

{
    # Nothing here may name the machine or its user: results are committed to a public repository.
    echo "# FaifoTerm terminal benchmark"
    echo "timestamp_utc=$timestamp"
    echo "commit=$commit"
    echo "build_type=Release"
    if [[ "$(uname -s)" == "Darwin" ]]; then
        echo "os=macOS $(sw_vers -productVersion)"
        echo "hardware=$(sysctl -n machdep.cpu.brand_string)"
        echo "cores=$(sysctl -n hw.ncpu)"
        echo "memory_bytes=$(sysctl -n hw.memsize)"
    else
        echo "os=$(uname -srm)"
        echo "hardware=$(sed -n 's/^model name[[:space:]]*: //p' /proc/cpuinfo | head -1)"
        echo "cores=$(nproc)"
        echo "memory_bytes=$(($(sed -n 's/^MemTotal: *\([0-9]*\) kB/\1/p' /proc/meminfo) * 1024))"
    fi
    echo "qt=$(sed -n 's/^Qt6_DIR:PATH=//p' "$build_dir/CMakeCache.txt" | while read -r directory; do
        sed -n 's/^set(PACKAGE_VERSION "\(.*\)")$/\1/p' \
            "$directory/Qt6ConfigVersionImpl.cmake" "$directory/Qt6ConfigVersion.cmake" 2>/dev/null |
            head -1
    done)"
    echo "binary_sha256=$(openssl dgst -sha256 "$binary" | sed 's/.*= *//')"
    echo "idle_seconds=$idle_seconds"
    echo "load_before=$(uptime | sed 's/.*load average[s]*: //')"
} >"$result_file"

# Whole rounds, so a disturbance lands on one run of several workloads and the median drops it.
for ((run = 1; run <= runs; ++run)); do
    for workload in $workloads; do
        echo "run $run/$runs: $workload" >&2
        QT_QPA_PLATFORM=offscreen "$binary" --workload "$workload" --idle-seconds "$idle_seconds" |
            sed "s/^RESULT /RESULT run=$run /" >>"$result_file"
    done
done
echo "load_after=$(uptime | sed 's/.*load average[s]*: //')" >>"$result_file"

if [[ -n "$baseline" ]]; then
    python3 -I "$benchmark_dir/terminal-report.py" "$result_file" --compare "$baseline"
else
    python3 -I "$benchmark_dir/terminal-report.py" "$result_file"
fi
echo
echo "Raw results: $result_file"
