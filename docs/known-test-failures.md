# Known test failures

Failures that happen without your change. Look here before you investigate one, then follow
[When to run what](testing.md#when-to-run-what).

**A row here is not permission to ignore a failure, and it does not replace the comparison
with the base.** Rule 3 there covers every failure that remains, listed or not: run the test on
your base commit under the same conditions, and give the counts for both sides and the row in
your pull request. The row saves you the search for a cause. It tells you which conditions to
reproduce, and the column "A new failure if" tells you when to stop comparing with this row and
investigate.

How to read the tables:

- Counts are failed runs of all runs. "Here" is the branch the source measured. Where the
  source gives no number of runs, the row says "runs not recorded".
- "Base" is the commit without the change under test, on `integration`. "Not recorded" means
  the source does not name it.
- A cause is **known** when a measurement or the code shows it, otherwise a **guess** or
  **unknown**.
- `#N` is a pull request in this repository, and "logs of #N" are figures from its test logs
  that its text does not give. `run N` is
  `https://github.com/ketvietlab/faifocode/actions/runs/N`. "This list" means measured for
  this page on 2026-12-23. The pull request that added the page has the details of both.

## Intermittent

| Test | Platform | Measured failures | Base | Cause | A new failure if | Source |
| --- | --- | --- | --- | --- | --- | --- |
| `faifocode_desktop_daemon_client_tests`: `browserSettingsReloadThroughDaemonIsSilent` | Windows | Base 6 of 256, here 9 of 253; on some machines only | `2de13beb2`, which has the save retry of #1123 | **Known:** Windows refuses to replace the settings file while something has it open. **Unknown:** what still holds it after the retries | The message is not "Access is denied", or another case fails | #1062, #1123, run 51285596374 |
| `faifocode_daemon_workspace_files_tests`: `ignoredAndSecretFilesAreNotShared` | Windows | Here 1 of 4 full runs. Base not measured; its search code and test are the same | Not measured | **Known:** the 350 ms search limit includes the time Git takes; slowing Git by 0.4 s on Linux gives the same failure. **Guess:** Git was slow on that Windows machine | The search returns some results but not all, or a secret or ignored file appears | #1062, run 51298928615 |
| `faifocode_managed_task_ipc_tests`: `mcpStartElectsOneDeliveryRoute`, `queued-*` rows | macOS, busy machine | Base 5 of 17, here 6 of 17. Later, twelve at a time with the sides at the same moments: base 30 of 3,600, here 9 of 1,800. Earlier: 5 and 8 of 1,000 | `231f4f1dd`, then `201314fb8`; not recorded for the earlier runs | **Guess:** the test allows 500 ms to accept a task, and a busy machine takes longer. **Known:** failures come in bursts, with several copies failing in the same second, so sides run one after the other can differ a lot by chance (25 and 5 of 1,200) | A row that is not `queued-*` fails, or the task is listed and a later check fails. On Windows, #1130 fixed a 30-second wait that looked the same | #1138, #1115 |
| `faifocode_managed_background_e2e_tests`: `registryEventsReachDesktopAndWakeOnlyTheirOwner` | Windows, several copies at once | Base 12 of 2,932, here 8 of 2,932, on Windows 2022 and 2025. All 20 with four copies at a time; one copy at a time 0 of 264 on each side. The job ends as `timed_out`, or is still `stopping` when the test gives up (base 3, here 2). Once in a full CI run, then passed when run again | `77a9c1cd7`, which is `b1334d007` with another branch merged; it changes no file that starts a job | **Known:** the test gives a job 10 s from its creation, and the limit ran out before the job was shown as running, in all 4 failures that recorded it. In 3 of them the command never started; in one it started after 8.3 s. Failures come in bursts: three times, 3 or 4 of the copies started together failed. **Unknown:** what makes the start that slow | It fails with one copy on an idle machine, or the job ends for another reason than its time limit | #1096, runs 51441821999 and 51449721100 |
| `faifocode_managed_task_ipc_tests`: `engineRestartPreservesChosenDelivery(after-inline-commit)` | Linux, busy machine | Base 8 of 80, here 8 of 80, both sides at the same moments at load 54 | `bc9421048` | **Known:** the engine did not answer `session.task.start` in time, with the connection still open. **Unknown:** what held it | It fails alone on an idle machine, or the engine answers and a later check fails | #1155 |
| `faifocode_team_reply_tests`: `aHandoverIsAnsweredBeforeThePreviousOwnerLeaves` | Linux and macOS, busy machine | Linux: base 9 of 12, here 9 of 12. Earlier: 26 of 100 on both sides | `2de13beb2`; not recorded for the earlier runs | **Known:** the reply missed the test's 100 ms budget; 108 to 901 ms on the base. **Guess:** only load makes it slow; on quieter machines it failed 0 of 120 | It fails on an idle machine, or on something other than `total < replyBudgetMs` | Logs of #1127, #1115, #1084 |
| `faifocode_team_wait_tests`: `aLeadersWaitEndsQuietlyWhenAnotherTurnReachedTheLeaderMeanwhile` | Linux, busy machine | Base 9 of 12, here 10 of 12. Earlier, case not named: 4 of 10 on both sides | `2de13beb2`; not recorded for the earlier runs | **Unknown.** The leader gets two messages where the test expects one digest | It fails on an idle machine, or another case fails | Logs of #1127, #1115 |
| `faifocode_provider_deletion_tests`: `deletionBacklogCharacterization(1000)` | Linux and macOS, busy machine | Base 62 of 104, here 59 of 104, eight at a time. Three single misses in full suite runs, at 251, 252 and 271 ms. Later, Linux, both sides at the same moments: 68 of 80 on each at load 73, 1 of 10 on each at load 5 | `bc9421048`; not recorded for the earlier runs | **Known:** the delete command must finish in 500 ms and one purge pass in 250 ms, which depends on load. At load 73 the command took up to 13 seconds on the base. Alone a pass took 41 to 133 ms | It fails alone on an idle machine, or on anything but a time limit | #1155, #1115, #1095, #1093 |
| `faifocode_codex_session_isolation_tests`: `missingHistoryOrMcpNeverAcknowledgesAnEpoch(mcp-timeout)` | macOS | Once in a full run, then 0 of 3 alone. Once on macOS 26 in CI (case not named), then 0 of 136 on both sides. Later, whole program: base 0 of 360, here 1 of 380 | `bc9421048`; not recorded for the earlier runs | **Known** for the last one: the test allows 1 second for the whole setup, and it ran out while starting the conversation, one step before the one the test expects. **Guess:** the fake Codex program was slow to start | The message is not "Not all expected messages were received" | Logs of #1127, #1115, #1158 |
| `faifocode_chat_mermaid_tests`: `switchingToMermaidWhileStreamingIsSmooth` | macOS 15 and 26 in CI | Once on each; how many CI runs passed is not recorded. Repeated on macOS 27: 0 of 200 on both sides | Not recorded | **Unknown.** The GUI thread stalled for 330 and 533 ms; the limit was 270 ms | It repeats on one machine, or the moved-line check fails | #1094, #1115, run 51236299477 |
| `faifocode_runner_run_tests`: `retriedCleanUpLetsTheRunnerAcquire` | macOS | Here 1 of 1 full run, then 0 of 1 alone. Base not measured | Not measured | **Guess:** the test retries the clean-up after 50 ms, so on a busy machine it can finish before the test looks for the `draining` state | It fails alone, or outside the `draining` check | #1126 |
| `faifocode_agent_tests`, whole program, stopped by its time limit | macOS, busy machine | Here, in full suite runs: 1 of 1 at 300 s, 1 of 1 at 600 s, 1 of 1 at 1,200 s (243 cases had passed, none failed), and 1 of 1 at a limit not recorded. At 400 s: here and base, runs not recorded. Run alone afterwards: 0 of 3, in 402 s, about 950 s and a time not recorded | `afe8e47bd` also does not finish; limit and runs not recorded. The base of the 400 s runs is not recorded | **Known:** more than 200 cases run one after another, and load slows them all | The log has a `FAIL!` line, or one case stops making progress. [Split it](testing.md#split-the-agent-workspace-test) to find out | #1139, #1125, #1124 and its logs, #1013, #1071, #1080 |
| `faifocode_daemon_usage_retention_tests`, whole program, stopped by its time limit | Linux | Here, in the full suite runs known to have a 600 s limit: 4 of 4. Base not measured at 600 s. With a longer limit, here: 0 of 4, in 404, 695, about 1,036 and 1,393 s. The 404 s run shows that 600 s can be enough. Also one case stopped by QtTest's own 300 s limit, at a load of about 25 on 28 cores; alone it took 176 s here and 195 s on the base | `eaa11ab5a` passes with a longer limit; runs not recorded. Not measured at the load of 25 | **Known:** it is slow, and slower beside other suites | A case fails other than by a time limit, or it needs much longer than this alone | #1093, #1115, #1094, #1127 and its logs, #1146 |
| `faifocode_managed_task_host_tests`: `queuedJobWakesItsOwnerOnceWithANoticeBeforeItsTimeout` | Windows | Four at a time: base 12 of 568, here 15 of 568. One at a time: 0 of 335 on both sides. Once in a full CI run, which runs one test at a time | `bc9421048` | **Unknown.** The job becomes `interrupted` instead of `running`: its supervisor is lost, and why is not known. It repeated only under load | It repeats when run one at a time, or another case fails | #1074, run 51458974242 |
| `faifocode_team_reply_tests`: `theOutboxGitHoldsUpNothing` | macOS, busy machine | Base 48 of 65, here 58 of 65, at loads of 25 to 97. Earlier: 1 of 6 on both sides | `f683b4884`; not recorded for the earlier runs | **Known:** the reply missed the test's 100 ms budget, because SQLite's automatic checkpoint, at 1,000 WAL pages, falls into the second `team.task.create` and macOS waits for the disk. A change that writes a few more pages moves the checkpoint: 982 pages after the first create on the base, 994 here. With `wal_autocheckpoint=0` no reply took more than 43 ms in 5 runs of each side | It also misses the budget with the checkpoint off, or it fails on something else. `pointed == 2` failed once on both sides, at the same moment, with no known cause | Test runs of #1155, #1146 and the change after it |
| `faifocode_claude_sidecar_tests` | macOS, busy machine | Here 4 of 5 at a load of 45 to 60 on 12 cores, later 1 of 3. 0 failures on another Mac and on Linux; runs not recorded | Not measured at that load; the test and the sidecar are the same there | **Known:** it missed its 10 s limit. **Guess:** starting Node takes that long under load | It fails on an idle machine, or on anything but the limit | #1146 |
| `faifocode_daemon_journal_migration_recovery_tests` | Linux, busy machine | One case stopped by QtTest's 300 s limit at a load of about 25 on 28 cores; runs not recorded. Alone it passes, in 168 s here and 217 s on the base | Not measured at that load | **Known:** it is slow, and slower beside other suites | It needs much longer than this alone, or fails other than by the limit | #1146 |
| `faifocode_daemon_journal_startup_tests` | Linux, busy machine | One case took 295 ms of its 250 ms at a load of about 25 on 28 cores; runs not recorded. Alone it passes on both sides | Not measured at that load | **Known:** the limit depends on load | It fails alone on an idle machine | #1146 |

## Always, under a condition

| Test | Platform | Condition and measured failures | Base | Cause | A new failure if | Source |
| --- | --- | --- | --- | --- | --- | --- |
| `faifocode_agent_tests`: `compactCodeBlocks`, rows `dark-wide`, `dark-narrow`, `light-wide` | macOS | Run alone: 3 of 3. After `weeklyLimitFooter`: 0 of 3 | `421e66c4d`; also fails alone on `afe8e47bd` | **Known:** it depends on what ran before it. **Unknown:** what the earlier case prepares | It fails under `ctest` or in the [documented split](testing.md#split-the-agent-workspace-test) | This list, #1080, #1128 |
| `faifocode_agent_tests`: `builtInBrowserSkillFollowsBrowserTools` | All | Program started by hand without `FAIFOCODE_BROWSER_TOOLS_CONFIG`: 3 of 3. With it: 0 of 3 | `421e66c4d` | **Known:** the test refuses to use your own settings | The variable is set | This list, #1071 |
| `faifocode_macos_install_destination_tests`: `test_bundle_identity` | macOS | `TMPDIR` path of 14 to 24 characters: 6 of 6, one run per even length. 26 to 70 characters: 0 of 23, one run per even length. 4 characters and the default of 49: 0 of 3 each | `e9d544278`, CMake 4.4.0 | **Known:** CMake wraps the message inside "old Lite editor", the text the test looks for | It fails with the default `TMPDIR` | This list, #1026, #1080 |
| `faifocode_atlas_live_runtime_tests`: `syntheticReadiness`, all 13 rows | Linux | Built with a compiler cache that makes paths relative: base 3 of 3, here 3 of 3. Built without it: passes | `eaa11ab5a` for two of the base runs; not recorded for the third | **Known:** `__FILE__` becomes relative, so the test cannot find its fake Atlas program. A missing Atlas CLI only skips a case | It fails when built without the cache, or not at `QFileInfo(cli).isExecutable()` | Logs of #1127, #1095, #1093 |
| `faifocode_approval_question_tests`: `onlyLocalClientsGetTheExactCopy` | Linux | On a machine that does not let FaifoEngine create isolated namespaces (`kernel.apparmor_restrict_unprivileged_userns` is 1): base 1 of 1, here 2 of 2 | `f683b4884` | **Known:** the test starts a background command, and the daemon answers `containment_unavailable`. It does not use `tests/daemon/LocalJobSupport.h` to skip there | It fails with another error code, or on a machine that can run background commands | Test runs of #1155 |

Fixed, but still seen on branches that lack the fix: `faifocode_machine_window_tests` crashed in
`twoWindowsShareOneSetOfLinuxMachines` while a real FaifoEngine was running. #1077 fixed it, so
merge `integration` first. A crash with #1077 in the branch is a new failure.

## Keep the list true

**Add a row** when a failure also happens on the base under the same conditions, with counts
for both sides, or when a measurement shows that the test or its environment causes it. Fill
every column and name a public source. Write "not measured", "not recorded", "guess" or
"unknown" where that is the truth. Leave out machine names, local paths and private links.

**Update the row** when you measure more. Do not add a second one for the same failure.

**Remove a row** in the pull request that fixes it, with counts before and after under the same
conditions, or when the test is removed. A few passing runs are not a fix: at 6 of 256, a hundred
passes in a row can still be luck.
