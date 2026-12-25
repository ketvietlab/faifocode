# FaifoCode benchmarks

Performance is measured after each meaningful feature group so regressions are
visible while they are still easy to diagnose. Results are only comparable when
the build type, machine, operating system, and benchmark protocol match.

Run the complete suite from the repository root:

```sh
./benchmarks/run.sh
```

Measure what the terminal costs while it runs, and compare with the baseline (see
[Terminal](#terminal)):

```sh
./benchmarks/run-terminal.sh --compare benchmarks/results/raw-20261222-terminal-baseline.txt
```

Simulate five independent app processes, each retaining six conversations:

```sh
./benchmarks/run-agent-multi-app.sh 5 6 200
```

Measure daemon-backed transcript restore without calling a model:

```sh
./benchmarks/run-daemon-restore.sh
```

Report what agent team turns in an existing daemon journal cost, per period
around a change (read-only, no provider; see "Team turn and token measurement"
in `docs/testing.md`):

```sh
python3 -I benchmarks/team-usage-report.py <journal.sqlite3> --split 2026-11-26T03:07
```

Measure a long-lived install: thousands of conversations over many repositories.
The sidebar alone, offscreen (initial build, unchanged, select, running, rename,
add; median ms):

```sh
cmake --preset release -DFAIFOCODE_BUILD_TESTS=ON -DFAIFOCODE_BUILD_BENCHMARKS=ON
build/release/faifocode_sidebar_scale_benchmark 3000 150 5
```

The real Pro app on a synthetic journal (`faifocode_large_workspace_journal`, cached
under `$TMPDIR`), against `faifocode_fixture_daemon` with file-backed synthetic
credentials and no provider:

```sh
bash benchmarks/run-large-workspace.sh build/release 3000 150 25 /tmp/large.sample.txt
```

It reports launch-to-idle app and daemon CPU and memory, every sidebar refresh
(`FAIFOCODE_SIDEBAR_TRACE`), and idle CPU. An optional `sample` profile goes to the
fifth argument. The app gets a temporary profile (`FAIFOCODE_PROFILE_DIR`: INI
settings under that directory, never the installed app's preferences) and opens
Agent Workspace (`FAIFOCODE_BENCHMARK_AGENT_WORKSPACE`). INI settings write the whole
store on every sync, which makes repeated settings writes stand out more than the
native store does. `WINDOW_GEOMETRY=WxH+X+Y` places the window, for example on a
second display. `CAPTURE_DISPLAY=n CAPTURE_FILE=path` captures that one display
only (`screencapture -D`). `KEEP_RUN=1` keeps the logs.

Measure cold/warm conversation selection and repeated history body measurement
with two synthetic 90-turn conversations (8 KiB assistant bodies):

```sh
cmake --preset release -DFAIFOCODE_BUILD_BENCHMARKS=ON
bash benchmarks/run-conversation-switch.sh build/release /tmp/conversation-switch.txt
```

This offscreen benchmark reports process CPU and elapsed time, isolates initial
paging with read-ahead disabled, and never connects to the installed daemon or a
provider. It does not measure native frames or sidebar click-to-paint latency.
The script accepts an optional third argument pointing to a baseline executable
built with the same fixture and Release settings. It interleaves baseline and
candidate arms in each of three rounds. When invoking the executable directly,
its optional third argument overrides initial page count for a same-build
batching comparison (`history 8 10`).

Exercise the bounded renderer with 1,000/10,000 rows and an indivisible 8 MiB
assistant response (all data is synthetic):

```sh
build/release/faifocode_agent_benchmark --multi-app-stress --conversations 1 --messages-per-conversation 1000
build/release/faifocode_agent_benchmark --multi-app-stress --conversations 1 --messages-per-conversation 10000
build/release/faifocode_agent_benchmark --pathological-assistant-mib 8
```

The giant-response run reports the number of independently virtualized block
rows, synchronous reset time, first usable viewport, complete materialization,
maximum observed event-loop gap and RSS. No rendered rich-text document may
retain more than 16 Ki characters.

This stress case uses synthetic transcripts and never calls an AI model. It
records aggregate process CPU/RSS plus per-instance idle, conversation-switch,
and scroll costs. The default retains 6,000 messages across 30 conversations.

The script builds FaifoCode in Release mode, runs the in-process editor workload,
the Qt Quick Agent Workspace workload three times, then measures native
application startup on macOS with empty, plain-text, generic-highlighted, and
language-highlighted files. Raw output is stored under `benchmarks/results/`.

The WebRTC data channel spike (ADR 0024) is a separate CMake project that the
product build never includes. It opens control and bulk channels directly or
through a TURN server, checks a bulk transfer's SHA-256 and reports control
round trips at idle and during the transfer:

```sh
cmake -S benchmarks/webrtc-datachannel -B build/webrtc-spike -DCMAKE_BUILD_TYPE=Release
cmake --build build/webrtc-spike
FAIFOCODE_SPIKE_TURN_URL=turn:user:password@127.0.0.1:3478 cmake build/webrtc-spike
ctest --test-dir build/webrtc-spike --output-on-failure
```

Without `FAIFOCODE_SPIKE_TURN_URL` only the direct path runs. `serve` with
`interop.html` repeats the exchange against Chromium's libwebrtc, and the iOS
spike in the private mobile app (a private mobile interoperability client) against Google's
WebRTC for iOS; `--bind <address>` serves a physical phone on the LAN. Findings
were recorded in the results directory.

## Metrics

For a synthetic streaming comparison in a Release tree configured with
`FAIFOCODE_BUILD_TESTS=ON`, run
`bash benchmarks/run-transcript-stream.sh build/release /tmp/stream.log`.
It compares the original direct QML update path with coalesced presentation in
the same binary, three samples each with 1,000/10,000 history rows. Each sample
delivers 300 prefixes at 20 ms intervals, checks lossless final text, and records
CPU time, wall time and actual model publications. Published character counts
are a work proxy, not measured parser bytes. Offscreen results do not establish
native frame rate, pixel equivalence, or a bound on giant-document layout stalls.
No provider or installed daemon is used.

Run `bash benchmarks/run-repository-metadata.sh` for a Release comparison of 100
warm SQLite metadata reads against 100 Git identity subprocess lookups in a
temporary repository. This isolates lookup cost, not application startup or
end-to-end Spotlight rendering; no provider is invoked.

- `set_text`: copies content into the document model and Scintilla.
- `apply_typography`: updates font size and line height, then restyles a 1 MiB
  highlighted document.
- `find_at_end`: scans a 10 MiB document for a match at its end.
- `replace_all`: replaces 145,636 whole-word matches in a 10 MiB document.
- `FAIFOCODE_STARTUP_MS`: time from the first statement in `main` to the first
  event-loop turn after the window is shown. It includes synchronous file load
  and lexing, but is not a first-painted-frame metric.
- `maximum resident set size`: process RSS reported by macOS `time`.
- `peak memory footprint`: physical footprint reported by macOS `time`.
- `AGENT_FIRST_FRAME_MS`: Agent Workspace construction through its first
  presented Qt Quick frame.
- `AGENT_POPULATE_1000_MS`: creation and first render of a 1,000-message mock
  transcript.
- `AGENT_IDLE_CPU_PERCENT` and `AGENT_IDLE_FRAMES`: steady-state cost after
  transient scrollbar animations settle.
- `AGENT_SCROLL_CPU_PERCENT` and `AGENT_SCROLL_FPS`: a reproducible two-second,
  120 Hz transcript scroll workload. `AGENT_SPLIT_*` repeats it at 520 px width
  to model an editor or terminal context panel occupying the other half.
- `DAEMON_RESTORE_RAW_EVENTS` and `DAEMON_RESTORE_COMPACTED_EVENTS` show the
  replay reduction for a 300-turn synthetic journal with streamed deltas.
- `DAEMON_RESTORE_REPLAY_PAGES` uses the byte-bounded 128-event page requested
  from a current daemon; unusually large events can lower the events per page.
- `DAEMON_RESTORE_MS` measures discovery, paged IPC replay, and transcript-model
  reconstruction. The workload is local and never starts a provider process.

The Agent Workspace benchmark raises and activates its window before measuring.
This avoids macOS suppressing scene-graph frames when the benchmark is fully
occluded by another application.

Keep summarized baselines as dated Markdown files. Keep raw files when a run is
used for a release decision or when investigating a regression.

## Feature workflow

1. Commit the feature so the measured source tree has a stable revision.
2. Run `./benchmarks/run.sh` on an otherwise idle machine.
3. Add a dated summary under `benchmarks/results/` and compare it with the most
   recent result from the same machine.
4. Investigate an editor-engine median regression above 15%, or a startup or
   memory regression above 20%, before starting the next feature group.

For Agent Workspace, investigate any non-zero steady idle frame count, idle CPU
above 2%, missed frames below 110 FPS on the 120 Hz reference machine, or a CPU
increase above 20% relative to its latest matching baseline.

Startup measurements on desktop systems are noisy. Confirm a suspected startup
regression with at least three complete benchmark runs.

## Transcript scroll metrics (M1 / M2)

`run-transcript-scroll.sh` measures what an upward scroll through a long
transcript actually does to the reading position. Reduced from the layout trace
by `transcript-scroll-metrics.py`:

- **M3 — path-to-net ratio. The success criterion.** Per uninterrupted scroll,
  the distance the content travelled divided by the distance it actually got. A
  hand capture of the reported symptom moved 381,302 px of content to advance
  9,521 px: a ratio of 40, so 97.5% of the motion the reader saw was wasted. No
  threshold, physical meaning, target 1.
- **M1 — counter-gesture frames.** Frames whose content offset moves opposite to
  the active gesture by more than 2 px, reported as episodes, total backward
  pixels and the largest single backward movement. A complement to M3: it
  localises the reversals instead of aggregating them. The `gesture`, `momentum`
  and `idle` phases are reported separately, because a fling that reverses and a
  page that moves while untouched are as visible as a gesture that reverses, but
  have different causes.
- **M2 — row re-entry. Secondary; not the success criterion.** How many times
  each `messageKey` enters the viewport. It was written as the literal encoding
  of "the same passage passes the viewport several times" and it does not work:
  it reads the same on a capture of the symptom as on a clean run, because
  content oscillating around a position never takes the row off screen, so the
  row never re-enters. Retained as a weak signal only.
- **Reverse drift by collapsed-row density.** Frames whose motion opposes their
  own scroll's heading, bucketed by how many zero-height collapsed rows surround
  the viewport, with the waste ratio per bucket. Collapsed-dense regions fail by
  drifting back a few pixels every frame rather than by jumping, so **rank frames
  by sign, never by magnitude** — magnitude ranking reported the exact inverse of
  the truth here, and it is what made M2 useless. Target: zero reverse frames in
  every bucket.

Extent stability (`contentHeight` reversals, largest step) and frame time remain
useful, but neither moved when the reader's experience did — that is the reason
these exist.

Per-frame records fill the default 8 MB trace budget in seconds. Raise it with
`FAIFOCODE_CHAT_LAYOUT_TRACE_MAX_MB` for a capture session; the app warns once when
a trace stops at the cap, since a truncated trace otherwise reads as a scroll
that settled.

Build (off by default: the benchmark needs a daemon journal to replay):

```sh
cmake -S . -B build/release -DCMAKE_BUILD_TYPE=Release \
      -DFAIFOCODE_BUILD_BENCHMARKS=ON -DFAIFOCODE_BUILD_TRANSCRIPT_SCROLL_BENCH=ON
cmake --build build/release
```

Run — arms are always interleaved round by round, because a non-interleaved
batch is invalid the moment anything about the machine changes mid-session (a
display refresh-rate change has already invalidated one):

```sh
./benchmarks/run-transcript-scroll.sh \
    --journal /path/to/journal.sqlite3 --title-substr "Some Conversation" \
    --arm baseline=build/release/faifocode_transcript_scroll_benchmark \
    --arm candidate=../other-build/faifocode_transcript_scroll_benchmark \
    --rounds 3
```

The journal is the operator's own conversation data. It is copied into a
temporary state directory, never written back, and never committed; no path to
one is checked in.

The scroll runner selects the conversation's origin scope even when its execution worktree changed, and forwards live reading-key changes just like Desktop. A run with zero hydrated transcript rows exits with an error; it is not a successful zero-drift measurement.

## Heartbeat worktree catalog

On Linux, configure the headless daemon with the Qt toolchain and build the
opt-in benchmark target:

```sh
cmake --preset daemon-dev
cmake --build --preset daemon-dev --target faifocode_heartbeat_worktree_catalog_benchmark
bench=build/daemon-dev/faifocode_heartbeat_worktree_catalog_benchmark
fixture="$PWD/build/heartbeat-fixture"
"$bench" --fixture "$fixture"
```

The benchmark uses 1,996 synthetic journal rows and an in-process relay.
`--fixture` creates or reuses a fixture directory. Set `--present-percent`,
`--repositories`, and `--sessions` when creating a fixture to vary its workload.
Use a disk-backed fixture for the `file-data-cold` samples. Eviction applies to
file data pages, and the directory and inode caches stay warm. With the
default 12 cold samples, nearest-rank p95 is the largest sample.

For a phase trace, run `--mode phases --trace-phases` separately from timing:

```sh
strace -f -qq -e trace=%file,read,pread64,getdents64,write -o build/heartbeat-phases.trace \
  "$bench" --fixture "$fixture" --mode phases --iterations 1 --trace-phases 2>/dev/null
python3 -I benchmarks/count-heartbeat-worktree-syscalls.py build/heartbeat-phases.trace
```

The parser counts calls from the thread that emitted the enclosing phase
markers. It excludes writes and instrumentation clock reads. For aggregate
`strace -c` counts, compare a snapshot-only run with `--mode noop` on the same
fixture and the same file-syscall filter. The no-op mode performs only setup
and teardown.

## Terminal

`run-terminal.sh` drives the real `TerminalSession`, `TerminalView` and `TerminalPanel`
offscreen, with the font and style of the standalone terminal. It builds
`faifocode_terminal_benchmark` in Release (configuring `build/benchmark` when it is
missing), runs every workload three times in whole rounds, each in a fresh process, and
prints one table of medians. It needs no display, no provider and no input, and takes about
eight minutes, six of them idle runs.

| Workload | What it does |
| --- | --- |
| `throughput-plain` | 150,000 log lines (11 MB) in 16 KiB reads |
| `throughput-ansi` | 40,000 lines (12 MB) of 16, 256 and 24-bit colours, bold and underline |
| `throughput-unicode` | 80,000 lines (10 MB) of Vietnamese (composed and combining), CJK and emoji |
| `scrollback-append` | 60,000 single-line writes with the scrollback at its limit |
| `scrollback-scroll` | up and down the full scrollback, 15 lines a step, painting each step |
| `resize-burst` | 240 window sizes with a full scrollback, painting each |
| `find-full` | 15 searches over the full scrollback (many, few, no matches) and 200 Next steps |
| `idle-1` | one focused shell at its prompt for 60 s, cursor blinking |
| `idle-10` | ten shells in the tabs of one panel for 60 s, one visible |

Columns: CPU is user + system time of the benchmark process; the shells' own CPU time is
not included, so check it separately when a change makes the shell do more. Wakeups are
interrupt wakeups on macOS and voluntary context switches elsewhere. M instr. is retired
instructions (macOS only, 0 elsewhere). It moves much less than CPU time with clock speed
and load: when CPU time rises and instructions do not, suspect the machine and run again.
CPU spread is how much more CPU time the slowest run used than the fastest. Wall time of
`find-full` includes the find bar's 80 ms typing delay. Idle shells start with an empty home
directory, so personal start-up files do not count.

Compare on the machine, OS and Qt of the baseline, with nothing else running:

```sh
# Run now and compare
./benchmarks/run-terminal.sh --compare benchmarks/results/raw-20261222-terminal-baseline.txt
# Compare two saved results without running anything
python3 -I benchmarks/terminal-report.py after.txt --compare before.txt
# A quick look at one workload
./benchmarks/run-terminal.sh --runs 1 --workloads "throughput-ansi find-full"
```

On a machine that other work shares, `measure-terminal.sh` collects the runs one at a time
(macOS only). It takes a build tree whose benchmark is already built, so nothing compiles
between runs:

```sh
./benchmarks/measure-terminal.sh --build-dir build/benchmark --output after.txt \
    --compare benchmarks/results/raw-20261222-terminal-baseline.txt
```

- Before each run it waits for a load below 2.5 with no build or test, for a whole minute.
- During a run it looks every 3 seconds. One sample with a build, a test, or two or more cores of
  other work drops the run, and it is measured again.
- It keeps the first three clean runs, not the best three, and takes their medians. They need
  not follow each other. The raw file has the binary's SHA-256, the time and load of each run
  and the number of dropped runs.
- It exits with 3 when the clean runs of a workload differ by more than 7% CPU: a 15% gate
  cannot tell a real change from noise that wide. For an idle workload, see the CPU gate below.
- Clean runs wait in `after.txt.runs`. Started again with the same arguments, it continues from
  them; it refuses runs of another binary.
- `--queue-lock FILE` names the `lockf` file of a build queue whose jobs wait while a process
  called `run-terminal.sh` exists. The queue is held, for ten minutes at most, once no other
  build runs.

The recorded commit is the one checked out in the source tree of the binary, so build first and
leave that tree alone until the runs are done.

`compare-terminal-window.sh` compares two commits in a real FaifoTerm window: ten tabs in one Git
repository with one change, idle and with a command every two seconds (macOS only). The window
workloads are a patch to the benchmark that is not in the repository, so its raw files say
`-dirty`:

```sh
./benchmarks/compare-terminal-window.sh build --work-dir ../window-cpu \
    --patch window.patch --before COMMIT --after COMMIT
./benchmarks/compare-terminal-window.sh check --work-dir ../window-cpu
./benchmarks/compare-terminal-window.sh measure --work-dir ../window-cpu
```

- The `noask` workloads are the reference without Git: the same binary, repository and commands,
  but `GitLocationReader::locate` returns at once, so a tab never starts `git`. The CPU gate
  compares a workload with its `noask` twin at the same commit.
- `children_ms` in the raw file is the CPU time of the `git` processes and `git_processes` their
  number. Neither includes the shells.
- The cost of one command is the CPU time over the `noask` twin, divided by `operations`, the
  number of commands in the run.
- `check` runs each workload once for 21 seconds, on a machine that may be busy. It only shows
  that the tabs asked Git, or did not; its times are not results.
- `measure` collects the sets in the order of their importance with `measure-terminal.sh`: 2000
  files at both commits, ten tabs full of text, then 20,000 files at both commits.

The results for #1184 are in
[results/2026-12-25-terminal-tab-git-macos-m6.md](results/2026-12-25-terminal-tab-git-macos-m6.md).

The comparison prints the change of every workload, marks each with 15% or more CPU time
over the baseline, and each idle workload with 15% or more wakeups. It warns when hardware,
OS, Qt or the work done differ. On another machine, build the baseline commit there and
record both results instead of comparing with the committed file.

**CPU gate (epic #599):** every sub-issue of the epic gets this comparison, and its table is
posted there. Its features were measured after they merged, one Release build for each merge
commit, against the baseline and against the terminal merge before it, so that a wait for a quiet
machine held up no feature (owner's decision, 2026-12-23). The results are in
[results/2026-12-24-terminal-features-macos-m6.md](results/2026-12-24-terminal-features-macos-m6.md).
15% or more CPU time on any workload, or any sustained CPU in an idle terminal above
the baseline, means stop and ask the owner before continuing. The script marks; it does not
fail.

When the clean runs of an idle workload differ by more than 7% CPU, and only then, that workload
is judged by its instructions (`minstr`) and wakeups instead of its CPU time: neither may exceed
the variation of the baseline's runs. Say so next to the table and give the values of each run.
The other workloads keep the 15% CPU gate. (Owner's decision, 2026-12-23.)

The features brought about 5% more idle instructions than the baseline, without more wakeups. The
owner accepted that rise on 2026-12-24. #1164 then took idle instructions to about 90% below the
baseline, so compare idle workloads with a build that has it as well: a rise from there can stay far
below the baseline.
