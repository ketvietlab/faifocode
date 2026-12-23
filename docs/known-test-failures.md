# Known test failures

Failures that happen without your change. Look here before you investigate one, then follow
[When to run what](testing.md#when-to-run-what).

**A row here is not permission to ignore a failure.** It tells you what to compare with. Name
the failure in your pull request with its row. If your change touches the code the test
covers, or the failure does not match the last column, compare it with the base as for any
other failure.

How to read the tables:

- Counts are failed runs of all runs. "Here" is the branch the source measured.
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
| `faifocode_managed_task_ipc_tests`: `mcpStartElectsOneDeliveryRoute`, `queued-*` rows | macOS, busy machine | Base 5 of 17, here 6 of 17. Earlier: 5 and 8 of 1,000 | `231f4f1dd`; not recorded for the earlier runs | **Guess:** the test allows 500 ms to accept a task, and a busy machine takes longer | A row that is not `queued-*` fails, or the task is listed and a later check fails. On Windows, #1130 fixed a 30-second wait that looked the same | #1138, #1115 |
| `faifocode_team_reply_tests`: `aHandoverIsAnsweredBeforeThePreviousOwnerLeaves` | Linux and macOS, busy machine | Linux: base 9 of 12, here 9 of 12. Earlier: 26 of 100 on both sides | `2de13beb2`; not recorded for the earlier runs | **Known:** the reply missed the test's 100 ms budget; 108 to 901 ms on the base. **Guess:** only load makes it slow; on quieter machines it failed 0 of 120 | It fails on an idle machine, or on something other than `total < replyBudgetMs` | Logs of #1127, #1115, #1084 |
| `faifocode_team_wait_tests`: `aLeadersWaitEndsQuietlyWhenAnotherTurnReachedTheLeaderMeanwhile` | Linux, busy machine | Base 9 of 12, here 10 of 12. Earlier, case not named: 4 of 10 on both sides | `2de13beb2`; not recorded for the earlier runs | **Unknown.** The leader gets two messages where the test expects one digest | It fails on an idle machine, or another case fails | Logs of #1127, #1115 |
| `faifocode_provider_deletion_tests`: `deletionBacklogCharacterization(1000)` | Linux and macOS, busy machine | Base 62 of 104, here 59 of 104, eight at a time. Single misses at 251, 252 and 271 ms | Not recorded | **Known:** one purge pass must finish in 250 ms, which depends on load. Alone it took 41 to 133 ms | It fails alone on an idle machine, or on anything but a time limit | #1115, #1095, #1093 |
| `faifocode_codex_session_isolation_tests`: `missingHistoryOrMcpNeverAcknowledgesAnEpoch(mcp-timeout)` | macOS | Once in a full run, then 0 of 3 alone. Once on macOS 26 in CI (case not named), then 0 of 136 on both sides | Not recorded | **Unknown.** The expected time-out warning was not logged | The message is not "Not all expected messages were received" | Logs of #1127, #1115 |
| `faifocode_chat_mermaid_tests`: `switchingToMermaidWhileStreamingIsSmooth` | macOS 15 and 26 in CI | Once on each. Repeated on macOS 27: 0 of 200 on both sides | Not recorded | **Unknown.** The GUI thread stalled for 330 and 533 ms; the limit was 270 ms | It repeats on one machine, or the moved-line check fails | #1094, #1115, run 51236299477 |
| `faifocode_runner_run_tests`: `retriedCleanUpLetsTheRunnerAcquire` | macOS | Here once in a full run, passed alone. Base not measured | Not measured | **Guess:** the test retries the clean-up after 50 ms, so on a busy machine it can finish before the test looks for the `draining` state | It fails alone, or outside the `draining` check | #1126 |

## Always, under a condition

| Test | Platform | Condition and measured failures | Base | Cause | A new failure if | Source |
| --- | --- | --- | --- | --- | --- | --- |
| `faifocode_agent_tests`: `compactCodeBlocks`, rows `dark-wide`, `dark-narrow`, `light-wide` | macOS | Run alone: 3 of 3. After `weeklyLimitFooter`: 0 of 3 | `421e66c4d`; also fails alone on `afe8e47bd` | **Known:** it depends on what ran before it. **Unknown:** what the earlier case prepares | It fails under `ctest` or in the [documented split](testing.md#split-the-agent-workspace-test) | This list, #1080, #1128 |
| `faifocode_agent_tests`: `builtInBrowserSkillFollowsBrowserTools` | All | Program started by hand without `FAIFOCODE_BROWSER_TOOLS_CONFIG`: 3 of 3. With it: 0 of 3 | `421e66c4d` | **Known:** the test refuses to use your own settings | The variable is set | This list, #1071 |
| `faifocode_agent_tests`, whole program | macOS, busy machine | Stopped at limits of 300, 400, 600 and 1,200 s; at 1,200 s, 243 cases had passed and none failed. Alone it takes 402 to 950 s | `integration`, commit not recorded | **Known:** more than 200 cases run one after another | The log has a `FAIL!` line, or one case stops making progress. [Split it](testing.md#split-the-agent-workspace-test) to find out | #1013, #1071, #1124, #1125, #1128 |
| `faifocode_macos_install_destination_tests`: `test_bundle_identity` | macOS | `TMPDIR` path of 14 to 24 characters: fails at all 6 lengths tried. 4 characters, and 26 to 70: passes | `e9d544278`, CMake 4.4.0 | **Known:** CMake wraps the message inside "old Lite editor", the text the test looks for | It fails with the default `TMPDIR` | This list, #1026, #1080 |
| `faifocode_atlas_live_runtime_tests`: `syntheticReadiness`, all 13 rows | Linux | Built with a compiler cache that makes paths relative: base 3 of 3, here 3 of 3. Built without it: passes | `eaa11ab5a` for two of the base runs; not recorded for the third | **Known:** `__FILE__` becomes relative, so the test cannot find its fake Atlas program. A missing Atlas CLI only skips a case | It fails when built without the cache, or not at `QFileInfo(cli).isExecutable()` | Logs of #1127, #1095, #1093 |
| `faifocode_daemon_usage_retention_tests`, whole program | Linux | Stops at a 600 s limit. With more time it passes, in 404 to 1,393 s | Passes on `eaa11ab5a` too, when given time | **Known:** it is slow, and slower beside other suites | A case fails, or it needs much longer than this alone | #1093, #1094, #1115, logs of #1127 |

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
