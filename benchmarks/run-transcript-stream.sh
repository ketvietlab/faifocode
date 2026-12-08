#!/usr/bin/env bash
set -euo pipefail
# Pass a Release build directory. No provider or running daemon is contacted.
build_dir="${1:-build/release}"
output="${2:-/tmp/faifocode-transcript-stream-benchmark.log}"
QT_QPA_PLATFORM=offscreen FAIFOCODE_DISABLE_DAEMON_AUTOSTART=1 \
  FAIFOCODE_RUN_STREAM_BENCHMARK=1 \
  "$build_dir/faifocode_agent_streaming_tests" streamBenchmark 2>&1 | tee "$output"
