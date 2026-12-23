# Terminal CPU baseline: 2026-12-22

The numbers every sub-issue of epic #599 is compared with (#600). See the CPU gate in
[docs/testing.md](../../docs/testing.md) and the workloads in [the README](../README.md#terminal).

## Setup

- Apple M6, 12 cores, 16 GiB RAM, macOS 27.2.1, Qt 6.12.0, Apple Clang 21.
- Release build of `89192bc8302d0309dd9ea7f3ecb9fe6bbb927c6d`, which adds the benchmark and
  changes nothing in `core/`. Offscreen, without a provider.
- Collected with `measure-terminal.sh` on a machine that other work shares: each run started
  after a minute with a load below 2.5 and no build or test. Load was 1.2 to 1.5 before the
  three runs.
- Seven earlier runs were dropped because other work disturbed them. These are the first three
  clean runs, not the best three.

Raw measurements: [raw-20261222-terminal-baseline.txt](raw-20261222-terminal-baseline.txt).

## Results

| Workload | CPU ms | User ms | System ms | Wall ms | Wakeups | M instr. | CPU spread |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| throughput-plain | 920.6 | 905.7 | 13.5 | 912.9 | 0 | 19687 | 1.5% |
| throughput-ansi | 770.9 | 728.4 | 42.4 | 741.7 | 0 | 18367 | 1.8% |
| throughput-unicode | 741.9 | 718.2 | 23.7 | 732.0 | 0 | 16753 | 1.3% |
| scrollback-append | 381.8 | 372.3 | 9.5 | 381.9 | 0 | 8272 | 2.3% |
| scrollback-scroll | 2203.5 | 1912.6 | 290.8 | 1987.6 | 0 | 50263 | 2.0% |
| resize-burst | 1244.7 | 1160.7 | 83.5 | 1184.9 | 0 | 30826 | 0.5% |
| find-full | 1097.9 | 1007.2 | 91.3 | 2208.2 | 131 | 24344 | 1.3% |
| idle-1 | 102.2 | 97.2 | 5.0 | 60010.6 | 344 | 214 | 2.1% |
| idle-10 | 110.2 | 101.2 | 9.0 | 60006.4 | 344 | 225 | 2.2% |

Medians of three runs. No workload differs by more than 2.3% CPU between its runs, well inside
the 15% gate.

- An idle terminal uses about 0.1 s of CPU per minute (0.17% of one core) and wakes 344 times,
  about 6 times a second. Nine more idle tabs add 8 ms per minute and no wakeups to the median;
  one of the three `idle-10` runs had 446.
- The shells' own CPU time is not included.
- Offscreen results do not measure native frame rate or the cost of the window server.
