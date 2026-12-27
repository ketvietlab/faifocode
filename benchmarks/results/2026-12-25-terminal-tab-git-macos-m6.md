# CPU of FaifoTerm tabs that ask Git, after #1184: 2026-12-25

#1184 lets the commands of a tab share their questions to Git. This measures how far that lowers the
cost of each command, which the owner asked for on 2026-12-25 after
[the results of 2026-12-24](2026-12-24-terminal-features-macos-m6.md#in-a-faifoterm-window).

With a command every two seconds in a repository of 2000 files, one command now costs the app 1.9 ms
instead of 6.4 ms, and `git` 17.4 ms instead of 46.3 ms. **The app still takes 37.7% more CPU time
than the same window without its questions to Git, over the 15% gate.** That is 56.3 ms a minute, about
0.09% of one core. Idle tabs cost nothing more.

## Setup

- Apple M6, 12 cores, 16 GiB RAM, macOS 27.2.1, Qt 6.12.0. One Release build of each commit.
- Before: `7b02cd093`, the merge before #1184. After: `6da8c935e`, the merge of #1184. Both have #1164,
  which lowered the CPU time of idle terminals.
- Ten tabs in one Git repository with one change, for 60 seconds. The commands do nothing and run in
  the visible tab, one every two seconds.
- Without Git: the same binary, repository and commands, but `GitLocationReader::locate` returns at
  once, so no `git` process starts. Each build is compared with its own window without Git.
- The window workloads come from a patch to the benchmark that is not in the repository, applied to
  both commits, so the raw files say `-dirty`. In the raw files the workloads without Git are named
  `noask`.
- Before the measurement each workload ran once for 21 seconds, to see that the tabs asked Git, or
  did not.
- Collected with [`measure-terminal.sh`](../measure-terminal.sh) on a machine that other work shares,
  once it was quiet. Medians of three clean runs.

How the columns are calculated:

- Git CPU is `children_ms` in the raw files, the CPU time of the `git` processes, and
  `git_processes` is their number. Neither includes the shells.
- App, each command: the median CPU time over that of the window without Git, divided by the median
  number of commands in a run (`operations`, 29 or 30).
- Git, each command: `children_ms` divided by `operations` for each run, then the median of the three.
  It can differ a little from the median Git CPU divided by 29 or 30, because the runs do not all
  have the same number of commands.

## 2000 files

Raw: [before](raw-20261225-terminal-tab-git/7b02cd093-git.txt),
[after](raw-20261225-terminal-tab-git/6da8c935e-git.txt).

| Tabs | Build | App CPU ms | Git CPU ms | Wakeups | M instr. | CPU spread |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Idle | Before | 25.3 | 0.0 | 343 | 28.8 | 6.1% |
| Idle | After | 26.6 | 0.0 | 343 | 29.0 | 8.4% † |
| Idle, without Git | Before | 25.6 | 0.0 | 343 | 28.7 | 7.6% † |
| Idle, without Git | After | 25.0 | 0.0 | 343 | 28.7 | 3.3% |
| Commands | Before | 337.5 | 1343.4 | 796 | 911.6 | 4.3% |
| Commands | After | 205.8 | 516.4 | 518 | 520.1 | 0.8% |
| Commands, without Git | Before | 151.6 | 0.0 | 402 | 384.6 | 4.5% |
| Commands, without Git | After | 149.5 | 0.0 | 401 | 384.5 | 3.7% |

What the questions to Git add while commands run:

| Build | App CPU | App, each command | Git, each command | Wakeups | `git` processes |
| --- | ---: | ---: | ---: | ---: | ---: |
| Before | +185.9 ms (+122.6%) | 6.4 ms | 46.3 ms | +394 | 87 |
| After | +56.3 ms (+37.7%) | 1.9 ms | 17.4 ms | +117 | 24 |

The app's added CPU time fell by 70% and the `git` processes' CPU time by 62%. One question runs three
`git` processes, so about 8 questions a minute remain of 29. The CPU time of `git` varies more between
runs than that of the app: 1343.4, 2140.1 and 1317.1 ms before, 522.5, 394.8 and 516.4 ms after.

The rise before #1184 was 6.7 ms for each command in the results of 2026-12-24, against a build
without the feature. The percentage was lower there (87%) because that build still had the CPU time
that #1164 removed.

† These idle runs differ by more than 7% CPU, so by the owner's rule they are judged by instructions
and wakeups. CPU ms of each run: 27.0, 24.9, 26.6 (after) and 25.6, 26.8, 24.9 (before, without Git).
All idle workloads have 343 wakeups and 28.7 to 29.0 million instructions.

## 20,000 files

Raw: [before](raw-20261225-terminal-tab-git/7b02cd093-git20k.txt),
[after](raw-20261225-terminal-tab-git/6da8c935e-git20k.txt).

| Tabs | Build | App CPU ms | Git CPU ms | Wakeups | M instr. | CPU spread |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Idle | Before | 25.3 | 0.0 | 343 | 28.8 | 19.8% † |
| Idle | After | 26.7 | 0.0 | 343 | 28.8 | 7.0% |
| Commands | Before | 355.4 | 5199.8 | 769 | 952.4 | 3.2% |
| Commands | After | 208.0 | 1400.6 | 504 | 518.5 | 0.7% |
| Commands, without Git | Before | 152.7 | 0.0 | 402 | 383.3 | 5.9% |
| Commands, without Git | After | 151.4 | 0.0 | 401 | 382.3 | 3.8% |

| Build | App CPU | App, each command | Git, each command | Wakeups | `git` processes |
| --- | ---: | ---: | ---: | ---: | ---: |
| Before | +202.7 ms (+132.7%) | 6.8 ms | 173.6 ms | +367 | 90 |
| After | +56.6 ms (+37.4%) | 2.0 ms | 48.3 ms | +103 | 24 |

The app's cost does not depend on the size of the repository; that of `git` does. After #1184 `git`
takes about 2.3% of one core here, against 8.7% before.

† CPU ms of each run: 25.3, 30.2, 25.2. Instructions and wakeups are those of the other idle workloads.

## Ten tabs full of text, idle

Full scrollbacks of 5000 lines, no new text and no snapshots, after #1184
([raw](raw-20261225-terminal-tab-git/6da8c935e-resume-idle.txt)):

| Build | CPU ms | Wakeups | M instr. | CPU spread |
| --- | ---: | ---: | ---: | ---: |
| `953fafdb3` (#1143), from 2026-12-24 | 1800.3 | 371 | 7372 | 6.0% |
| `6da8c935e` (#1184) | 32.3 | 374 | 46.8 | 2.2% |

The first build repainted all the text each time the cursor blinked. #1164, between the two builds,
repaints only the cursor's cell.

## Limits

- The shells' own CPU time is not included, and offscreen results do not measure the window server.
- Only one command every two seconds in one tab was measured, not other rates, commands in several
  tabs at once, or commands that change the folder.
- Repositories of more than 20,000 files, and repositories on a slow disk or a network volume, were
  not measured.
- Full tabs with new text or with snapshots were not measured again after #1164.
- Reopening windows at launch and saving them on quit were not measured.
- Saving or opening a window group, running a script or a shortcut, notices, sending to a
  conversation, and hovering or opening a link were not measured by themselves.
