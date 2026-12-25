# Terminal CPU after the features of #599: 2026-12-24

What each feature of epic #599 costs, compared with the
[baseline of 2026-12-22](2026-12-22-terminal-baseline-macos-m6.md) (`89192bc83`) and with the
terminal merge before it. The features merged first and were measured afterwards; see the CPU gate
in [docs/testing.md](../../docs/testing.md).

In the workloads of the CPU gate, no feature is over 15%. Without the idle ones, the largest rise
against the baseline is 4.1% (`scrollback-append`, after #1163) and the largest against the merge
before is 3.1%. Text with wide characters takes 3-6% less CPU time since #1078.

One measurement outside those workloads is over 15%: since #1072, a FaifoTerm window with ten tabs in
a Git repository takes 87% more CPU time while commands run in it, about 6.7 ms for each command. See
[In a FaifoTerm window](#in-a-faifoterm-window).

From #1078 to #1163, idle terminals executed 4.5-5.6% more instructions than the baseline, with the
same wakeups. The owner accepted that on 2026-12-24. #1164, which repaints only the cursor's cell
when the cursor blinks, then took idle instructions to about 90% below the baseline and idle CPU
time to about 75% below it. #1176, which checks the contrast of text when it paints, keeps that and
adds at most 2.2% CPU time to the other workloads.

## Setup

- The machine and tools of the baseline: Apple M6, 12 cores, 16 GiB RAM, macOS 27.2.1, Qt 6.12.0.
- One Release build of every merge commit, without local changes. The workloads and columns are
  those of [the README](../README.md#terminal).
- Collected with `measure-terminal.sh` on a machine that other work shares, from 2026-12-23 to
  2026-12-24 (UTC). Medians of the first three clean runs of each build. The raw files have the load
  before and after each run and the number of dropped runs.

## Each merge

The two CPU columns name the workload whose CPU time rose the most, or fell the least, without the
idle ones. In brackets: the instructions against the baseline's 213.6 (`idle-1`) and 225.3
(`idle-10`).

| Merge | Adds | Against the baseline | Against the merge before | idle-1 M instr. | idle-10 M instr. |
| --- | --- | ---: | ---: | ---: | ---: |
| [`5a997aa4a`](raw-20261224-terminal-features/5a997aa4a.txt) | Before the features | +1.6% scrollback-append | - | 213.6 (+0.0%) | 225.2 (-0.0%) |
| [`1e5f4d2d2`](raw-20261224-terminal-features/1e5f4d2d2.txt) #1079 | Warning before a risky paste | +0.5% scrollback-append | -0.2% throughput-unicode | 213.5 (-0.0%) | 225.3 (+0.0%) |
| [`865692c2a`](raw-20261224-terminal-features/865692c2a.txt) #1078 | Wide characters | +0.3% scrollback-append | +1.2% resize-burst | 223.6 (+4.7%) | 235.4 (+4.5%) |
| [`edcb8a349`](raw-20261224-terminal-features/edcb8a349.txt) #1065 | Profiles | +3.0% scrollback-append | +2.6% scrollback-append | 225.2 (+5.4%) † | 236.1 (+4.8%) † |
| [`66e9a90a5`](raw-20261224-terminal-features/66e9a90a5.txt) #1076 | Panes | +1.7% scrollback-append | +0.2% throughput-ansi | 225.1 (+5.4%) | 235.7 (+4.6%) |
| [`5fdec5a28`](raw-20261224-terminal-features/5fdec5a28.txt) #1085 | Commands and directory of the shell | +1.3% scrollback-append | +0.2% scrollback-scroll | 224.8 (+5.2%) | 235.6 (+4.6%) |
| [`3adf6b299`](raw-20261224-terminal-features/3adf6b299.txt) #1067 | Secure Keyboard Entry | +2.8% scrollback-append | +1.5% scrollback-append | 225.1 (+5.4%) | 235.5 (+4.5%) |
| [`14d52d46f`](raw-20261224-terminal-features/14d52d46f.txt) #1087 | Marks and bookmarks | +2.1% scrollback-append | +0.7% resize-burst | 224.8 (+5.2%) | 235.5 (+4.5%) |
| [`231f4f1dd`](raw-20261224-terminal-features/231f4f1dd.txt) #1086 | Inspector | +1.6% scrollback-append | +0.2% find-full | 225.1 (+5.4%) | 235.5 (+4.5%) |
| [`78dfffe90`](raw-20261224-terminal-features/78dfffe90.txt) #1072 | Git on tabs | +2.4% resize-burst | +1.7% resize-burst | 225.6 (+5.6%) † | 236.2 (+4.8%) † |
| [`d81b3d1ee`](raw-20261224-terminal-features/d81b3d1ee.txt) #1137 | Window groups | +3.0% scrollback-append | +3.1% scrollback-append | 224.9 (+5.3%) | 235.6 (+4.6%) |
| [`a1b3cee0f`](raw-20261224-terminal-features/a1b3cee0f.txt) #1142 | AppleScript and Shortcuts | +2.8% scrollback-append | +1.2% throughput-ansi | 224.9 (+5.3%) | 235.5 (+4.5%) |
| [`953fafdb3`](raw-20261224-terminal-features/953fafdb3.txt) #1143 | Windows reopened with their text | +2.5% scrollback-append | +1.5% find-full | 224.8 (+5.2%) | 235.6 (+4.6%) |
| [`5f4572ccb`](raw-20261224-terminal-features/5f4572ccb.txt) #1136 | Command blocks | +3.2% scrollback-append | +1.0% resize-burst | 224.8 (+5.2%) † | 235.5 (+4.5%) † |
| [`201314fb8`](raw-20261224-terminal-features/201314fb8.txt) #1147 | Fonts 1.1.2 | +2.9% scrollback-append | +1.1% scrollback-scroll | 224.8 (+5.2%) | 235.6 (+4.6%) |
| [`8a3d2f80c`](raw-20261224-terminal-features/8a3d2f80c.txt) #1149 | Sending to a conversation | +3.1% scrollback-append | +2.0% throughput-ansi | 225.0 (+5.3%) | 235.6 (+4.6%) |
| [`19a8430d3`](raw-20261224-terminal-features/19a8430d3.txt) #1134 | Notice when a command finishes | +2.3% scrollback-append | +0.1% throughput-ansi | 224.9 (+5.3%) | 235.5 (+4.5%) † |
| [`6805a1c33`](raw-20261224-terminal-features/6805a1c33.txt) #1139 | Terminals on a Linux machine | +2.8% scrollback-append | +0.7% resize-burst | 224.9 (+5.3%) | 235.5 (+4.5%) |
| [`5836a4857`](raw-20261224-terminal-features/5836a4857.txt) #1151 | Opening links | +3.4% scrollback-append | +2.0% throughput-ansi | 225.0 (+5.3%) | 236.3 (+4.9%) † |
| [`0d967a5ca`](raw-20261224-terminal-features/0d967a5ca.txt) #1163 | Links on Windows | +4.1% scrollback-append | +2.2% find-full | 224.7 (+5.2%) † | 235.7 (+4.6%) † |
| [`5a9a3ef80`](raw-20261224-terminal-features/5a9a3ef80.txt) #1164 | Cursor repaint | +2.5% scrollback-append | -0.3% throughput-plain | 18.0 (-91.6%) | 28.6 (-87.3%) |
| [`341964019`](raw-20261224-terminal-features/341964019.txt) #1176 | Readable text colours | +3.3% resize-burst | +2.2% resize-burst | 18.0 (-91.6%) | 28.8 (-87.2%) |

† The CPU time of these runs differs by more than 7%, so the idle workload is judged by its
instructions and wakeups.

Median idle wakeups are 344 in a minute for every build, as in the baseline. To see all workloads
of a build:

```sh
python3 -I benchmarks/terminal-report.py --max-spread 7 \
    benchmarks/results/raw-20261224-terminal-features/8a3d2f80c.txt \
    --compare benchmarks/results/raw-20261224-terminal-features/201314fb8.txt
```

## The rise of idle instructions

| Merge | idle-1 against the merge before | idle-10 against the merge before |
| --- | ---: | ---: |
| #1078, wide characters | +4.7% | +4.5% |
| #1065, profiles | +0.7% | +0.3% |
| Each other merge up to #1163 | -0.3% to +0.2% | -0.3% to +0.3% |
| #1164, cursor repaint | -92.0% | -87.9% |
| #1176, readable text colours | +0.0% | +0.7% |

Until #1164 the terminal repainted every cell each time the cursor blinked, and #1078 does more for
each cell. That this caused the rise is read from the code. #1164 shows that those repaints were
about 90% of the idle instructions.

The rise was about 11 million instructions a minute. In the builds up to #1163 whose idle runs
agree within 7%, the idle CPU time stays within 3% of the baseline. Where they do not (†), the
rule compares instructions with the variation of the baseline's runs, 213.3-213.6 and 225.2-228.5,
and the rise is over it. The builds of #1065 and #1072 raised that question; the rise came with
#1078 and #1065, and the later merges up to #1163 carry it. For `idle-10`, the median CPU time
after #1072 is 17% over that of the merge before, but its runs differ by 28% and its instructions
rose by 0.3%.

#1164 takes back much more than the rise. With one idle shell a minute now costs 22.5 ms of CPU time
and 18 million instructions, against 102.2 ms and 213.6 million in the baseline; with ten, 29.2 ms
and 28.6 million, against 110.2 ms and 225.3 million. The wakeups are the same, since the cursor
blinks as often as before. Compare later idle results with a build that has #1164: a rise from there
can stay far below the old baseline.

## In a FaifoTerm window

The workloads above use the editor's terminal panel. These ran real FaifoTerm windows with a change
to the benchmark that is not in the repository, so their raw files say `-dirty`.

One window with one shell at its prompt for 60 seconds, after #1086
([raw](raw-20261224-terminal-features/231f4f1dd-inspector.txt)):

| Inspector | CPU ms | Wakeups | M instr. | CPU spread |
| --- | ---: | ---: | ---: | ---: |
| Closed | 101.8 | 344 | 220 | 0.8% |
| Open | 139.5 | 440 | 267 | 3.0% |

An open Inspector costs 37.7 ms of CPU time a minute, about 0.06% of one core. This compares two
states of one build, so the gate does not apply.

Ten tabs in one Git repository of 2000 files with one change, for 60 seconds, before and after #1072
([before](raw-20261224-terminal-features/231f4f1dd-git.txt),
[after](raw-20261224-terminal-features/78dfffe90-git.txt)). The commands do nothing and run in the
visible tab:

| Tabs | Build | App CPU ms | Git CPU ms | Wakeups | M instr. | CPU spread |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Idle | Before (`231f4f1dd`) | 109.0 | 0.0 | 343 | 230 | 2.5% |
| Idle | After (`78dfffe90`) | 108.0 | 0.0 | 343 | 230 | 0.8% |
| A command every two seconds | Before (`231f4f1dd`) | 222.3 | 0.0 | 402 | 588 | 2.5% |
| A command every two seconds | After (`78dfffe90`) | 415.8 | 1259.9 | 745 | 1118 | 1.9% |

A tab asks Git again each time a command finishes in it. In a repository one question runs three
short `git` processes, one after the other: `rev-parse`, `config` and `status`. When Git is
`/usr/bin/git`, `xcode-select` runs before them until it has succeeded once. A terminal has one
question running at a time, and requests that arrive meanwhile are joined into one more.

With a command every two seconds the app takes 87% more CPU time, over the 15% gate: 193.5 ms a
minute, about 0.3% of one core or 6.7 ms for each command. The `git` processes take another 43 ms for
each command, about 2.1% of one core. Idle tabs cost the same as before, since there is no timer. The
owner decided on 2026-12-25 to lower the cost of each command, and accepts that the branch on a tab
can then be a little late. The [results of 2026-12-25](2026-12-25-terminal-tab-git-macos-m6.md) measure that change.

Ten tabs with full scrollbacks of 5000 lines for 60 seconds, after #1143
([raw](raw-20261224-terminal-features/953fafdb3-resume.txt)). Every two seconds each tab gets one new
line, or Resume takes the snapshot it otherwise takes every five minutes, or both, or neither:

| New text | Snapshots | CPU ms | Wakeups | M instr. | CPU spread |
| --- | --- | ---: | ---: | ---: | ---: |
| No | No | 1800.3 | 371 | 7372 | 6.0% |
| No | Yes | 1847.3 | 370 | 7552 | 4.2% |
| Yes | No | 2415.3 | 394 | 10296 | 2.9% |
| Yes | Yes | 6022.6 | 346 | 110538 | 0.5% |

A snapshot after new text writes the text of all ten tabs, 3.7 MB, and costs about 120 ms of CPU time,
or 12 ms for each tab. Every five minutes that is about 0.04% of one core. A snapshot without new text
writes no text, and its cost is within the variation of the runs. This compares states of one build,
so the gate does not apply.

The first row is much higher than the idle tabs above, with the same 114 paints. Its screen is full of
text, and in this build each blink of the cursor repaints all of it, at about 15 ms each. The idle
workloads show only a prompt, so they understate that cost. #1164 repaints only the cursor's cell; the
[results of 2026-12-25](2026-12-25-terminal-tab-git-macos-m6.md) have a window full of text after it.

## Limits

- The shells' own CPU time is not included, and offscreen results do not measure the window server.
- Tabs in a repository of more than 2000 files were not measured here. The
  [results of 2026-12-25](2026-12-25-terminal-tab-git-macos-m6.md) have 20,000 files.
- Reopening windows at launch and saving them on quit were not measured.
- Saving or opening a window group, running a script or a shortcut, notices, sending to a
  conversation, and hovering or opening a link were not measured by themselves.
