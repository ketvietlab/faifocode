# Testing

## When to run what

These rules say when to run a check and how to read a failure. They remove no check: what
a change must pass is still [Minimum verification](#minimum-verification) and `AGENTS.md`.
Before you investigate a failure, look it up in [Known test failures](known-test-failures.md);
rule 3 still applies to a failure listed there.

1. **A change builds and runs the related tests, not everything.** Build only the targets those
   tests need (see [Selective build](#selective-build)). The full
   suite (Pro and Lite) belongs to the promotion from `integration` into `develop`, not to
   development (see [Full suite](#full-suite)). If a later commit
   changes only tests or documentation, run what it changed and say in the pull request which
   results you reuse and the commit they come from. A later commit that changes anything else
   needs the affected checks again.
2. **When the integration branch moves after that run, check the overlap.** If it merges
   without conflicts and touches different code, make a trial merge, build it and run the
   related tests. If there is a conflict, or both sides changed the same code, rerun the
   checks for the affected part on the merged result.
3. **Show that a regression test fails on the old code, and compare every remaining failure
   with the base.** Run the failing test on the base commit under the same conditions
   (machine or runner image, build type, environment, load, alone or in a suite) and give the
   run counts for both sides, such as "5 of 17 on the base, 6 of 17 here". One pass does not
   clear a failure, and one failure on the base does not explain an intermittent one. Repeat
   the failing test, not the whole suite. When you put the fix back, `touch` the file or use
   `git checkout`, then build again: ninja does not rebuild a file restored with its old
   modification time, and the next run tests the old build.
4. **Code that reads text written by an agent must block when it does not understand it.**
   Agents vary wording, Markdown, JSON layout and line breaks, so a few hand-picked examples
   are not enough. Generate the test cases by combining those variations, and run at least one
   test through the actual tool the agent calls. See `faifocode_team_severities_tests`
   for wordings that must block a review, and its `theToolTakesOnlyANoteAsTheRecord` for a
   test that goes through `team_task_update`.

### Selective build

Choose the related tests first, then build exactly those targets. `cmake --build --preset dev`
without `--target` builds the app and every test, so do not use it to check a change:

```sh
cmake --preset dev
cmake --build --preset dev --target faifocode_team_done_tests faifocode_team_merge_tests
ctest --preset dev -R '^(faifocode_team_done_tests|faifocode_team_merge_tests)$'
```

- The build and `ctest` name the same tests. `ctest` reports a selected test whose program was
  not built as `Not Run`: add its target, do not build everything.
- The build brings in the libraries and helper programs a target depends on. A test that starts
  another program needs `add_dependencies` on it; fix that instead of building everything.
- For a shared header, a wire contract or CMake wiring, the related tests are those of its
  consumers. Search `tests/` as well as the modules for files that include the header or use the
  changed names, and build and run those tests.
- A changed file that no related test compiles still needs the target that owns it. Build the
  app only to run it, package it or check it on screen.
- Name the targets you built in the handoff. The full build runs in CI on the promotion pull
  request; a target outside your selection that no longer compiles shows up there.

Use an unfiltered build only when the user asks or a release or packaging step needs it.

#### Private lessons

In a standalone daemon build, build `faifocode_private_lessons_tests` and
select it with `ctest --preset daemon-dev -R '^faifocode_private_lessons_tests$'`.
The test uses a temporary owner state directory and controlled authority,
clock and evidence callbacks. It covers scope and destination isolation,
ranking, conflicting matches, approval and expiry, evidence changes and
recoverable deletion. It starts no provider or daemon process.

Build and run `faifocode_repository_facts_tests` as well for authenticated
Memory IPC. Its offline Codex fixture switches accounts between reading a
lesson and checking the response. It covers Prefix disabled, linked
worktree scope, agent and forwarded callers, and private receipt removal.
The fixture captures a summary and a separate evidence item at the provider
boundary and verifies the assistant's quotation is available through owner
IPC. It checks that the shared journal excludes that quotation and that an
exposure marker survives interrupted access and forgetting. A separate
fixture checks the single reservation, including a one-token boundary.
The owner fixture also exercises turn retry after a refused preparation,
account changes after delivery, a forget during provider preparation, and
paired Codex compaction notifications on a private thread. It verifies that
blocked turns make no provider request and that a clean chat can continue.

#### Repository prefix pilot

Select `faifocode_repository_prefix_fixture_tests` and
`faifocode_repository_prefix_treatment_tests` with CTest to verify the disabled
capture, four-arm panel, negative controls and release gates. The tests use
Python, local Git and temporary synthetic worktrees. The native recovery checks
are in `faifocode_repository_facts_tests` and
`faifocode_optional_context_journal_tests`. The pilot fixture documents the
report command and its synthetic results.

## Full suite

The full suite is `ctest --preset dev` (Pro) and `ctest --preset lite-dev` (Lite), unfiltered.
Do not run it while developing, neither per change nor on `integration`, unless the user asks.
CI runs the suites on the promotion pull request from `integration` into `develop`, on the
systems of the [matrix](#ci-operating-system-matrix). A change without a full run is not
incomplete. Its handoff names the tests it ran. Selective builds, the secret scan, required pull
request CI, the CI of `develop` and `main` and the release gates still apply.

When an agent team runs out of work, its leader does not run the suite locally. The leader opens
the promotion pull request and waits for its CI. If it fails, the leader closes the pull request,
and the fixes go through `integration` with their related tests before a new promotion. The steps
are in [Promotion](release-process.md#promotion). They take the place of a
final local run by the leader (ADR 0114).

### Split the agent workspace test

`faifocode_agent_tests` is one program with more than 200 test functions. Alone on macOS it
takes 7 to 16 minutes, and on a busy machine it can pass 20. To finish sooner, build
`dev` and run it in three parts from the repository root (tried on macOS, not yet on Linux):

```sh
AGENT_TESTS=${AGENT_TESTS:-build/dev/faifocode_agent_tests}
OUT=$(mktemp -d)
# compactCodeBlocks fails unless weeklyLimitFooter runs before it, so that pair goes first.
{
  printf '%s\n' weeklyLimitFooter compactCodeBlocks
  QT_QPA_PLATFORM=offscreen "$AGENT_TESTS" -functions | sed 's/()$//' |
    grep -vxE 'weeklyLimitFooter|compactCodeBlocks'
} > "$OUT/functions"
for PART in 1 2 3; do
  (
    export QT_QPA_PLATFORM=offscreen FAIFOCODE_DISABLE_DAEMON_AUTOSTART=1
    export FAIFOCODE_BROWSER_TOOLS_CONFIG="$OUT/browser-$PART.json"
    export FAIFOCODE_COMPUTER_TOOLS_CONFIG="$OUT/computer-$PART.json"
    export FAIFOCODE_COMPUTER_DIR="$OUT/computer-$PART"
    "$AGENT_TESTS" $(awk -v part="$PART" '{ line[NR] = $0 }
      END { for (i = 1; i <= NR; i++) if (int((i - 1) * 3 / NR) + 1 == part) print line[i] }' \
      "$OUT/functions") > "$OUT/part-$PART.log" 2>&1
    echo "part $PART: exit $?"
  ) &
done
wait
grep -hE '^(FAIL!|Totals)' "$OUT"/part-*.log
echo "Logs: $OUT"
```

Tried on a busy Mac, the parts took 383, 161 and 130 seconds, so the whole program finished in
under 7 minutes instead of about 11, with no false failure.

The run passes when all three parts report `exit 0` and there are three `Totals` lines. A
missing `Totals` line means that part crashed or was stopped.

Four cases fail falsely in a split made another way:

- `compactCodeBlocks`, rows `dark-wide`, `dark-narrow` and `light-wide`, when no earlier
  function prepares it. The command above keeps it behind one that does.
- `builtInBrowserSkillFollowsBrowserTools`, when `FAIFOCODE_BROWSER_TOOLS_CONFIG` is not set.
  `ctest` sets it, and so does the command above.

If any other case fails only in a split, treat it as a real failure until rule 3 says otherwise.

## Repository fact controls

Build `faifocode_repository_facts_tests` and `faifocode_daemon_worktree_context_tests` from the
Pro or headless daemon development preset. Run both targets through CTest. The facts fixture
builds small temporary Git repositories, drives the local owner protocol, and exercises stale
approvals without invoking a provider.

## Default suite

The default suite is deterministic, headless, and must not consume model quota. These commands
build and run all of it; for a change use a [selective build](#selective-build):

```sh
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
```

Structured decision replies (ADR 0112) run `faifocode_awaiting_reply_tests` and
`faifocode_daemon_worktree_context_tests` against fake providers and
`faifocode_desktop_transcript_window_tests` for live action projection. Cover a request
made after switching the next Codex turn's checkout, and a Stop while the decision
reply is queued behind provider initialization. Cover a failed Stop write, restart
after Stop, and a replacement prompt while the same provider is still initializing.
Exercise Codex and ACP on shared and isolated transports. Release delayed setup
after Stop, verify stale callbacks never send the stopped reply, and verify the
same replacement command can be retried after a shared ACP pre-journal refusal.

Team provider switch (T-2, `team.provider.set`): run `faifocode_team_provider_switch_tests`
with the team protocol, remote, flow and agent-tools fixtures and the provider handoff
tests (`faifocode_daemon_claude_adapter_tests`, `faifocode_turn_acceptance_tests`). It runs
whole-team Codex → Claude and back, a chosen part of the team, a switch held while a turn
waits for an approval, the Codex and Cursor reviewers' Full access, Full access given with
the switch only when acknowledged (T-3), a provider that is not installed
and a member in a switched worktree moving to Cursor, against the scripted fake providers
only. `faifocode_acp_worktree_switch_tests` moves a Cursor conversation between worktrees:
each move starts a fresh Cursor session in the new worktree with the transcript note, never
loading the session it left, and a conversation that moved on Codex hands off to Cursor where
it is. `faifocode_team_provider_dialog_tests` covers the Change provider… dialog asking for
Full access for a Cursor reviewer or a leader that reviews.

Team route tools (ADR 0130): run `faifocode_team_routing_tools_tests` together with
the team risk-policy, agent-tools, agent-tasks, protocol and local/remote team
fixtures. The positive case uses temporary real Git objects → the actual bounded
prose-reflow producer → the runtime receipt store → coordinator policy. Unsupported
semantics, forged facts/IDs, wrong actors, dirty/stale revisions and user-client
impersonation fail closed. It starts no real provider and executes no repository
scripts. Real Git attack fixtures set `diff.ignoreSubmodules=all` to conceal an
added gitlink, or replace the base tree to conceal an authentication-code change.
The producer must reject both complete deltas and the authenticated tools must
issue no receipt or low-risk route. A shared host header/build-wiring change also builds and runs
the tests of its other consumers; focused fixtures alone do not cover them.

Ready/completion consumption (ADR 0134) also runs the team task, merge and done
suites. Cover actual host origin pinning, same-head/branch PRs in another
repository, changed origins, fresh versus stale acceptance, generic state/hash
assertions, legacy documents, intentional local-user override, and normal
independent-review/finding-resolution acceptance. Preserve the pre-fix failures;
a fake-host policy pass alone does not validate the runtime origin adapter.
`faifocode_team_acceptance_tests` runs the team events that keep or withdraw an
acceptance, `faifocode_team_acceptance_record_tests` its stored form (with records
written by the daemon before version 2, under `tests/daemon/fixtures`), and
`faifocode_team_completion_read_tests` a git that does not answer. A new stored key
of a task or team must be sorted in the record test and in ADR 0134.

Verified PR cleanup (ADR 0140) runs the Team Engine completion, Git-only merge,
team storage, managed task IPC, worktree activity and Codex, Claude, Cursor and Copilot
adapter fixtures. Cover the accepted source branch after a squash and remote
ref deletion, a later local or detached head immediately before Git removal,
interrupted removal, scoped reconciliation,
origin and common-directory probe timeouts, and path reuse. SQLite write failures
cover dispatch fencing, receipt recovery and retry exhaustion across restart. The leader's
command, its reminders and the records of older daemons are in `faifocode_team_storage_tests`;
closing idle provider processes and naming foreign ones in
`faifocode_worktree_removal_host_tests`. Provider tests use scripted fakes. Shared host and provider wiring also builds and
runs the tests of its consumers in addition to the focused ones.

Relay probe (`faifoctl probe`): run `faifocode_relay_probe_tests`. It uses loopback servers
made by the test (plain HTTP, TLS with a throwaway self-signed identity, a hand-made h2 answer
and a WebSocket server that drops a connection) and covers a successful sample, a timeout, a
reset and a refusal, connection reuse, the refusal of an interval below one second, a missing
token, and a WebSocket drop followed by a reconnection. It contacts no real endpoint.

The suites on a TLS loopback server (`faifocode_relay_probe_tests` and the two stalled-transport
suites) run on Secure Transport on macOS, also where Qt has OpenSSL, because the app and its
engine ship with that backend alone; each prints the backend it uses. Secure Transport trusts a
test certificate only if it names the `serverAuth` use, and as a server it does not select an
ALPN protocol, so the h2 cases talk to an OpenSSL server (`tests/daemon/TlsTerminator.h`).

The app's pairing QR on Windows and Linux is checked module by module against the
encoder by `faifocode_pairing_qr_code_tests`, which builds on macOS too.

Terminal device pairing (`faifoctl pairing create --qr`) runs
`faifocode_pairing_terminal_qr_tests` with a synthetic daemon and pseudo-terminal
on Unix. It checks the old JSON and runner modes, one create call per ticket, option
scope, malformed replies, and the exact column limit with a four-module quiet zone.
For independent decoder verification, install the test tool `zbarimg` and run
`python3 tests/daemon/PairingTerminalQrTest.py build/daemon-dev/faifoctl --decoder zbarimg`.
This reconstructs an image from the terminal cells and compares the decoded bytes
with the original synthetic link. On Windows the test of the same name is
`PairingTerminalQrWindowsTest.cpp`: it prints into a console screen buffer and checks
every cell and its colours, the exact column limit, and a redirected output. Verify
the iPhone scanner separately when an authorized test device and pairing environment
are available.

Every Pro/daemon ctest test runs with `QT_QPA_PLATFORM=offscreen`: `faifocode_tests_offscreen()`
(`cmake/OffscreenTests.cmake`) sets it for each test in `tests/` and `tests/daemon/`, over the
test's own environment and the shell's, so a test run never opens windows on the screen. A
test binary run directly needs it exported. This override does not cover Lite tests in
`core/`. On Windows the same function also sets `QT_QPA_FONTDIR` to the system font
directory: Qt's offscreen platform has no fonts there, so text and layouts would measure
nothing like the app. A test binary run directly on Windows needs both variables, and
its own organization name before it uses `QSettings` (`tests/daemon/TestSettings.h`):
without one, Windows drops every write. The Pro desktop build and tests run on
macOS and Windows (see the matrix below); Release characterization runs on macOS.
Linux Pro desktop packaging is restored on native Ubuntu 24.04 amd64/arm64 through
the shared package recipe. The headless daemon, browser regression and design
evidence checks still run on Ubuntu. Integration PRs have the public-tree guard;
Linux packaging PRs additionally run the native ARM build-only job. Other native
integration builds and branch-push builds remain local; run the targets for the area you changed before pushing
and list them in the pull request. CI runs on promotion pull requests into
`develop`, on pull requests into `main` and on pushes to `main`; a newer commit
cancels the obsolete run. See `docs/release-process.md`.

### CI operating-system matrix

`build.yml` calls `os-suite.yml` once per edition and OS. Its `build` job
compiles the suite once, on the oldest runner of the set so the binaries load
on the newer ones, and uploads the build tree (without object files or static
libraries) as a one-day artifact. `test-shards` test jobs per runner version
(`fail-fast: false`) restore the same Qt and Node, unpack the tree and run
`ctest` with `QT_QPA_PLATFORM=offscreen`, each on its share of the suite. A
`tests-passed` job reports one result for the whole matrix. Once every suite of
the run has passed, the `remove-build-trees` job of `build.yml` deletes the
`build-*` artifacts. After a failed or cancelled job they stay, so the failed
jobs can be run again within a day; after that, run all jobs again.

The macOS Pro build configures `Python3_EXECUTABLE` as the checked-in
`packaging/macos/ci-python3` launcher. CTest keeps this workspace-stable command
instead of a build runner's versioned Python toolcache path. The launcher resolves
`python3` from the executing runner's PATH and preserves arguments and exit codes;
the test job checks that interpreter before CTest. This applies to the signing CLI,
team translation catalog and SSH transaction fixtures, without altering their
assertions or platform skips. `python3 tests/packaging/test_ci_python_launcher.py`
checks configuration with one interpreter and execution after it is removed and
replaced on PATH, plus missing-interpreter and child failure/skip behavior.

| Job | Built on | Tested on |
| --- | --- | --- |
| `lite-linux` | `ubuntu-22.04` | `ubuntu-22.04`, `ubuntu-24.04` |
| `lite-macos` | `macos-15` | `macos-15`, `macos-26` |
| `lite-windows` | `windows-2022` | `windows-2022`, `windows-2025` |
| `pro-macos` | `macos-15` | `macos-15`, `macos-26`, 16 shards each (serial CTest) |
| `pro-windows` | `windows-2022` | `windows-2022`, `windows-2025`, 8 shards each (serial CTest) |

The `pro-macos` build job has a 90-minute limit for runner setup, a cold build
and the build-tree upload.

`pro-windows` builds the whole Pro tree (app, FaifoEngine, `faifoctl` and every
test target) with MSVC. What differs from the other jobs:

- Qt 6.11 for Windows sits in a repository layout that the latest released
  aqtinstall (3.3.0) cannot read, so the job passes `qt-aqt-source`: aqtinstall
  from its upstream repository at a full commit SHA. Drop the input once a release
  reads the layout.
- OpenSSL 3 is the build Qt publishes (`qt-tools`), as in
  `tools/windows/install-toolchain.ps1`; `OPENSSL_ROOT_DIR` and its `bin` on
  `PATH` are set in both the build and the test jobs.
- Python is one exact version on every runner of the set, because the script
  fixtures start it by the path the build recorded.
- The checkout turns line-ending conversion off (see
  [development](development.md), Windows).
- The test jobs set `QT_FORCE_STDERR_LOGGING=1`. Without it Qt writes a QtTest
  report only to the debugger when the process has no console, and a failing test
  prints nothing.
- `tests/ci-excluded-windows.txt` names the tests the job does not run, one per
  line with its reason. Only single tests are listed, never a label or a pattern,
  and a name that the suite no longer has fails the job. Remove a line in the change
  that fixes its test.

`faifocode_agent_tests` takes about 15 minutes on some Windows machines, so these
jobs run CTest with `--timeout 1800`.

A green `pro-windows` run does not cover what the macOS job covers. CMake leaves
these out of a Windows tree, so they are not in the exclude list:

- tests of platform code Windows does not have: the runner app, peer, pairing and
  run suites, macOS packaging, signing, keychain and autorelease tests. The
  libraries in `modules/runner` are covered: the pairing, protocol and snapshot
  store tests run there, and `faifocode_credential_dpapi_tests` covers the store
  that takes the Keychain's place;
- the native job executor tests (POSIX executor; `faifocode_native_job_windows_tests`
  covers the Windows one), and in `faifocode_managed_task_ipc_tests` the GitHub
  wait rows, whose fake `gh` is a `/bin/sh` script. The other managed task tests
  and the managed background end-to-end test run there, with
  `faifocode_task_command_fixture` as the job's command (`tests/daemon/TaskCommands.h`);
- the daemon runner link and peer session runner tests: the daemon's side builds
  on Windows, but the other end of each test is code from `apps/runner`, which
  does not;
- the journal query audit, which is added only where CMake finds a system SQLite;
  the Windows CI image has no SQLite development files;
- the Linux probe wait test (cgroup).

Two registered tests do not run there either:
`faifocode_claude_sidecar_posix_tests` is disabled on Windows in
`tests/daemon/CMakeLists.txt`, because those sidecar files spawn POSIX helpers and
assume POSIX paths and shells, and `faifocode_ssh_install_transaction_tests` skips
itself anywhere but Linux.

### Workflow artifacts

These rules apply to every workflow, including the ones on temporary `ci/*`
branches, which run their own copy of the workflows:

- Do not upload installers, packages or other binaries meant for users. Upload
  the records about them: SBOMs, metadata, checksums.
- Build output that later jobs of the same run need is kept for at most one day.
  The build trees are deleted once those jobs have passed. The unsigned test
  MSIX of `pro-windows` (below) is such input too; it expires after its day.
- The compiler objects that `integration` stores for later runs
  (`compiler-cache-*`) are kept for 14 days.
- Every `upload-artifact` step sets `retention-days`.
- Delete a `ci/*` branch when its work is done.

`tests/ci/test_upload_artifacts.py` holds these rules. The `public-tree` job runs
it on every pull request into `integration`, `develop` and `main`. It reads every
`.yml` and `.yaml` file under `.github`, workflows and composite actions alike,
and fails when an `upload-artifact` step has a name or a path line that is not on
its `ALLOWED` list, has no fixed `retention-days` within the limit of that name,
or when a file cannot be parsed. It needs PyYAML, which the ubuntu runners have.

To keep a new artifact, or a new path in an existing one, add it to `ALLOWED` in
the same pull request as the workflow step, with the name pattern, each path line
as written in the workflow and the longest retention. The entry must follow the
rules above.

The test cannot stop a `ci/*` branch that is run by hand without a pull request:
that branch runs its own workflows and nothing checks them.

### Windows Store package in CI

`pro-windows` also packs the MSIX (`--target msix`, which runs
`VerifyStagedTree.cmake` and the component SBOM check on its staging folder) in
its build job. `msix-smoke` jobs on `windows-2022` and `windows-2025`, with no Qt
or compiler set up, then run `tools/ci/msix_smoke.ps1`. The job fails when the
package cannot be packed or installed, or the installed app:

- shows no main window (its menu bar, so an error box does not count) within
  120 seconds, or exits within 30 seconds of showing it;
- does not start the bundled FaifoEngine from the package, or `faifoctl status`,
  through its execution alias, gets no answer from it;
- shows no provider summary from FaifoEngine in Settings > Providers.

It also fails when the screenshot of the main window or of Settings > Providers
cannot be saved. The screenshot of a failure is best effort.

The script signs the package with a certificate it makes on the runner, with a
key that cannot be exported, and removes it afterwards (`tools/ci/msix_package.ps1`). The job keeps
screenshots, logs (including the loaded graphics modules) and the package's
SHA-256 for 14 days. The unsigned package is an artifact for one day; it is test
input, not a release. The script refuses to run outside CI.

A green `msix-smoke` does not cover: the package as signed and delivered by the
Store, Store updates, upgrading or uninstalling over user data, ARM64, a machine
with a GPU, a machine without Git or Node, editing, Git or terminal actions in
the installed app, or a turn with a real agent. The walkthrough below covers some of
these.

### Store walkthrough

`.github/workflows/store-walkthrough.yml` runs only by hand, before a Store
submission. It builds the Store package from the chosen ref as `pro-windows`
does, then runs `tools/ci/msix_walkthrough.ps1` on `windows-2025` and
`windows-11-arm` (the x64 package under emulation), each twice: `full`, and
`bare`, which first hides Git, Node and PowerShell 7. No sign-in, no agent, no
quota. The script refuses to run outside CI.

```sh
gh workflow run store-walkthrough.yml --ref <branch>
gh run list --workflow store-walkthrough.yml --limit 1
gh run download <run id> --pattern 'walkthrough-evidence-*' --dir <empty folder>
```

GitHub offers a manual workflow only once its file is on the default branch.
Before that, run it from a temporary `ci/*` branch with a `push` trigger added.
The jobs have passed that way; `gh workflow run` itself has not been tried. A run
takes about 35 minutes, most of it the package build.

It checks that the installed package carries no Claude, then: first launch,
opening a folder, editing and saving, searching in the folder, a command in the
terminal, dark, light and follow-Windows appearance, Settings > Providers with no
agent, the Help menu and "Report a Problem". `full` also views a diff, stages and
commits; `bare` also checks what Source Control says without Git. A failed step
is recorded and the next one runs; the job fails at the end. Each job keeps a
screenshot and the on-screen texts per step, `log.txt` (Windows version, package
version, source commit, what is on `PATH`, PASS or FAIL per step) and
`msix-sha256.txt` for 14 days. Read the screenshots too: a step passes on what
UI Automation reports, and nothing judges the layout.

It does not cover: the file you upload (it builds its own), the Store's signature
and delivery, updates, an upgrade or uninstall over user data, a GPU, display
scaling, or a turn with a real agent.

### Sidecar tests never reach the installed Claude

FaifoEngine names the user's installed pair in `FAIFOCODE_CLAUDE_PAIR` and
`FAIFOCODE_CLAUDE_EXECUTABLE`, so a shell an agent opens can carry them. A test that starts the
sidecar with a fake SDK imports `tests/daemon/claude-sidecar/no-real-claude.mjs`, which removes
both. `real-claude-trap.test.mjs` runs the other sidecar tests with a trap pair in those
variables and fails if one loads it. The sidecar also removes them from its own environment
once read, so Claude and its commands do not inherit them.

### Claude pair with the real packages

`tests/daemon/claude-real-pair` runs the sidecar with a real Claude Agent SDK and Claude Code
against a local stand-in for the API: no account and no quota. It is not registered with CTest
because it needs the packages. Install each listed pair of
`apps/daemon/src/providers/claude/claude-pairs.json` with the command FaifoCode shows, into an
empty folder, then:

```sh
FAIFOCODE_REAL_CLAUDE_PAIR=<folder of the current pair> \
FAIFOCODE_REAL_CLAUDE_OLDER_PAIR=<folder of the older pair> \
node --test tests/daemon/claude-real-pair/real-pair.test.mjs
```

Run it on macOS, Linux and Windows before adding a pair to the list. An entry records the
SHA-256 and size of the program per platform, and one SHA-256 over the SDK package's files
(`claude::treeDigest`).

### Test labels, costs and CI shards

`faifocode_label_tests(<area>)` (`cmake/TestLabels.cmake`) labels every test of
its directory `desktop`, `daemon`, `runner` or `packaging`. `tests/test-costs.txt`
lists measured durations of the longer tests. Each becomes the test's CTest
`COST`, so long tests start first, and a test of 30 seconds or more is also
labelled `slow`:

```sh
ctest --preset dev -L daemon       # one area
ctest --preset dev -LE slow -j4    # quick pass without the slow tests
ctest --preset dev -L slow         # only the slow ones
```

A sharded CI job runs `tools/ci/shard_tests.py plan`, which reads the tests
and costs from the build tree (`ctest --show-only=json-v1`), puts the longest
first, each into the shard with the least total cost (unlisted tests count 3
seconds), and prints the name regex of its own shard. Every shard plans from
the same tree, so all tests run exactly once. The Pro suite runs serially on one
runner for about 35 minutes. On 16 shards each takes about as long as its
longest test, and more shards would only add the 3 to 4 minutes of setup per
job. Each test job keeps its `CTestCostData.txt` as a `test-costs-*` artifact
for 14 days. When the shards drift apart, refresh the file from a run's
artifacts or a local tree:

```sh
python3 tools/ci/shard_tests.py costs path/to/CTestCostData.txt... > tests/test-costs.txt
python3 tests/ci/test_shard_tests.py
```

The public-tree workflow runs `tests/ci/test_shard_tests.py` on every pull
request.

`linux-daemon` runs ten shards, and each one compiles only what its own tests
need: `shard_tests.py targets` prints every default Ninja target except the
executables named after tests of other shards that no CTest entry of this shard
names, so each shard builds the product and its share of the test executables.
A test that runs another test's executable without naming it in its CTest entry
therefore needs `add_dependencies` so that executable is built in its shard.
Only the last shard stages, checks and packages the daemon. The limit is 35
minutes per shard. On a single runner, slower runs needed 33 to 46 minutes to
build and test.

The FetchContent cache (`.cache/fetchcontent`, sources only, without the
`*-build` directories) is keyed on the suite, OS, architecture, compiler
version, Qt version and the hash of the files that pin dependencies
(`core/cmake/Dependencies.cmake`, `KetFonts.cmake`, `ThemeInput.cmake`,
`cmake/WebRtc.cmake`, `cmake/Sparkle.cmake`) and the Claude sidecar
`package-lock.json`. Keying it on every CMake file stored a new 350 MB entry
per build change and evicted compiler objects from the repository's 10 GB
Actions cache. Compiler objects go through sccache in every
C++ job: the OS suites, `linux-daemon`, and the Linux package build, which
mounts the runner's static sccache into its container. The root
`CMakeLists.txt` sets the launcher before any target; set only from `core/`, it
missed the Pro targets created before `core/` (667 of 2,037 objects).

`tools/ci/compiler_cache.sh` keeps those objects in one workflow artifact per
job, `compiler-cache-<job>`, for 14 days. Only runs of the `integration` branch
of this repository store them; every branch and pull request, forks included,
reads the newest one, and `main` compiles without them. The Actions cache cannot
do this: a branch reads only its own entries and those of the default branch.
Without a stored artifact, or when it cannot be read, a job compiles everything.
`compiler-cache.yml` starts `build.yml` on `integration` every night with
`compile-only`, which stores the objects and runs no tests. This schedule starts
once `compiler-cache.yml` reaches the default branch. A promotion pull request
can restore objects from `integration` but does not publish them. To seed the
cache before the first scheduled run:

```sh
gh workflow run build.yml --ref integration -f compile-only=true
```

`tests/ci/test_compiler_cache.py` runs on every pull request.

`cache-cleanup.yml` deletes cache entries no later run restores, with
`tools/ci/prune_caches.py`: every entry of a pull request when it closes, and
daily (or on `workflow_dispatch`) the entries of any closed pull request plus
each FetchContent or npm entry that a newer entry of the same key family on the
same ref supersedes. Qt installs are left to GitHub's LRU
eviction. `python3 tools/ci/prune_caches.py --repo <owner/name> --dry-run`
lists what it would delete; `tests/ci/test_prune_caches.py` runs on every pull
request. CTest files hold absolute paths, so the build job
records the checkout, Qt and Node paths in `build/ci-paths.txt` and each test
job fails with a named mismatch, instead of running stale or missing binaries,
when a runner image puts any of them elsewhere. Node is pinned to an exact
version for the same reason. No job in the matrix uses provider quota.

### Secret scan

The `secret-scan` job of the `public-tree-hygiene` workflow runs
[gitleaks](https://github.com/gitleaks/gitleaks) on every pull request. It reads
the changes, new file names and messages of the commits the pull request adds,
including edits made while merging, and prints the rule, file, line and commit of
a finding, never its value. When a file name may hold the value, the name is left
out too. A secret that a later commit removes still fails. Editing or removing a
file that is already on the base does not report its name. To run the same scan
before pushing, install gitleaks 8.30.1 and Git 2.35 or later:

```sh
python3 tools/ci/scan_secrets.py origin/integration HEAD
python3 tests/ci/test_scan_secrets.py
```

When it reports something:

- **A real secret, or you are not sure:** do not push. If it is already pushed,
  revoke it first, because it stays public after the commit is changed. Then report
  it privately (`SECURITY.md`), and do not add it to an allowlist.
- **A false positive:** make the value look less like a secret, for example by
  building it while the test runs. If that is not possible, add the printed
  fingerprint to `.gitleaksignore`, with a comment saying why it is not a secret.
  A value that is regenerated in the same field gets an entry in `.gitleaks.toml`
  instead, limited to one rule, one file and the shape of that line. Do not exclude
  folders. `gitleaks:allow` comments have no effect here.

A fingerprint is `commit:file:rule:line`. It names a commit, so it changes when
the branch is rebased. The scan does not read text inside images, archives or
other binary files, and it only knows the formats gitleaks has rules for. To
update gitleaks, change the version and the
SHA-256 in the workflow together, using the checksum file of that release.

### Dependency scan

The `dependency-scan` workflow asks [OSV](https://osv.dev) (through osv-scanner)
and, for Qt, the [NVD](https://nvd.nist.gov) about every npm package in the two lock
files and every third-party version listed in `packaging/components.json`. It
builds nothing. It runs on a pull request that changes one of those files, and once
a day on `integration`, because a new vulnerability appears without a change here.

| Result | Meaning |
| --- | --- |
| `VULNERABLE` | Score of 7.0 or more, or no score. Fails |
| `EXCEPTION` | Would fail, but has an entry in the exception list |
| `NOT CHECKED` | The database did not answer, or no longer reports an old version known to be vulnerable. Never counts as clean. Fails, except that an unreachable NVD only warns on a pull request |
| `NOT TRACKED` | No database follows this component, so its releases must be read by hand |

Code hidden inside another component is always listed as `NOT TRACKED`: Chromium in Qt
WebEngine and the libraries linked into the Claude CLI. They are the `untracked` entries of
`packaging/components.json`. Embedded data, such as color themes, has no code to look up
and is not printed.

To run it before pushing, install osv-scanner in the version that
`tools/ci/install_osv_scanner.sh` pins:

```sh
python3 tools/ci/scan_dependencies.py source --require-all
python3 tests/ci/test_scan_dependencies.py
```

When it reports something:

- **A fixed version exists:** upgrade. For a pinned component, change the version in
  the build file and in `packaging/components.json` together; the scan refuses a
  list that no longer matches the build.
- **No fixed version, or the vulnerable code is not used:** add `id`, `component`,
  `reason` and `expires` (90 days ahead at most) to
  `tools/ci/dependency-exceptions.json`. An expired entry fails again. This file is
  public: if the vulnerability can be reached in the application, leave that out and
  report it privately (`SECURITY.md`).
- **`NOT CHECKED`:** run the job again later. Do not add an exception for it.

GitHub mails a failed daily run to the account that last changed the `cron` line of
the workflow, if that account has Actions notifications on. Nobody else is told, so
look at the workflow's page before a release. The daily run starts only once the
workflow is on the default branch, and GitHub turns it off after 60 days without
activity in the repository.

The versions of libraries that come from the build machine, such as OpenSSL on
macOS, are not in the source tree. They are checked from the SBOM of a package:
`linux-pro-packages.yml` does it for the deb and the AppImage in its `scan-sbom` job, the
other packages are scanned by hand; see [Release process](release-process.md#component-sbom).
The NVD can take weeks to add the affected
versions to a new entry, so an empty answer for Qt is weaker than one from OSV.

### Lite on a local Windows machine

`tools/windows/win-run.sh` (see `docs/development.md`, Windows) runs the Lite
suite on a Windows build machine with MSVC 2022 and Qt 6.11:
`cmake --preset lite-dev`, `cmake --build --preset lite-dev`, then
`ctest --preset lite-dev -j4 --timeout 180`. All 28 Lite tests pass on Windows.
The two tests that start real `cmd.exe` shells (`faifocode_pty_backend_tests`,
`faifocode_terminal_tests`) are `RUN_SERIAL` there, because a cold shell start can
exceed their wait windows when it competes with the rest of the suite.

Terminal links have `faifocode_terminal_links_tests` (finding them in a session, the rule for what
opens) and `faifocode_terminal_link_pointer_tests` (hovering and clicking in the view). Both record
the addresses that would open, so no browser or application starts.

macOS also runs `faifocode_terminal_app_tests`,
`faifocode_terminal_profile_app_tests`,
`faifocode_terminal_inspector_tests`, the tab label tests
(`faifocode_terminal_tab_label_tests`, `faifocode_terminal_location_app_tests`), the split pane
tests (`faifocode_terminal_pane_tree_tests`, `faifocode_terminal_pane_area_tests`,
`faifocode_terminal_pane_window_tests`), the tests of Close Other Tabs and Close Tabs to the
Right (`faifocode_terminal_tab_closing_tests`), the window group tests
(`faifocode_terminal_window_layout_tests`, `faifocode_terminal_window_groups_tests`), the Resume
tests (`faifocode_terminal_resume_files_tests`, `faifocode_terminal_resume_tests`),
`faifocode_terminal_scripting_tests`, `faifocode_terminal_attention_tests` and
`faifocode_secure_keyboard_entry_tests`, which are built only on Apple platforms. The last one
counts fake secure input calls and never turns the real one on, and the attention tests use a fake
notifier, so no notification reaches the desktop. The scripting tests run real AppleScript that
their process sends to itself, which needs no Automation permission; control
from another app has to be checked by hand. Run the suite there with
`QT_QPA_PLATFORM=offscreen ctest --preset lite-dev -j4`.

Linux also runs `faifocode_freedesktop_notifier_tests`, which starts its own
`dbus-daemon` with a stand-in for the notification service. It never uses the session bus of
the user and is skipped when `dbus-daemon` is not installed.

Two cases inside `faifocode_preview_tests` are skipped on Windows (QTest `SKIP`,
which CTest does not list): `discoversMmdcInstalledByNvm` (the nvm layout and
`HOME` are POSIX only) and `rendersMermaidAndOpensThePopup` (its fake `mmdc` is
a `/bin/sh` script). Windows `mmdc` discovery and rendering are not covered yet;
a Windows version of the first test must set `USERPROFILE`, which
`QDir::homePath()` reads on Windows, alongside `HOME`.

Open, edit and save, Git status and the Markdown preview are covered by
automated offscreen tests that ran on Windows: `faifocode_lite_window_tests` (a
real Git repository opened in the window), `faifocode_tests` document save,
`faifocode_editor_file_refresh_tests`, `faifocode_git_tests`,
`faifocode_git_changes_panel_tests` and `faifocode_preview_tests`. Theme includes
from a UNC share (`\\localhost\C$`) run in `faifocode_theme_input_tests`. The
case with a filesystem root as the source (`C:\` or `/`) writes a scratch
directory there, so it runs only with `FAIFOCODE_TEST_WRITE_FILESYSTEM_ROOT=1`
and is skipped otherwise. Rendering Mermaid needs the external `mmdc` tool.

Launching the app for a smoke check needs a desktop. An ssh session has none,
so the default `windows` Qt platform plugin aborts at startup. Deploy the
offscreen plugin next to the executable and use the review capture (see
`docs/design-system.md`):

```bat
windeployqt --no-translations --compiler-runtime build\lite-dev\core\FaifoCode.exe
copy %QT_ROOT%\plugins\platforms\qoffscreend.dll build\lite-dev\core\platforms\
set QT_QPA_PLATFORM=offscreen
set FAIFOCODE_CAPTURE=smoke.png
build\lite-dev\core\FaifoCode.exe <repository-folder>
```

The Debug executable is `core\FaifoCode.exe` and needs the OpenSSL `bin`
directory on `PATH`. A capture of a folder holding a Markdown file and a Git
repository shows the Markdown preview, `Git: <branch>` with the changed-file
count, the file's CRLF and UTF-8 BOM, and the light and dark themes. The
Mermaid block falls back to code with a notice until `mmdc` is installed.

## VS Code importer fixtures

`faifocode_vscode_import_tests` covers original dark/light/include themes, standard
DOCTYPE tmTheme resources, explicit style resets, ordered fallback chains, ANSI16,
semantic metadata without application, unsupported selectors and multi-variant
VSIX. Failure cases cover unsafe paths/archives, malformed data, entity expansion,
include cycles and shared byte/canonical-output limits. Fixture provenance is in
`core/tests/fixtures/vscode/README.md`. Run importer, common I/O and canonical model
targets with `QT_QPA_PLATFORM=offscreen`; no extension or provider runs.

## Color scheme management UI

`faifocode_scheme_library_tests` covers format dispatch, multi-variant choice,
review-before-write and cancellation, native round-trip/export errors, catalog
search, built-in deletion protection after selection/theme updates in both reserved
ID namespaces, duplication/deletion, active and preferred fallback,
selection locks, live selection, in-memory import preview restoration and the
shared keyboard picker. It checks both minimum/large Appearance layouts at every
supported zoom in light/dark. `faifocode_settings_tests` retains existing settings
contracts; `faifocode_lite_window_tests` checks command registration.

For native review, run only `appearanceLayoutAndReviewCaptures` with
`FAIFOCODE_SCHEME_CAPTURE_NATIVE=1` and `FAIFOCODE_SCHEME_CAPTURE_DIR=<output directory>`
on the scheme library test executable (without the offscreen QPA override).
The harness refuses to show a native window unless the secondary DELL display is
present, sets that screen before showing, captures light/dark/report, and removes
its isolated test profile. The normal ctest path uses offscreen rendering and does
not open a native window.

## Bundled color-scheme fixtures

Run `faifocode_builtin_scheme_tests`, `faifocode_color_scheme_tests`, and the two
importer/common-input targets offscreen after changing bundled palettes or the
catalog. These checks use embedded resources and committed import reports without
network or provider access. Explicit source regeneration/byte verification is
separate: follow `docs/color-schemes.md` with the locked upstream cache.

## JetBrains importer fixtures

`faifocode_jetbrains_import_tests` converts original synthetic dark/light `.icls`
fixtures, a named-color UI theme referencing an editor scheme, and an in-memory
multi-variant JAR. It checks primary-role precedence in alphabetic and reversed
attribute order, missing-primary fallbacks, effect-color presence/validity in both
option orders, syntax/style resets, all 16 console ANSI mappings,
editor/diff tokens, canonical serialization, per-key omission reports, root-scoped
resource references, palette cycles, malformed input, internal DTD/entity rejection and
archive traversal rejection. Fixture provenance/license is in
`core/tests/fixtures/jetbrains/README.md`. Run it and the common I/O/model tests
with `QT_QPA_PLATFORM=offscreen`; no IDE, Java runtime or provider is invoked.

## Theme input security fixtures

`faifocode_theme_input_tests` runs headlessly with no provider or network access.
It constructs small ZIP fixtures in memory, including patched hostile metadata,
and tests JSONC comment/string boundaries and error locations, ZIP traversal,
links/collisions/CRC failure, all four archive budgets, standard plist DOCTYPE acceptance without external resolution, internal DTD/entity rejection,
and local/archive includes with cycles, escapes and the 16-level boundary.

## Target map

| Area | Build/test target | Primary coverage |
| --- | --- | --- |
| One running app (Linux) | `faifocode_app_instance_tests` (macOS and Linux) | real second processes: paths and activation token handed over, a launch during startup and during a start longer than 10 seconds, a launch that takes over when the first ends unanswered, the first process killed with SIGKILL, a hung app that is reported and never doubled, no usable runtime directory, separate profiles, private socket and lock, malformed requests. `faifocode_spotlight_tests` and `faifocode_machine_window_tests` cover a launched folder: a folder inside a checkout opens as itself, and a repository open on another display (X11 or Wayland) is left alone |
| Linux desktop services | `faifocode_linux_desktop_services_tests` (Linux) | on a private D-Bus: the taskbar count appears and disappears with a valid object path; the file dialog portal is chosen only when present, and never inherited by children |
| Embedded views on Wayland (Linux) | `faifocode_embedded_window_input_tests` (Linux) | keys and input method text sent to the main window reach the chat view that has the focus, as on Wayland, and only that one; X11 is chosen when the session has it and never inherited by children |
| Window frame on Linux | `faifocode_window_frame_layout_tests` (every platform), `faifocode_linux_title_bar_tests` (Linux) | GNOME and KWin button settings read into the buttons of each end, every resize edge and corner; the system title bar kept without a window manager or on request, buttons moved, reordered and left out while the window is open, border and resize cursors, also over a native view and beside a scroll bar's handle, a double click right after a move, inactive and maximized states, a saved `kwinrc` and a portal change followed (the portal on a private D-Bus) |
| Desktop search and routing | `faifocode_spotlight_tests` | Spotlight file/Atlas search and repository routing |
| Live conversation discovery | `faifocode_desktop_session_discovery_tests` | Another client creates a session through a real local daemon/fake provider; catalog races, event coalescing, cross-workspace visibility and stable selection with a scripted daemon; archive, restore and worktree archive reach the daemon, earlier local archive state is pushed once, a newly seen conversation keeps the daemon's archive time, a second desktop's refresh adopts the first one's archive or restore, a rejected restore stays archived with an error (ADR 0100), and deleting a saved conversation the daemon never had removes it here while one the daemon does have stays |
| Transcript file activation | `faifocode_transcript_file_opening_tests` | In-worktree routing, path encoding and outside-file verification through local IPC, read-only text preview, and confirmed media copy handoff; platform opens intercepted without launching apps |
| Repository navigation cache | `faifocode_repository_metadata_tests` | SQLite persistence, invalidation, unavailable cache |
| Conversation-owned worktrees | `faifocode_conversation_worktree_tests` | SQLite path map, hide/remove, turn-delta capture, and real Git move/removal and path reuse against cached and reopened ownership records |
| Runner worktree snapshots | `faifocode_runner_snapshot_tests` | Temporary real Git repositories and the system git: snapshot content (edits, staged and unstaged, deletions, renames, executable bit, symlinks, ignores, linked worktrees), the user's repository unchanged byte for byte, delta packs, applying into a workspace, rejected packs leaving it unchanged, hostile hooks, filters and configuration not running, forged trees and symlinks not writing outside it, the user's excludes and attributes files compared with `git ls-files`, submodules, LFS and other filtered paths reported but their worktree content not sent; builds in the `daemon-dev` preset too; on Windows `faifocode_runner_snapshot_windows_tests` runs the sealing checks that need no symlinks, mode bits or sh fixtures (NUL replaces `/dev/null`, hostile hooks, filters and global configuration never run, raw bytes with CRLF, a read-only file dropped by a newer snapshot is removed, a git that refuses `attr:` pathspecs reported as too old) and needs Git 2.47 or newer |
| Desktop snapshot sync | `faifocode_runner_snapshot_store_tests`, `faifocode_snapshot_keys_tests`, `faifocode_snapshot_preparation_tests`, `faifocode_snapshot_retention_tests`, `faifocode_snapshot_sender_tests`, `faifocode_snapshot_sync_integration_tests` | Store refs and pruning with the user's repository unchanged, source `HEAD` read from files, workspace keys against fixed vectors, preparing a job's snapshot, the pack cache's restart, age and size limits, the sender's offer, chunk, ack, error and ready rules over fake ports, and a real snapshot sent, released and applied into a workspace; a job cancelled while a thread has its pack open (hashing or reading) leaves no pack file: Windows cannot delete an open file, so `SnapshotWorker` removes the pack again once the thread has answered, and `cancellingWhileHashingLeavesNoRefOrFile` only fails on Windows without that |
| Runner pairing | `faifocode_runner_pairing_tests` | Fixed vectors computed with Python's standard library and the OpenSSL command line: pairing token encode and parse (each malformed, missing, mistyped and oversized case refused, the token never in QDebug output or error codes), runner and desktop fingerprints, pairing digest and confirmation code, each digest input changing the code, the desktop key check, canonical bytes and Ed25519 signatures of each signed payload with every field, key, key version and issuedAt window failure, pin records round trip and corrupt records refused; builds in the `daemon-dev` preset too |
| Runner peer protocol frames | `faifocode_runner_protocol_tests` | `faifocode_runner_protocol` only, no network: round trip of every frame including optional and null fields, exact-limit and limit-plus-one values for every frame size and field limit, malformed JSON, invalid UTF-8, wrong field types, unknown fields and types, channel and direction routing, error code strings |
| Runner process | `faifocode_runner_app_tests` | `faifocode-runner` against an in-process hosted service on 127.0.0.1 with a fake clock: state directory mode, owner, lock, atomic writes and corrupt files; register and pair until the pin is active (token from argument, stdin and file), local refusals with no hosted service call, desktop key mismatch, approvals that do not verify, ended pairings and lost answers; access token challenge signature, refresh credential rotation, lost answers and stops between rotation and store; each hosted service refusal (exit code or backoff capped at 60 seconds), the 30-second heartbeat through the production `run` wiring (which reports `draining` while no command runner is ready), `run` from the command line with the real event loop (removed runner, stop), unpair, deregister, status, every exit code in `--help`, and no secret in output, logs or the state directory |
| Runner run loop | `faifocode_runner_run_tests` (its real Linux jobs with `FAIFOCODE_RUN_LINUX_JOB_TESTS=1`) | `faifocode-runner run` over a fake hosted service, socket, peer transport, command runner and clock, with the real job pieces, journal, accepted-jobs file and pins: start-up clean-up before the journal and any acquire (bounded at 90 seconds), `draining` until started and while the command runner is not ready or a record cannot be read, acquire only on `pending` or `job.available` with every condition holding and once per answer, a heartbeat 2 seconds after a state change, a lease without spec given back while draining, restart from a journal step, hosted service calls never nested (a nested event loop counts the depth), at most one waiting heartbeat, `job.cancel` renewing once, whole jobs, refusals, reconnection, cancel and timeout, stop signals (idle, acquire in flight, with a job, second signal and the restart after it), fatal refusals during a job, no secret in logs; then one job with a real git snapshot through the snapshot receiver, and one over a real peer transport connection on this machine |
| Runner job session | `faifocode_runner_session_tests` | `faifocode_runner_session` over fake channel, lease, snapshot receiver, command runner and clock: handshake, broken frames, spec refusals, start/accepted/started order, at-most-once launch, output paging, acknowledgement, resume and the 16 MiB ring, cancel, deadline, lost connection and lease, result delivery and finish. |
| Runner command executor | `faifocode_runner_exec_plan_tests`, `faifocode_runner_exec_tests`, `faifocode_runner_exec_native_tests` (macOS; Linux with `FAIFOCODE_RUN_LINUX_JOB_TESTS=1`), `faifocode_runner_linux_job_tests` and `faifocode_runner_assembly_linux_tests` (Linux with `FAIFOCODE_RUN_LINUX_JOB_TESTS=1`) | Launch, mount (including state, work and runtime directories nested in any order), task id and result tables; the Linux policy refusing nested runner directories and becoming ready once they are apart; job directories (mode, identity, refused and unidentified ones); the command runner over a fake executor and policy: readiness states, the closed policy, launch refusals, the busy refusal, the backstop, 32-page output pacing, lost bytes, draining before the end, one end per command, kill and its 60-second wait, unverified ends, restart cleanup, and no command data in logs; then the real job executor: the request's environment only, cwd, exit codes, a 6 MiB binary and UTF-8 output by digest, kill of a group ignoring SIGTERM, and a job left by a runner that went away; then `run` as the runner's main assembles it, with the paired desktop played over the fake hosted service: a job that exits 0, one that exits non-zero and one that times out, and a runner killed during its job and started again, which ends the job at the hosted service as interrupted once without running it twice |
| Runner with the desktop | `faifocode_runner_desktop_e2e_tests`, `faifocode_runner_setup_e2e_tests` (label `runner_desktop_e2e`, not in the fast set; Linux with job containment, a Debug build with `FAIFOCODE_ENABLE_REMOTE_DEMO=ON`, and `FAIFOCODE_RUN_RUNNER_DESKTOP_E2E=1`; they skip with the reason otherwise) | The real `faifocode-runner` and the desktop's real remote job parts, composed by the test as the remote job service composes them, with the desktop's sign-in and runner capability set through the test access, over a fake hosted service that checks every request and message, and real WebRTC on loopback: committed, modified and untracked files reaching the job with its output byte for byte; a non-zero exit; Stop; the deadline; a second job on the confirmed snapshot; a runner killed during its job and started again (the hosted service hears interrupted once, the desktop record ends interrupted, runner unreachable, after 20 minutes on a moved desktop job clock); a lost peer channel; no matching runner; pairing with the same code and refusing a wrong one; a job that expires in the hosted service queue; nothing left behind and no request beyond loopback. The setup suite approves and starts a worktree's setup through the session host: setup and build with the worktree as it is, finished setup reused from the kept workspace after code changed, every step again on request, trying again at the step that failed, Stop, and an approval withdrawn before the job is sent |
| Runner snapshot receiver | `faifocode_runner_receiver_tests` | `faifocode_runner_snapshot_receiver` with real packs from the snapshot library and the system git: key checks, have/need and resume after restart, chunk pairing, ordering, repeats and corruption, error codes leaving the workspace unchanged, incremental apply and clean, base_missing, disk_full, foreign owners, cancel at each step, partial pack expiry, budget eviction and the held list. |
| Runner hosted service socket and peer connection | `faifocode_runner_peer_tests` | `faifocode_runner_peer` over fake socket, token source, clock, transports, signer and pins, then real links on 127.0.0.1: ready and role, 401 renew once, 403 and unknown refusals with backoff, close codes 4001, 4003 and others, the wake-up table, signed offer bytes against the pairing vector, every answer and `signal.error` failure, desktop `signal.end` reasons, candidate limits and order, the 20-second deadline, retry delays and start spacing, open and lost reported once, frame and transfer limits on the three channels, a 4 MiB transfer and four interleaved ones, a desktop `WebRtcPeerLink` answerer through an in-process hosted service, a tampered answer that never opens, the hosted service socket adapter against local WebSocket and HTTP servers, and no token, fallback transport credential, SDP, candidate or signature in any log line; builds in the `daemon-dev` preset too |
| Runner job delivery | `faifocode_runner_delivery_tests` | `faifocode_runner_delivery` over fake hosted service calls, session, journal, pins and clock: acquire triggers, acquireId journaled first and repeated after a lost answer, each acquire refusal, `runner_busy`, requester pin and label checks, 60-second renewal and each renewal answer, start, finish and release repeated unchanged, journal steps before their effects and failed writes, restart from each journal step, draining and heartbeat fields. The job calls, the journal and accepted-jobs files and pin trust run against the in-process hosted service in `faifocode_runner_app_tests`. |
| Desktop runner pairing | `faifocode_runner_relay_tests`, `faifocode_runner_pairing_daemon_tests` | The daemon's Control v2 client against a fake hosted service on a loopback port, with time driven by the test and in-memory credentials: only runner routes accepted by the route seam, each desktop runner operation with its route, body and refusal codes, the runner.relay/1 capability gate, schema checks, runner pins (format, corrupt and other-version records, removal on sign-out and re-enrollment), the pairing flow from ticket to pin with claim signature, claim time window, changed claims, wrong codes, polling backoff and expiry, remove and unpair dropping the pin first, and no token, ticket secret or machine credential in logs, events, replies or stored credentials. `faifocode_headless_daemon_tests` runs the `faifoctl runner` commands against a fixture daemon |
| Desktop runner peer links | `faifocode_daemon_runner_link_tests` | `faifocode_daemon_runner_link` over fake clock, transports, machine key, pins and signaling, then the runner's `faifocode_runner_peer` connector and channels against it through an in-process hosted service with real DTLS on 127.0.0.1: every offer refusal in its order (unreadable and replayed ids dropped, `invalid_offer`, `not_paired`, `invalid_signature`, `offer_expired`, `peer_limit`, the job side's code), used ids taken only after the signature, the signed answer against a fixed vector, candidate limits both ways, the 20-second deadline, newest offer and newest connection replacing the old ones, the 64-attempt and 64-connection limits, frames and channel violations, transfers of exactly 4 MiB and four in a row, the bulk buffer limit, writable once, a 4 MiB transfer to the runner, an offer changed after signing that is never answered, and no SDP, candidate, fallback transport credential, signature or frame content in any log line |
| Desktop remote job records | `faifocode_remote_job_relay_tests`, `faifocode_remote_job_record_tests`, `faifocode_remote_job_flow_tests` | The daemon's job calls (`job.submit`, `job.get`, `job.cancel`) against a fake hosted service on a loopback port: routes, bodies, refusal codes, network and 5xx failures, schema checks and the route seam; the `runs_on` label rule; the remote job record on in-memory ports with time driven by the test: placements, terminal mapping, Stop, peer loss and the 20-minute window, the ways out of `needs_attention`, runner removal, at-most-once dispatch, submit retries, restart recovery, the 64-job limit and store failures |
| Desktop remote job registry | `faifocode_remote_job_store_tests`, `faifocode_remote_job_adapters_tests`, `faifocode_remote_job_specs_tests`, `faifocode_remote_job_ledger_tests`, `faifocode_remote_job_steps_tests`, `faifocode_remote_jobs_wiring_tests`, `faifocode_remote_jobs_restore_tests`, `faifocode_remote_jobs_submit_tests`, `faifocode_remote_jobs_relay_socket_tests`, `faifocode_remote_jobs_service_tests`, `faifocode_remote_jobs_end_to_end_tests`, `faifocode_remote_jobs_stop_tests`, `faifocode_remote_jobs_snapshot_tests` | One record store contract run on the in-memory store and on the store kept in the background task registry (SQLite in a temporary directory): revisions, the first record needing an approved queued reservation with the same `runs_on` and timeout, the stored form reading back and malformed forms listed as unreadable; the event-loop job clock and pin-backed runner trust; job specs held in memory only and never written to disk; a remote task reserved at creation, never claimed, parked, given an executor or child, and refused by the registry's own change once started; every allowed record step from queued to an ended state through the coordinator, with its outbox event in the local shape, and steps outside the table, a write failing midway, the acknowledgement held for leaving `needs_attention`, prune, upgrade of an existing database and restart for each kind of record; a local task still refused the steps it was refused before; the service on a real Control client: runner messages taken from the hosted service socket and given back when it stops, Git run on the thread pool and the hourly sweep |
| Remote job entry | `faifocode_remote_job_entry_tests`, `faifocode_managed_task_remote_host_tests`, `faifocode_managed_task_remote_jobs_tests` | `runs_on` labels read and stored in one form, the remote spec rules, each refusal before a task exists (no task, reservation or approval left), submit once after approval, a failed submit ending the reserved task without running it, Stop while waiting for approval or before the first record, stop, cleanup, `get` and `list` of a recorded job through the remote jobs port, a restart ending a reserved task, the runtime letting go of a cleared, replaced or outlived port, and the runner guidance in `needs_attention`; the session host runs with a fake port, and again joined to the real entry and remote jobs with a hosted service and a runner the test plays: the runner's output and one completion, `needs_attention` and its acknowledgement with the task revision, the hosted service's refusals and 24-hour expiry, the deadline with and without the runner, the remote jobs restarting under a running host, a daemon restart before the hosted service answered, a repeated start, the owner, generation, origin and session checks, the registry capacity, a stop crossing the result, a local start left unchanged and the remote jobs refusing while not open or not registered |
| Window-sized graphics buffers | `faifocode_window_surfaces_tests` | On macOS a native child widget as large as its window holds graphics buffers of that size until it is destroyed. The task, team, model, bulk action and About dialogs are gone once they finish, accepted or not, beside a window container that makes them native; the conversation, work report, changes and Atlas pages and the main window have no large native widget, also after a resize and a zoom change. An Atlas opened in the builder gets its web view without a large native widget, and the conversation it returns to draws with no window over it. Offscreen, where the web view exists but loads nothing; run it with `QT_QPA_PLATFORM=cocoa` on macOS to also require the loaded page. It counts native widgets, not the buffers |
| Worktree setup | `faifocode_worktree_setup_plan_tests`, `faifocode_worktree_setup_host_tests`, `faifocode_worktree_setup_team_tests`, `faifocode_worktree_setup_dialog_tests`, `faifocode_background_ledger_tests` | Real temporary repositories and worktrees, and a Relay and Runner the test plays; no provider quota. The YAML subset and schema refusals with their lines, the base ref and a task's base commit, what an approval names, paths and links out of the worktree, and the generated script run with `/bin/sh` (order, resume at the failed step, missing outputs, cancel, what makes finished setup count no more). Through the host: one approval for every worktree, another content or place asked again, withdrawal before a job starts here or goes to a Runner, a read-only conversation, a remote device and a forged task refused, one setup at a time across worktrees, stop and retry. For teams: several Developers with one approval, an unapproved file left out and said once, a base branch that moved on, a worktree changed before its turn with full, ask and read-only, a failure that wakes the Developer with its log, a stop that wakes nobody, removal of a worktree while its setup runs, waits or asks, a daemon restart, a handover, and a member that cannot approve. Cases that run a setup on this machine skip with the reason on Linux accounts that cannot run managed jobs. Windows runs what reads a configuration and what a Runner takes, and checks that a local setup is refused before its approval and that a team is told once; cases that run a setup are skipped there. The dialog preselects no place; `FAIFOCODE_SETUP_CAPTURE_DIR` saves its states in both themes |
| Desktop job peer sessions | `faifocode_peer_output_tests`, `faifocode_peer_session_link_tests`, `faifocode_peer_session_job_tests`, `faifocode_peer_session_output_tests`, `faifocode_peer_session_runner_tests`, `faifocode_job_peer_clock_tests`, `faifocode_remote_output_spool_tests`, `faifocode_background_output_gap_tests` | The desktop's peer session of a remote job on fake ports with time driven by the test: offers, the 10-second `hello`, label and capability checks, connection replacement and epochs, spec, spec again before `job.accepted` and `job.resume`, the runner's answers, the snapshot port and desktop snapshot failures, output into the spool with acks, resumes, gaps and spool failures, durable results, cancel, untrusted frames and log contents; and the same session against the runner's real job session over in-memory channels |
| Editor hover | `faifocode_hover_content_tests`, `faifocode_declaration_index_tests`, `faifocode_editor_hover_tests` (Lite) | Module resolution in a fixture workspace (`core/tests/fixtures/declaration-index`: `.js` specifiers for `.ts` sources, index files, tsconfig `extends`/`baseUrl`/`paths` with comments, workspace packages with `exports`, an installed package with `types`, a built package whose `.d.ts` files name `.ts` specifiers), lookups through `export *`, renamed, default and imported-then-exported names, the store keeping one module per content and a new one after an edit, Git blob ids; doc comments and JSDoc as Markdown, hover text from locals as written, long code trimmed; in an offscreen editor, parameter, function and variable hovers from the live buffer, no card for names neither the file nor an import defines, imported names and namespace members from the other file with its path, no card for an import that cannot be followed, unsaved edits, the parameter style, other languages without a tree, the card, and a lookup time guard on a large buffer. |
| Terminal marks and bookmarks | `faifocode_terminal_bookmarks_tests` (Lite), `faifocode_terminal_app_tests` (macOS) | Mark, unmark, prompt marks, bookmarks, jumps, select and clear between marks, save and restore; marks keep their text through trimming, resize and random output; FaifoTerm menu shortcuts and the name dialog |
| Terminal text colours | `faifocode_terminal_text_colors_tests` (Lite), `faifocode_terminal_profile_app_tests` (macOS) | Colours read from the painted view: the default and 16 ANSI colours on every built-in scheme, plain, found and selected; colours that can be read stay exact; fills, reverse, hidden text, chosen colours, joining characters, translucent colours, decorations, and changes of scheme, light or dark mode and profile while a shell runs |
| Terminal cursor blink | `faifocode_terminal_cursor_blink_tests` (Lite), run at screen scales 1, 1.25, 1.5 and 2 | A blink asks for the cursor's cell alone and draws only the text around it; the window then equals a full repaint, pixel by pixel, for wide, italic, Vietnamese and composed text, each cursor shape, selection, search, links, command blocks and marks; output, scrolling, colours, focus and other changes still repaint |
| Terminal bold text | `faifocode_terminal_bold_text_tests` (Lite); on Windows it needs a desktop session, because only the `windows` platform plugin emboldens and widens letters the way users see them | With the bundled font, bold and bold italic cells equal the real Bold face pixel by pixel at five sizes, are clearly heavier than Regular and stay in their cell; a family with only Regular, or up to Medium, still shows bold (on Linux not with Regular alone, an expected failure, because Qt never emboldens a fixed-width face there); a change of font, size or style sheet is followed |
| Terminal command blocks | `faifocode_terminal_command_blocks_tests` (Lite), `faifocode_shell_integration_tests` | Exact output when scrolled, wrapped, resized or without a final line break; a start that left the scrollback; signs, tooltip and menus; Re-run without Return, with several lines, control characters, a forged paste mode and a busy pane; restored text that is no block and runs nothing; host actions for a command and for the selection; the directory the shell reported |
| Send to Agent from a terminal | `faifocode_terminal_attachment_tests`, `faifocode_terminal_send_tests`, `faifocode_machine_terminal_send_tests` (Pro) | What the attachment says about the command, output that tries to leave its quote, mentions and invisible characters, the limit and what was left out, long lines cut between whole characters, private files and orphans, no command in the settings; nothing sent before Send, the file kept until the message is accepted and a refused message restored; the menu, the list, a closed conversation and the preview in the window; in a machine's workbench without its connection, only that machine's conversations, an empty list that says why and fills later, and text that stays in the message. A scripted provider, no quota |
| Terminal window groups | `faifocode_terminal_window_layout_tests`, `faifocode_terminal_window_groups_tests` (macOS) | A version 1 file that must keep opening, damaged, oversized and newer files, the copy before a change, limits, and windows placed on other screens; saving, replacing, renaming, deleting and opening groups offscreen with real shells, a missing folder, a deleted profile and the startup group, in a temporary folder |
| Terminal Resume | `faifocode_terminal_saved_text_tests`; `faifocode_terminal_resume_files_tests`, `faifocode_terminal_resume_tests` (macOS) | Text, wide characters, hidden text and marks saved and printed again, control characters in an edited file; file permissions, limits, damaged and newer files, names that are not UUIDs; windows restored offscreen, no write from output, a cancelled quit, a crash while restoring, a second process, and every action that deletes text |
| Scheme consumer adapters | `faifocode_scheme_consumer_tests` (Lite) | Lexilla role/font style mapping, editor state parity and buffer/selection/undo preservation, terminal ANSI replacement and screen/selection preservation |
| Image tabs | `faifocode_image_view_tests`, `faifocode_lite_window_tests` (Lite) | Only decodable images open as pictures (text and a broken `.png` stay text; SVG included); caption with pixel size, format and file size; an SVG reports its own size; a failed load keeps the previous picture; a large picture fits the tab and a small one is never enlarged; zoom, actual size and fit; reload when the file changes on disk; the theme switches live; the Lite window opens an image in one tab and focuses it when opened again |
| Theme selection store | `faifocode_theme_selection_tests` (Lite) | One-time migration, revisioned atomic commits, cross-process directory watcher updates, lock and config failure recovery |
| Color scheme contract | `faifocode_color_scheme_tests` (Lite) | RGBA parsing, sparse/unknown-data round trips, structured diagnostics, embedded palette parity, deterministic resolution and locked atomic catalog lifecycle/fallback |
| Editor features | `faifocode_editor_features_tests` | CM 0.2.0 commands in the Pro shell: recent and closed tabs, Save All, command palette, Spotlight files and back navigation, split view, search and replace in files, file format controls |
| Links and file removal | `faifocode_path_links_tests` (Lite), `faifocode_owner_workspace_files_tests`, `faifocode_daemon_workspace_files_tests`, `faifocode_agent_updater_tests` | Junctions on Windows and folder symlinks elsewhere, root, nested, looping and broken: removal, copy and move leave targets alone; file index, device reads, owner writes and Git commands cannot leave a checkout through a link; a path through a link into a checkout still works, and a checkout replaced by a link after registration is refused until it is added again; a sidecar staging link that cannot be removed stops the update |
| Lite editing commands | `faifocode_editor_editing_tests`, `faifocode_lite_window_tests`, `faifocode_search_view_tests`, `faifocode_git_tests` (Lite) | Block comment toggle per language with the line-comment fallback, indent/outdent snapping to whole levels, copy line up/down, insert line above/below, save-time trim and final newline (Markdown keeps its line-break spaces), indentation detection and an explicit choice winning over it; the window reopens the last session's folder, tabs, active tab and carets, and Auto Save writes a changed file after a pause without the save-time trim; search globs with a leading `!` leave files out; Discard restores a tracked file from the index (the new-file Trash path is not exercised, to keep the user's Trash untouched) |
| Lite editor, second round | `faifocode_editor_editing_tests`, `faifocode_lite_window_tests`, `faifocode_workspace_tests`, `faifocode_git_tests` (Lite) | Line comparison for the gutter's change bars (added, modified, deleted, CRLF, the edit limit) and the markers following typing; the staged copy as base, empty for a new file and none when ignored or outside; hot exit keeping a file's and an untitled tab's changes without a dialog; preview tabs replaced until edited or kept, and off when the option is; Explorer copy names, folder copies, refused moves, keyboard Copy/Cut/Paste through the system clipboard and drops; every keymap preset naming existing commands with no key on two commands (macOS keys on macOS) |
| CM document modes | `faifocode_desktop_document_modes_tests` | Markdown defaults to Preview, floating mode control/menu synchronization, CM terminal search/clear/restart controls |
| Claude API key | `faifocode_claude_credentials_tests`, `faifocode_claude_credentials_settings_tests`, `faifocode_claude_sidecar_tests`, `faifocode_desktop_daemon_client_tests` | local IPC authentication, memory-backed secret store, Remove clears an unreadable or invalid API or Admin entry but not a locked one, fixed endpoint and network failures, SDK credential scope, background rotation, disconnect without credential replay, native form states; no live API or real Keychain |
| Storage preferences | `faifocode_settings_storage_page_tests`, `faifocode_desktop_daemon_client_tests` | Immediate detail saves and explicit size-target saves, independent revisions, old-daemon capability fallback, read-only loading, conflict/error reload, malformed policy, advisory usage failure, late replies, keyboard/accessibility, narrow/wide native layout; capability negotiation and no reconnect replay; real local-daemon bridge read/apply |
| Standalone Runners settings (hidden in the desktop beta) | `faifocode_runner_settings_model_tests`, `faifocode_settings_runners_page_tests`, `faifocode_desktop_daemon_client_tests` | runner.list and pairing answers to rows and stages (missing or mistyped fields never trusted, daemon `trusted: false` disputes), every unavailable case from its code only, hosted service strings as plain text, row actions with their IPC payloads and confirmations (Esc, Cancel and Enter send nothing), one create per click, masked token cleared on claim, expiry, cancel, close and page hide and never logged, only a click approves (events and Enter never do), a close before the end rejects once (also when the token arrives late), late replies, keyboard names, light/dark and zoom while open; `runner.pairing.changed` reaches `noticeReceived`; `FAIFOCODE_RUNNERS_CAPTURE=<dir>` saves `runners-{list,add,confirm,empty,error}-{light,dark}.png` |
| Settings composition | `faifocode_settings_integration_tests` | Beta navigation omits Runners, ignores its former section ID, and emits no Runner IPC against a local daemon fixture. Account & devices still opens Connections. |
| Settings appearance and providers | `faifocode_settings_integration_tests` | Shared appearance persistence across Pro shell surfaces; Providers page |
| Atlas process/WebView | `faifocode_atlas_tests` | Atlas process and tab behavior; complete selected-port readiness, malformed/truncated banners, stop-time suppression and repair/restart with a synthetic CLI |
| Atlas shell integration | `faifocode_atlas_workspace_tests` | Desktop and Atlas composition |
| Atlas renderer consent | `faifocode_managed_atlas_viewers_tests`, `faifocode_atlas_workspace_tests` | Per-launch consent from both desktop entry points, plain-text command details, static fallback, contract/path changes, pending Stop and reopen/recreated-registry isolation; fake CLI/URL handler, no real browser/provider |
| Agent message cards | `faifocode_agent_tests` (`incomingAgentCardsClampAndExpand`, `sentAgentMessageReadsAsTheMockNote`, team block tests) | Incoming agent/system/team and outgoing cards share a selectable four-line preview; Expand/Collapse anchors the reader, expanded team blocks keep task actions; only owner input remains a bubble |
| Agent Workspace | `faifocode_agent_tests` | transport, sessions, rendering, interaction, history, fork menus |
| Workspace pull requests | `faifocode_agent_tests`, `faifocode_agent_shell_tests`, `faifocode_team_page_refresh_tests`, `faifocode_team_done_tests`, Qt mock `mock_pull_requests_*` | toolbar badge, accessible name and focus, tab reuse, scope/filter changes, draft and merged PRs, narrow rows, and real desktop-to-Engine IPC with distinct local and Engine IDs. Temporary Git checkouts and a fake GitHub CLI exercise partial monitor reads and a workflow rerun that starts and fails while the rollup stays green. |
| Inline file diffs | `faifocode_agent_tests` (`fileStepsOpenTheirDiffInline`) | an opened file step draws its diff below it, a created file as every line added, 400 lines at most with the full diff a click away; the code is coloured in the language the file name gives (`.cpp`, `.h`) and a plain-text file stays plain. `FAIFOCODE_FILE_DIFF_CAPTURE=<prefix>` saves `<prefix>-light.png` and `<prefix>-dark.png` with two diffs open |
| Copilot desktop presentation | `faifocode_copilot_presentation_tests` | platform setup guides, daemon discovery/provider identity, transcript names, Teams availability, model permissions and missing/older-daemon states; native QML offscreen at wide and narrow zoomed layouts; `FAIFOCODE_COPILOT_CAPTURE` saves the wide picker screenshot; no provider invocation |
| Sidebar attention | `faifocode_conversation_attention_tests` | background blocking/async questions and confirmations, answer/expiry transitions and spinner lifecycle; fake provider only |
| Background attention metadata | `faifocode_conversation_attention_daemon_tests` | real local daemon and fake provider: async question updates the inactive row without hydrating its transcript |
| New conversation provider | `faifocode_desktop_default_provider_tests`, `faifocode_agent_tests` (`aNewConversationStartsOnAProviderTheMachineHas`, `aProviderWithoutAModelShowsItsDefault`) | scripted daemon reporting Codex missing: a new conversation starts on Claude at its default model, the remembered choice is kept, and a provider the user picks stays |
| Conversation views | `faifocode_conversation_views_tests` | the 1600-point column widths (`ConversationViewLayout`) and dragged widths surviving opened files, conversation switches and resizes (`FAIFOCODE_CONVERSATION_VIEWS_CAPTURE` saves the Editor view of a 1728 x 1117 window before and after a drag and an opened file); the header's Git \| Editor \| Chat switch at a fixed place, the header bar across the window, the Editor view's explorer and first changed file, the Git view's changes and diff, View > Git/Editor/Chat View, each conversation's own view, the compact window's Chat and Git > Source Control |
| Window chrome | `faifocode_window_chrome_tests` | the sidebar toggle's place in the sidebar band, the band over other screens and the conversation header; View > Hide Sidebar (⌃⌘S, Ctrl+Alt+B off macOS), its saved state, and the compact window without a toggle |
| Desktop zoom | `faifocode_desktop_zoom_tests` | repeated 90/100/110/125% zoom transitions, QWidget and QML geometry (the sidebar switch clears the toggle at every step), dynamic rows, elision, multi-window appearance, monospace changes and merging with another window's newer settings |
| Interface font stack | `faifocode_interface_font_tests` | embedded Porto Faifo Sans weights, Vietnamese glyphs, tabular digits, shared QWidget/QML resolver and editor mono |
| Streaming presentation | `faifocode_agent_streaming_tests` | delta coalescing, final/stop flush, scope and prepend fencing, scroll/Latest, skill refresh isolation |
| Transcript viewport | `faifocode_agent_viewport_tests` | offscreen formatting deferral, partial source, source pin while reading, prefix anchors |
| Daemon activity groups | `faifocode_daemon_activity_groups_tests` | summary privacy, output watermark, evidence barriers, bounded snapshot pages, compaction, restart, fork/delete isolation |
| Open activity group loader | `faifocode_activity_group_loader_tests` | single in-flight request, bounded first page, coalescing, upserts, close/reopen fencing, snapshot restart, timeout and explicit retry |
| Desktop activity group IPC/UI | `faifocode_desktop_activity_groups_tests` | authenticated summary transport, native Qt expansion, live append while open, collapse, full export and explicit raw read |
| Local transcript storage window | `faifocode_daemon_transcript_window_tests` | indexed bounded seeks, giant turns, snapshot/compaction fencing, current approvals |
| Desktop transcript windows | `faifocode_desktop_transcript_window_tests` | selected-only hydration, older pages/export, retry after an unanswered snapshot head read, cache eviction, pure event projection, provider notices and unknown item rows; large-event reassembly refuses a transfer split into more than 4,096 fragments while exact retries, conflicts and gaps keep their results |
| Conversation navigation | `faifocode_desktop_transcript_navigation_tests` | bounded initial read-ahead and cancellation before idle publication |
| Transcript catch-up | `faifocode_desktop_transcript_catchup_tests` | retained reader on return, revision refresh, cancellation, live buffering, overflow and retries |
| Transcript row window | `faifocode_transcript_window_model_tests` | delegate retention and reentrant range changes during history reset |
| Provider limits | `faifocode_rate_limits_tests` | Codex rate-limit parsing and state |
| Chat Markdown | `faifocode_chat_markdown_tests` | raw HTML escaping, bare HTTP(S) autolinks without changing code/existing links, whole answer visible, URL hover/open and source copy in light/dark transcript delegates |
| Chat QML loading | `faifocode_qml_view_loader_tests` | `loadQmlView` loads 150 views while child processes end, which deadlocks `QQuickView::setSource` in Qt 6.12; other queued events wait until the view is ready; a missing file still reports its error |
| Transcript safety | `faifocode_transcript_safety_tests` | model rich text (inline/reference images, raw `<img>`, `<style>`, `<link>`) makes no network connection, every word stays visible, links re-colour on theme change, a 4000×3000 inline image is kept at thumbnail size, the layout trace records no message text |
| Chat Mermaid | `faifocode_chat_mermaid_tests` | Markdown and Mermaid integration |
| Long-lived provider stderr | `faifocode_provider_stderr_flood_tests` | Codex/Claude/Cursor fake processes each emit two 32-MiB floods with eight mandatory stdout round trips per flood; drain and 1-MiB newest-tail bounds are observed directly, then a normal call succeeds on the same process |
| One window over several machines (specs/003) | `faifocode_one_window_end_to_end_tests`, `faifocode_machine_sidebar_window_tests`, `faifocode_relay_machines_window_tests`, `faifocode_machine_window_tests` | three real `faifoengine` processes with a stand-in provider, two of them behind stand-in SSH links, all naming one repository path: work on each, one cut off and back, a second window, quitting with unsaved files and starting again; conversations and drafts stay apart and one row is marked. A draft survives SSH, Relay and SSH again, and a closed window can be destroyed at once. No provider quota. Another process asking for a folder or a file while another machine is in front reaches this computer: a second launch handed over through `AppInstance` (macOS and Linux) and a request on the repository socket (every system). Windows has no second-launch handover: launching the app again opens its own window in its own process |
| Teams in a machine's workbench (T-12, ADR 0144) | `faifocode_machine_end_to_end_tests` (`aLinuxMachinesTeamsRunInItsWindow`), `faifocode_team_page_refresh_tests`, `faifocode_sidebar_teams_tests`, `faifocode_sidebar_multi_select_tests`, `faifocode_team_sidebar_window_tests` | A real `faifoengine` behind a loopback `sshd` with FakeCodex: New team from the machine's workbench, its leader creates and assigns a task and raises a decision through the daemon's own agent tools, the page follows by events, turns read-only when the daemon stops, recovers by itself, and the answer reaches the daemon; the This Mac window lists no team throughout. A conversation's menu finds its team when This Mac has a link at the machine's path; a bulk Delete confirmed after the connection dropped deletes nothing, then or after the reconnect; with that link in place, activating the repository of the worktree on screen keeps the conversation, and a new conversation offers the machine's worktrees, with the one on screen chosen; an answer that arrives after the window closed is dropped, and the deleted team's open task keeps its worktree. Without a daemon: the read-only page and its return, machine paths never resolved here, drafts per machine, the reason for an old engine, and Archive without the discard option, naming which worktrees stay for a team with done and open tasks. Against a scripted daemon: a team does not bring back a repository removed on its machine, and an engine without `git.worktrees/1` starts a new conversation in the repository without the worktree form; Add worktree creates it through the daemon, and names an update as the reason when the engine lacks the feature. No provider quota |
| Machine files (ADR 0144 phase 3) | `faifocode_machine_files_tests` (Lite) | `Document` reads a machine's file through a `WorkspaceFileSystem`, saves against the SHA-256 it read, refuses a file changed there until Overwrite, and reports a removed file; the Explorer lists the machine's folder (folders first, hidden on request), opens files, creates without replacing, renames inline keeping the folder expanded, and shows changes after Refresh; reported changes keep the selection, expansion and scroll position, and one that arrives during a listing is not lost |
| Machine images and links (ADR 0144, #637) | `faifocode_machine_images_tests`, `faifocode_machine_window_tests` (when the worktree is asked for again), `faifocode_machine_rich_transcript_tests`, `faifocode_machine_file_system_tests`, `faifocode_machine_end_to_end_tests`, `faifocode_image_view_tests` (Lite) | With a different file at the same path on this computer: a path image shows the machine's bytes; damaged, oversized, missing and refused images say why; a lost connection retries on return; a worktree the machine cannot name says so and is asked for again, also after a move; no Markdown image form loads a local file; the SSH and hosted-service transcripts read images the same way; a relative image of a conversation that moved to another worktree is refused with the reason; at most 300 images are kept while many load at once; two worktrees that this computer resolves to one folder stay two conversations; large files read and save in parts and a lost connection keeps the old file; links open the file at its line or are refused with a reason |
| Open files when the app becomes active (ADR 0144) | `faifocode_machine_activation_tests`, `faifocode_machine_files_tests` (Lite) | against a fake daemon that holds its answer: the window that takes the focus closes while the machine is asked, and Qt is done with it by then; a tab or the whole window closes while the machine is asked or its file is read; coming back again meanwhile waits for its turn; files changed on the machine and on this computer are read again. Freed memory is overwritten in both programs, so reading a closed tab fails |
| A diff and a lost connection (docs/git.md) | `faifocode_machine_diff_tests` | against a fake daemon that holds the diff: it is asked for again on the screen that asked, once; a second loss, a status that fails and a repository that is gone are reported; another tab, screen or checkout forgets it |
| Machine watch, window side (ADR 0144) | `faifocode_machine_watch_client_tests` | against a fake daemon: an unanswered `fs.watch` is sent again on the same connection and the full read still follows it once; a set larger than a frame falls back to Refresh and keeps the connection, and a smaller set is watched again |
| Looking at a repository ([docs/git.md](git.md#looking-at-a-repository-runs-none-of-its-programs)) | `faifocode_git_inspection_tests` (Lite), `faifocode_git_inspection_callers_tests`, `faifocode_git_listings_tests` | a temporary repository names a harmless marker program of each kind: file monitor, filter, text conversion, diff driver, external diff, hook, one inside a submodule and an SSH command. Plain Git runs it, which proves the marker works; opening, refreshing, showing a diff and listing files do not. Staging and committing still run the filter and the hook. A fresh worktree with a filter counts as clean, and a review snapshot stores no unfiltered contents. Shell scripts, so skipped on Windows |
| Atlas of a Linux machine's workbench | `faifocode_machine_atlas_tests`, `faifocode_machine_atlas_card_tests`, `faifocode_machine_atlas_end_to_end_tests`, `faifocode_owner_atlas_bundles_tests` | over a fake machine: hostile and colliding names, order of replacement, leftover copies, a changing, missing or wrongly answered bundle that leaves the old copy, a lost connection, watch limits, folders that are still empty, a list that was cut, pictures that name a file outside the copy, a browser viewer without its renderer; the card of an Atlas link in the chat with an engine that is too old, while the connection is lost and once it is back; a client that reads slowly, or not at all, while answers wait for it; the window over a real `faifoengine` behind a loopback `sshd` (skipped without `sshd`): list, open, follow edits, lose and regain the connection, switch branch and worktree, open the source. `FAIFOCODE_E2E_KETATLAS=<ketatlas>` runs the window case with the real viewer, which needs a display (`-platform cocoa` on macOS). `FAIFOCODE_E2E_LINUX_SSH_CONFIG` and `FAIFOCODE_E2E_LINUX_WORKTREE` add a case on a Linux host elsewhere, with times; it adds a note, a branch and a worktree with names of its own and removes only those |
| Machine watch (ADR 0144) | `faifocode_owner_workspace_watch_tests` | a real watcher over a temporary checkout: edits, replacements, renames, commits, branch switches and folders made again are reported; a 3,000-file branch switch takes a few notices; ignored folders, `git status` and an idle checkout report nothing; an exhausted limit gives `watch_limit` or `limited`, and a single watch goes to the shown folder; a change made between reading an entry and watching it is reported, also seconds later, and an unchanged entry is not, unless the window reads everything anyway; a folder replaced while the inotify queue overflows is watched again, also when one inside it is replaced before it is (Linux only); an open file or shown folder behind a link follows it to another target, out of the checkout, back, and to a real folder in its place, and changes at the old target are no longer reported; a file and a folder are each checked for every way their path can change (becoming a link, a link becoming plain, another target, leaving the checkout, and a folder above moved, replaced or turned into a link), before the read, between the read and the request, and while watched (on Windows the folders above are changed only before the watch); a folder above that is replaced between two of the watches a request adds is followed (Linux and macOS); so is one that reaches the same file through another link, one whose link changed just before the window's next request, and one with `..` after a link in a link's target (Linux and macOS); nothing is reported from where a link in the checkout's place leads; only the asking connection gets notices, and its watches end with it; a client that stopped reading gets one notice when it reads again; Control v2 is refused. Writes to files that are not open are checked on Linux only |
| Workspace boundary | `faifocode_workspace_tests` | Pro shell with CM explorer behavior; the Lite `ExplorerPanelTest` and `GitChangesPanelTest` paint the rows and check, at zoom 1, 1.25 and 1.5, that a file and a folder share the icon and name columns and that a changed file's icon sits under its group's title; `faifocode_lite_window_tests` checks that Explorer and Source Control open at one width and keep the width either was dragged to |
| Team worktree cleanup (T-23, ADR 0114 §10) | `faifocode_team_storage_tests`, `faifocode_team_storage_page_tests` | daemon: `team.worktree.cleanup` answers at once and removes one after another through the single removal's checks (kept with a reason, refused as a whole, queued once, replaced by the next run, none after a restart); a 20,000-file ignored build tree is removed on its own thread while a timer on the main thread keeps firing, with git's refusal of dirty worktrees and no `--force`. Desktop: the dialog closes when the daemon took the request, rows lock ("Queued", "Removing…") and Remove all… cannot run twice, the summary names removed, freed and kept with reasons until dismissed, and a page opened again reads the same. Real git in a temporary repository with a bare remote; no provider |
| Team worktree through review and cleanup (ADR 0140) | `faifocode_team_storage_tests`, `faifocode_worktree_removal_host_tests` | daemon: an open pull request under review keeps its task's worktree and points the reviewer at it; after the merge nothing goes until the leader's `team_task_cleanup`, by task or for all, with every check on each call, more than 100 in one call while a timer keeps firing, and a reminder at most three times; records of the older agent cleanup continue; a pull request closed without merging and a task the leader closes keep it. With real Git and scripted providers: an idle Codex or ACP process is closed and its thread continues, a running conversation, a background command, a managed job and a process the daemon did not start keep the folder and are named |
| Task folders and workplaces (ADR 0140) | `faifocode_task_place_tests`, `faifocode_team_task_places_tests`, `faifocode_team_task_places_host_tests`, `faifocode_team_workplaces_tests` | Real folders, Git repositories and processes; simulators through a script that plays `simctl`. The folders beside the repository, their marker and identity, none inside another repository; each proof and refusal: name, label, link, owner, home, repository, open task, shared place in it, replaced folder, uncommitted, stashed and unpushed work, mirrors against their origin, linked worktrees, a process with its directory, a file or its program there, logs for 14 days, an interrupted removal, a disk that is away or mounted again (a disk image, macOS only), a folder of the same disk mounted in it (`bwrap`, Linux only; skipped without it), a worktree with a mount in an ignored folder (`bwrap` or a disk image); simulators running, used by others, foreign, unlisted or on a missing disk. The team's side: assignment and review text, write access of the task's own turns and none to a replaced folder, what the leader's call asks and answers, also for places reported after the worktree went, free space before and after. No provider quota |
| Team deletion with conversations (T-69, ADR 0114) | `faifocode_team_deletion_tests`, `faifocode_team_remote_tests`, `faifocode_team_dialogs_tests`, `faifocode_team_sidebar_window_tests` | daemon, fake providers: `team.delete` with `delete_conversations` stops running, waiting and background members and deletes the team then their conversations and no other, wakes nobody and raises no decision meanwhile, keeps and names one that does not stop in time, leaves them without the option, and survives a restart before and after the team goes; the phone's command cannot ask for it. Desktop: the box is ticked by default with a note about running members, locked with an engine without the feature while one runs, and kept conversations return to the sidebar with their reasons |
| Team deletion with worktrees (T-10, ADR 0114) | `faifocode_team_storage_tests`, `faifocode_team_dialogs_tests` | daemon: `team.delete` with `remove_worktrees` removes done tasks' worktrees through the single removal's checks before the team, keeps a worktree with a running conversation, one an open task shares, or one git refuses, with the reason, deletes the team either way, and is answered on the desktop's deferred path. Desktop: the option appears only for a done task with a worktree, is ticked by default, and the kept worktrees are listed with their reasons. Fake runtime over real folders; no provider |
| Choosing worktrees on team deletion (T-69, ADR 0114) | `faifocode_team_deletion_tests`, `faifocode_team_dialogs_tests` | daemon, real Git in temporary repositories: `team.worktrees.list` names task and member worktrees and never the repository folder; `team.delete` with `worktrees` removes only the ticked ones that still match what was seen, keeps a locked, changed, forged or still used one with its reason, keeps branches, and accepts one already gone. Desktop: the three groups, what is ticked, the warning, the totals, keyboard use, loading, error, empty and long lists, and what is said afterwards |
| Async question lifetime | `faifocode_async_question_lifetime_tests` | turn expiry, session/generation isolation, late items and stale answers |
| Local turn acceptance | `faifocode_turn_acceptance_tests` | Raw/projection/state/configuration abort and ignored writes, deferred-FK commit failure, no rejected prompt publication, independent-reader visibility, repair/retry/reopen, duplicate result replay, counter/revision exhaustion, bounded oversized-payload refusal (ADR 0076); Stop pressed while a turn is starting does not reach the next turn after that start fails; a late or repeated Codex `turn/completed` or a late `turn/started` does not end or restart the active turn; a delta after its item completed is dropped until the item restarts or the provider stops; two clients on one session (Desktop and the hosted service's `cloud-control-v2`): one prompt accepted and the other `session_busy`, one approval answer and the other `already_resolved`, read markers only move forward; a prompt rejected after a provider switch, by the journal or by the provider, keeps the handoff note for the retry, and a switch that cannot be journaled stays with the previous provider and thread; approvals pending when a Codex or Claude turn ends expire before the completion is published and a late answer is refused, except while a Claude background task runs; a final Codex `error` for the running turn expires them too, before the error is published, and declines later requests for that turn, while a retried error or one naming an earlier turn does not and the next turn is not fenced; a Codex request naming an ended turn is declined as `stale_turn` while the running turn's own request is offered |
| Session/provider deletion | `faifocode_provider_deletion_tests` | Failed commit releases the transaction; ignored tombstone/work/history mutations roll back; retry/reopen preserves history, conversation number, cleanup work and unrelated sessions; shared provider threads and unsupported providers remain protected; query/mid-fetch ownership failures prevent fake-provider deletion, preserve pending work/history and recover after repair/restart; malformed/unknown ownership JSON blocks queued and local deletion for both source and retained sessions |
| Provider response identity/envelopes | `faifocode_provider_response_id_tests` | Fake-provider handshake barriers, typed id isolation, valid-response recovery, exactly-once callbacks and Codex oversized responses; numeric limits; malformed result/error shape, initialization refusal, outstanding-call isolation, duplicate replies and subsequent recovery; POSIX launcher cases skip on Windows |
| Provider version probing | `faifocode_provider_version_probe_tests` | Incremental stdout/stderr cap, excessive-output termination, exit status, timeout/EOF, retry/cache, distinct concurrent executables and same-path replacement, a file that cannot be started is `missing`; local helper only |
| Engine error mode (Windows) | `faifocode_engine_error_mode_tests` | FaifoEngine turns the critical error dialog off when its parent left it on, so a broken CLI file cannot block it |
| Claude/Cursor framing | `faifocode_provider_framing_tests` | Coalesced real QProcess output, 16-MiB per-line boundary, aggregate valid frames, oversized complete/partial suffixes, failure drain and fresh-generation recovery; fixture process only |
| Malformed provider frames | `faifocode_provider_malformed_frame_tests` | Fake Codex/Claude/Cursor processes: initialize and pending calls, UTF-8/binary/control/JSON failures, suffix quarantine, once-only error callbacks, payload-free diagnostics and fresh-generation recovery; an oversized Claude or Cursor line, in the initialize response or a later call, publishes one stop and one crash backoff; POSIX process fixtures skip on Windows |
| Copilot adapter | `faifocode_daemon_copilot_adapter_tests`, `faifocode_copilot_cli_tests` | Discovery/overrides, Windows wrapper policy, fake ACP stream/cancel, explicit/nested/exit authentication failures, sanitized unrelated errors, fresh-process retry, startup deadline and host routing; no provider quota |
| Antigravity adapter | `faifocode_daemon_antigravity_adapter_tests` | `agy models` grouping and bounds, model/effort selection against the session's config options, refusing an unoffered model before prompting, `agy acp` launch, permission modes, fake ACP turn, sign-in and quota errors with readiness codes, token redaction and discovery through `FAIFOCODE_ANTIGRAVITY_CLI`, `agy usage --json` limits reported around a turn (one read) and ignored when the read fails, Full-access-only review policy; no provider quota |
| Copilot permissions/browser | `faifocode_daemon_copilot_tools_tests` | Fake ACP permission option IDs, no promotion to always, absent options, expiry/cancel, stale turn/process answers, forged browser identity, host approval cards, MCP setup/resume/disable, routing, image content and completion/failure/shutdown cleanup; no provider quota |
| Copilot models | `faifocode_copilot_catalog_tests` | Config/grouped and advertised legacy catalogs, model/string/output bounds, fallback, cache/coalescing/expiry, timeout/stop cleanup, host model discovery, selected model before prompt, switches across turns, empty load state and explicit setter failures; native fixture executable only, no provider quota |
| Shared ACP engine | `faifocode_daemon_acp_adapter_tests` | Provider-independent fake stdio process: initialize, MCP session creation/load fallback, assistant text split between tool calls with a final answer, MCP tool calls, turn ids unique across processes, tool/usage events, permission option IDs and forged MCP identity refusal, cancellation, pending-call shutdown and malformed-output restart |
| ACP capability defaults | `faifocode_provider_compatibility_tests`, `faifocode_daemon_cursor_adapter_tests` | Missing/null/wrong-type capability fields, boolean controls/reset and actual session/load suppression; fake Cursor explicitly advertises implemented features |
| Provider line scanning | `faifocode_provider_line_reader_tests` | Deep array/object streams, chunk/depth bounds, JSON escapes/Unicode, invalid metadata, dotted-key isolation, next-line/reset recovery and a fresh-child POSIX peak-memory bound; no live provider |
| Daemon protocol/storage | `faifocode_daemon_protocol_tests` | framing, journal, deduplication, approval expiry, inherited macOS access-control entries removed from state, journal, media and refs and an exposed token replaced, a second daemon refused while the first holds hour-old locks, a deleted worktree matched to its repository by name without listing its folder |
| Daemon autorelease pools (macOS) | `faifocode_daemon_autorelease_pool_tests` | `DaemonApplication`, the daemon's and job executor's application object, drains an Objective-C autorelease pool around each event delivery (QCoreApplication's event loop on macOS never does): posted events, timer callbacks and events on a worker thread release what they autorelease when the delivery ends, and a nested event loop inside a delivery keeps the pools balanced; git reads on a thread pool's thread, which handles no events, keep no copy of the environment |
| Schedule protocol (ADR 0126) | `faifocode_schedule_protocol_tests` | schedule documents, requests and events for all four targets and run statuses; unknown fields, empty prompt, missing target and bad enums; server-owned `created_by`; timestamps must carry `Z` or a numeric offset |
| Scheduled catch-up after sleep (ADR 0126) | `faifocode_schedule_wake_tests` | simulated wake notifications on a running `SessionHost`: each missed schedule is caught up or recorded missed once however many arrive, a closed watch and a stopped host run nothing, and a wake from another thread runs on the host's thread; macOS and Windows accept the registration; on Windows only the two resume events wake; on macOS the message of a wake, put on the port IOKit sends to, arrives although the main run loop never runs. No test puts a machine to sleep |
| Schedules and Pull requests of a Linux machine's workbench (ADR 0144) | `faifocode_machine_services_end_to_end_tests`, `faifocode_pull_request_facts_tests`, `faifocode_schedule_client_tests` | a real `faifoengine` behind a loopback `sshd` (skips without one) in another time zone, with FakeCodex and a scripted `gh`: a composer send creates a schedule there, its times name their zone, edit, pause and delete, This Mac's window stays empty; signed-out guidance names the machine and its rows appear after sign-in; a team's page shows the pull request of its task, read there with the machine's `gh`, and keeps it when the machine goes away; a lost connection keeps the last state read-only; an old daemon on a fake link asks for an update. `FAIFOCODE_E2E_SCREENSHOTS=<folder>` saves the windows |
| Terminal of a Linux machine's workbench (ADR 0144) | `faifocode_terminal_backend_tests` (Lite), `faifocode_daemon_pty_backend_tests`, `faifocode_machine_terminal_end_to_end_tests` | a terminal given a backend: late start and failure, lost connection, close and detach, output parsed when the signal returns and not copied, a paste taken whole or not at all, old output read quietly and in its own grid, its command blocks without a duration and without Re-run until the terminal takes input; `pty/1` against a fake daemon: input order and refusal, reconnect with missed or lost output, a tab closed while opening, attaching or disconnected, a daemon that ends a shell for anyone refused, Re-run off until late old output has been read, an attach whose answer was lost, a key beside 40 other calls; a real shell behind a loopback sshd on Linux: size, colours, paste, 400,000 lines, the network cut during 2,000,000 more, vim across a cut and a new window, a shell offered to the next window, and a new terminal beside the one shown. The vim test uses the one on `PATH` or `FAIFOCODE_E2E_VIM=<path of vim>`, and is skipped without either; `FAIFOCODE_E2E_SCREENSHOTS=<folder>` saves the window in dark and light. Elsewhere the last one checks that the window refuses and opens no local shell. |
| Schedules window | `faifocode_schedule_client_tests`, `faifocode_schedule_window_tests`, `faifocode_composer_schedule_tests` | one client applies schedule events without a reload and keeps them over an older answer, even one stamped the same millisecond; a rule names the offset of its own date across a summer time change; the next run shown is the one the daemon's `nextRunAfter` picks, for every kind of rule and for skipped and repeated clock times; a send whose time has passed, by this computer's clock or the machine's, keeps the draft and leaves no schedule behind; the manager is edit-only, validates before update, shows daemon errors, and View › Schedules… opens one window. `QT_QPA_PLATFORM=offscreen` and `FAIFOCODE_SCHEDULE_CAPTURE=<dir>` on the window test save light and dark grabs of the list, empty state, editor, validation, delete confirmation, 900×600 minimum and the View item. `FAIFOCODE_COMPOSER_SCHEDULE_CAPTURE=<dir>` on the composer test saves the clock, Send now popover, Repeat, existing-conversation menu, scheduled-run marker and failure toast |
| Daemon challenge v2 (#85) | `faifocode_daemon_machine_challenge_tests` | hosted service conformance bytes/signature, strict schema and machine/key binding, no legacy retry or credential request on rejection, and real HTTP serialization/signing with an in-memory credential store |
| Cost of Qt hashes | `faifocode_openssl_provider_tests` | with OpenSSL's default provider held by `keepDefaultProviderLoaded`, separate Qt hashes cost about what one reused object does. Without the call it fails only on a Qt that hashes with OpenSSL, such as Homebrew's 6.12 |
| Path ids in heartbeats | `faifocode_daemon_path_id_cache_tests` | an id stays the HMAC-SHA-256 of kind and path the relay already knows; a known path is not hashed again, another salt or a full cache starts over, an empty salt has no id, and threads using different salts each get their own ids |
| Control v2 primitives | `faifocode_control_crypto_primitives_tests`, `faifocode_control_crypto_parity_tests` | `faifocode_control_crypto_primitives` alone (QtCore and OpenSSL): RFC 8032 Ed25519 signing and verification, refusal of changed messages, signatures and keys and of wrong lengths, generated key pairs, base64url, canonical arrays and key fingerprints; the parity suite compares those with `CloudCrypto`'s static API on Unicode, numbers, null and nested arrays, and `CloudCrypto::sign` with a stored key against the passed-key primitive |
| Sealed worktree names | `faifocode_worktree_catalog_fixture_tests` | `tests/fixtures/worktree-catalog/v1.json`, the vectors every client shares: the sealing code still writes exactly this file, a paired device accepts each genuine key and envelope and rejects each forged, moved, changed or outdated one, and labels are cut at a character within the size limit. Only published test keys. `FAIFOCODE_WRITE_WORKTREE_CATALOG_FIXTURE=1` writes the file again |
| No readable names leave the machine | `faifocode_readable_names_tests` | every request to a fake hosted service and every log line searched for sample conversation titles and folder, repository and worktree names: heartbeats, a draft, a conversation in a new worktree, a failed one, a rename, a failed command and the worktree picker, with a service that takes sealed names, one without `worktrees.sealed/1`, and one that refuses conversation or worktree names |
| Key of the worktree list | `faifocode_worktree_catalog_key_tests`, `faifocode_worktree_catalog_upload_tests` | with a fake clock, an in-memory credential store and paired devices that open what is sealed: when a key is made, kept, wrapped again and replaced; that a removed device opens nothing sealed later; that an unreadable store, pin or device list replaces no key; generations that always increase and refuse numbers that cannot be right; waits after refusals. With a fake hosted service: which heartbeats carry sealed names, the repeat without them after a refusal, no new field or request for a service without `worktrees.sealed/1`, a phone's worktree request, the whole list with a prepared conversation, sign-out and pruning |
| Journal usage retention (#128) | `faifocode_daemon_usage_retention_tests` | final usage samples, unchanged content/order, replay/page agreement, revision fencing, latest 20 actual turns including sequence gaps, raw-event acknowledgment, active/open/recent/question/approval/generation guards, bounded scan progress, transactional rollback and nonblocking writer contention with timeout restoration; legacy inline generated-image pixels removed one large payload per pass with prompt and path kept, only after acknowledgement and outside the latest 20 turns (ADR 0098), and with a session host, a 512 px JPEG preview of a real PNG kept as a media reference (ADR 0101); inline tool-result images replaced by `history_retention` placeholders in place, including rows trimmed by an earlier text pass and chunked payloads that contain an image, while text-only oversize payloads stay and probing a backlog of them is charged to the per-pass budget (ADR 0099) |
| Replaced task lists (ADR 2026-12-27) | `faifocode_daemon_task_snapshot_tests` | the newest list and every other row stay, projection revision included; the same tasks after a replay from any cursor and after a restart; lists the slowest client has not acknowledged stay, also when it registered late; rows that stay do not hide those behind them; row, byte, time and conversation budgets, with no time at all the same result in single steps, a sweep that a restart interrupts; a busy writer and a failed delete remove nothing; history pages and replay pages with a pass between them; a fork being copied, other generations and manifests with their payloads; the Forever setting; actual prepared plans; a rest after a slow pass; a started engine cleans an old journal. `FAIFOCODE_MEASURE_TASK_SNAPSHOTS=100` measures size, pass times and event writes on a synthetic journal of about 1 GB |
| Copying the journal's log aside (ADR 2026-12-27) | `faifocode_daemon_journal_checkpoint_tests` | with a copy that the test holds still: it runs on another thread and its connection is closed there; automatic checkpoints are off meanwhile and back on after it ends, fails or passes its time limit; nothing removed starts no copy; a started engine answers an IPC request that writes the journal and runs no second pass; only the pass commits with `synchronous=NORMAL`, and `FULL` is back after a success, an error, another writer and a pass with nothing to remove; a slow copy is followed by a minute's rest; an engine stopped during a copy waits for it, and the journal opens again, exclusively too. `FAIFOCODE_MEASURE_TASK_SNAPSHOTS=50` measures how long IPC requests take with and without a sweep, and the steps, thread CPU time and machine load of each pass |
| Acknowledged delivery cleanup (ADR 0049) | `faifocode_daemon_ack_retention_tests` | Qt backlog ACK, row/byte budgets and actual prepared plans; slowest/new client and generation fences; queue fairness/reopen; NUL/oversized/binary values; capability deferral; atomic ACK/queue writes and rollback/retry |
| Cloud cache retention (ADR 0053) | `faifocode_daemon_cloud_cache_retention_tests`, `faifocode_daemon_cloud_privacy_tests` | ACK row/byte/reopen bounds; exact ciphertext receipts, pending resets, stale cursor/account callbacks and legacy migration; isolated invalidation; unsupported rows; actual prepared plans; ignored/aborted/commit rollback and busy restoration; atomic scoped recovery cursor, receipt failure through retry/reopen; accepted uploads and restart never rewrite the credential store; transport fails closed on failed policy/turn invalidation |
| Pairing without a second approval (ADR 2026-12-15) | `faifocode_daemon_cloud_privacy_tests`, `faifocode_remote_workspace_tests`, `faifocode_linux_machines_tests`, `faifocode_remote_control_client_tests` | daemon: a created ticket is watched and its claim approved and pinned once its keys reproduce the digest, a substituted claim ends the watch unapproved, approval happens once, revoking stops the watch. Connections: a scan shows the phone connecting and closes approved, with no code or approve button. Linux card: no Check link or Check approval; Enter on a bad link explains it. Control v2 client: a refresh naming no entitlements keeps the session's, one naming them replaces them |
| Quitting with a daemon answer on its way | `faifocode_remote_workspace_tests` | a fake daemon holds `remote.status` until the app's shared Linux machine set is gone; Connections shows the late answer without that set, both when this computer is linked and when a browser sign-in just finished |
| Staying reachable through the relay | `faifocode_daemon_relay_wakeups_tests`, `faifocode_daemon_relay_reachability_tests` | sockets through a local path that can freeze without closing TCP: an unanswered ping, a handshake never answered, a wake with an open, a pending and no socket; early closes keep short waits and a revoked machine does not; the log lines, their limit and what they never hold. Heartbeats on a fake transport: a stuck one and a stuck credential request are replaced, one that is given up leaves a command's request alone, slow worktrees send the published snapshot without deleted conversations and with the current worktrees, or no conversation right after a start, a secret in place of a failure code stays out of the log, a path change sends one now |
| TLS after an update, engine log | `faifocode_daemon_secure_transport_tests`, `faifocode_remote_workspace_tests` | a process without a TLS plugin logs one error, sends nothing and reports `tls_unavailable`, which Connections shows; the real engine, stopped by a state directory it cannot create, has loaded its TLS plugin and stamps every line. Replacing the bundle under a running engine is not automated |
| Stalled control connection | `faifocode_daemon_stalled_transport_tests` (engine), `faifocode_remote_stalled_transport_tests` (Desktop Control v2 client) | a local TLS relay that never answers the first handshake: the timed-out request and the one queued behind it both end, and the next request opens a new connection and is answered; a request that times out while another is answered keeps the pooled connections. Self-signed localhost identity generated per run, no network beyond loopback |
| Event-forwarding events | `faifocode_daemon_forward_only_upload_tests` | `events.forward_only/1` in a heartbeat answer stops event uploads while heartbeats go on; the heartbeat lists exactly the five capabilities the daemon serves, this one included; withdrawing moves every session's upload cursor to the journal head in one credential commit (none on failure), keeps the journal and uploads only later events; a restart after withdrawing keeps the events journaled meanwhile until the next acknowledged upload; an upload chunk does not read the cursor from the credential store; repeated toggles upload each event once; a restart stays event-forwarding until the next answer; an upload in flight across the change never moves the cursor back; a long run of events while event-forwarding keeps the journal within the last 2,000 events plus one release step and one cleanup pass and sends nothing; a client that has not acknowledged keeps every event after its cursor, a lower second client holds the fence lower, and both letting go frees them; withdrawing after a long run still resumes after the head and uploads only later events, and repeated on/off keeps the journal bounded; an upload refused with `events_forward_only` turns forwarding on without a retry wait, later events are not uploaded, an answer without the capability is ignored until the hold after the refusal passes and then resumes after the head; an upload refused with 429 `append_rate_limited` waits, stays journaled and is sent again once the wait passes |
| Unchanged heartbeats | `faifocode_daemon_unchanged_heartbeat_tests` | a heartbeat whose one batch matches the snapshot the last answer named sends only that digest as `unchanged` (machine, version and capabilities, no sessions, worktrees or deletions) until the snapshot changes or an answer stops naming it; 409 `snapshot_required` and 422 send the full snapshot in the same heartbeat; any other failure forgets the digest; a relay that answers no digest and a heartbeat with pending deletions always send the full snapshot; a heartbeat of several batches names each one and sends one unchanged request for all of them, but only after an answer whose `snapshotBatches` covers every batch, and every batch again once one changes, they are split another way, the digest is refused or a batch fails; a session the relay refuses as another machine's stays out of the heartbeats built from the journal, stays refused, and the rest get their digest; it is offered again an hour after its last refusal, and other refusal codes do not hold a session back |
| Desktop event feed | `faifocode_remote_event_feed_tests` | Scripted frames and an in-memory cursor store, no socket: subscribe/unsubscribe under 4 KiB; oversize, unknown, malformed, non-increasing, over-100-event and mixed-generation frames refused with no content in the error and no cursor change; subscribing after each stored cursor on every connection; each event delivered once and in order, late and repeated events dropped, cursor never lowered; `gap` and `frames.dropped` subscribe again after the cursor; `session.reset` ignores events until the window is adopted, then subscribes after its snapshot; generation changes; restart persistence, saves per page and per 50 live events, a failed save keeping the cursor dirty; numbers beyond 2^53 or not finite refused; redelivery after a lost save deduplicated by cursor; a failed or damaged read never overwritten and never subscribing from 0, retried on reconnect; credential cursors in one record, read once and written once per save for 1 or 40 conversations, without conversation ids |
| Desktop event-forwarding socket | `faifocode_remote_event_stream_tests`, `faifocode_remote_relay_backend_tests` | Scripted peer, no network: socket URL and bearer token, doubling reconnect wait starting over after a healthy connection, no-token retries, a revoked device stopping the link, sends wrapped per machine within 4 KiB, routing by machine, notices ignored; the stream subscribing after the stored cursor on every open, delivering once across reconnects, ignoring other machines, waiting longer while drops repeat, reporting an offline host until its frames return, reload on reset or an unopenable event, following after a window cursor. Backend: a forwarding host read from frames only (no stored-event reads), decrypted and deduplicated, a forged event or one without its key reloading the window and not shown, capabilities listed once without the peer-transport capability and retried after a failure, listing sent at pairing, the offline notice and a reloaded window in the conversation view (`faifocode_machine_conversation_tests`), no socket without the flag, offline reporting and reconnect, a withdrawn flag returning to polling |
| Journal metadata retention (ADR 0050/0052) | `faifocode_daemon_metadata_retention_tests` | completed deletion work GC, exact indexed round-robin pending pages, malformed targets and ignored completion writes; actual 256th command/audit backlog path and clock rollback; shared age/cap row/byte bounds; cursor reopen, malformed-row fairness and orphan generation guards; actual prepared query plans; abort/ignored-write/commit rollback, busy writer and missing byte-length capability |
| Staged attachment expiry/cancellation (ADR 0051/0054) | `faifocode_daemon_attachment_retention_tests` | actual upload-begin and explicit cancellation backlog paths, bounded candidates across 100k other-revision chunks, invalid-input side effects, manifest/chunk row and byte budgets, retirement/reopen/ID reuse, current/unknown parent protection, revision/generation isolation, actual prepared query plans, ignored/aborted writes, commit rollback and busy/capability deferral |
| Global payload GC (ADR 0048) | `faifocode_daemon_garbage_collection_tests` | Qt reopen/256th-command raw-backlog regression; actual indexed query plans and same-item replay backlog; metadata/chunk work and byte budgets; shared/generation fences, cursor restart/wrap, unsupported rows; abort/ignored-write/commit rollback; busy writer and WAL reader |
| Journal space (#128) | `faifocode_daemon_journal_space_tests` | the move to incremental vacuum keeps every row, drops the free pages and the copy is owner-only; an interrupted copy is discarded; an unreadable journal, or one open in an older daemon, is left as it is; new journals start on incremental vacuum; batched reclaim, the file shrinking while open, readers deferring the checkpoint, then the log emptying, without a wait, and the minimum; one daemon per journal |
| Economic context harness | `faifocode_context_harness_tests` | strict window validation, journal migration/inheritance, Codex start/resume/fork/reset, idle configuration fences, Claude inherited turn options; fake providers only |
| Browser provider wiring | `faifocode_browser_provider_integration_tests` | host routing instructions for direct/daemon Codex and new/resumed Claude/Cursor, prompt/image preservation, scoped approvals, and window setting propagation on new and resumed turns |
| Agent's browser tab | `faifocode_browser_tab_host_tests` | owner-only watching and raising a named live window, fallback state, browser token scope and lifetime, page state and watch limits, one picture per watch with a slow client, nothing in the journal or log, stop/running order and the socket and token each conversation gets; fake providers on the real local socket |
| Agent's browser tab, whole path | `faifocode_browser_tabs_path_tests` | real daemon and browser worker, local pages, a main window and fake Codex. The window cases cover the Settings toggle, headless fallback, action geometry and keyboard activation, selecting one preview tab, and avoiding a second pointer. AS-001 to AS-006 also cover preview, page closure and cleanup |
| Agent's browser tab, performance | `faifocode_browser_tabs_benchmark` (not built or run by default) | frame rate, p50 and p95 from a page change to the painted frame, picture size, and CPU of daemon, desktop, worker and browser with no tab, at rest, changing twice a second, scrolling and animating. `cmake --build <dir> --target faifocode_browser_tabs_benchmark`, then run it; `FAIFOCODE_BENCHMARK_SECONDS` sets the time per scenario. It exits 1 when a picture, or every time in a moving scenario, is missing |

The whole-path test needs Node.js 22 or later and `npm ci` in `apps/browser`.
CMake picks Node from `PATH`. Set `-DFAIFOCODE_PATH_TEST_NODE=<node executable>`
when configuring if the machine has multiple versions. The
`chromeSettingReachesTheWorker:fallback` row uses the checkout's Playwright
Chromium from `npm run install:browser`. Keep `PLAYWRIGHT_BROWSERS_PATH` the same
for installation and testing if you use a custom path.

For changes to semantic tools or guidance, run the focused MCP, semantic
view/changes/self/query, wait, diagnostic pagination and source-digest tests
in `apps/browser/test`. Check both legacy reads and explicitly requested views.
Changes to the host reading policy also run
`faifocode_browser_provider_integration_tests` with scripted providers.
The [before-and-after replay](browser-semantic-comparison.md) is separate from
routine tests and requires a pinned Chrome version and local fixtures only.

Run the test executable directly in a desktop session for
`chromeSettingReachesTheWorker:window`, with
`FAIFOCODE_TEST_REQUIRE_BROWSER_WINDOW=1` so a headless result fails the test.
Use `FAIFOCODE_BROWSER_ENGINE=chrome` for installed Google Chrome or `bundled`
for Chrome for Testing. Use `FAIFOCODE_BROWSER_TAB_CAPTURE_DIR` to save light and
dark Settings and transcript captures.

- On Linux, use Xvfb with a window manager and `QT_QPA_PLATFORM=xcb`, or use an
  X11 desktop. Install the Qt xcb plugin's runtime libraries, including
  `libxcb-cursor0`, `libxcb-shape0` and `libxkbcommon-x11-0` on Ubuntu, and
  the runtime libraries for both Chrome and Playwright Chromium. The browser
  sandbox requires user namespaces. In a Linux test container, run as a non-root
  user with a seccomp profile that permits the sandbox to start. See
  [Playwright's Docker configuration](https://playwright.dev/docs/docker#crawling-and-scraping).
- On Windows, run `faifocode_browser_tabs_path_tests.exe` under a signed-in
  desktop user with `QT_QPA_PLATFORM=windows` and the MSVC build's Qt and Python
  on `PATH`. A scheduled task can launch the test in that user's interactive
  session. `QT_QUICK_BACKEND=software` and `QSG_RENDER_LOOP=basic` select a
  software-rendered Qt preview while Chrome runs in the desktop session. The
  `fallback` row also supports `QT_QPA_PLATFORM=offscreen` without a desktop.
| Daemon Claude adapter | `faifocode_daemon_claude_adapter_tests` | sidecar turns, approvals, handoff |
| Stop of a Claude turn | `faifocode_claude_sidecar_tests` (`stop-process-tree.test.mjs`), on Windows also `faifocode_claude_stop_windows_tests` | fake SDK and fake engine: the turn waits for the job to end, a live background task keeps its CLI, a second Stop, a Stop while the CLI starts, a CLI that cannot be put in a job, an engine that never answers; on Windows the real adapter and sidecar with a stand-in CLI: a command under its shell and one whose shell already exited are both gone when the turn reports stopped, the next turn runs, and only a descendant of the sidecar is attached. No provider |
| Provider handoff history | `faifocode_provider_handoff_tests` | history after delivery acknowledgment, compacted cursor gaps, event/byte-limited paging, session/generation isolation |
| Team task steps (ADR 2026-12-09) | `faifocode_team_task_steps_tests`, `faifocode_team_agent_tools_tests`, `faifocode_team_page_tests` | coordinator on a real journal with a fake host: a task created with steps keeps each criterion in its step across a restart and sends `steps`, `current_step` and each criterion's `step` only for such a task; criteria with steps, a step without title or criteria, an unknown kind, more than 20 criteria and a developer are refused; the assignment lists the criteria under their steps; the current step follows the met marks; `addStep` wraps a plain task's criteria in a first step; `removeStep` drops a step with its criteria and marks, moves the later steps' criteria up, keeps the history and survives a restart, and refuses the last step, a step out of range, a done task and a developer; replacing the criteria keeps their steps and marks; `foldTask` moves an untouched To do task into another as its last step with its marks, carries and remaps dependencies, never reuses the id and survives a restart, and refuses an assigned task, itself, a developer and a dependency circle; a document with odd step indices is normalized. Through the agent tools: the leader creates a task with steps, adds a follow-up step, removes it by its number from 1 and folds a To do task, a developer is refused, and `team_tasks` shows the step progress. Desktop: the dialog shows the steps, opens only the step in progress, folds and opens steps, removes a step after the user confirms (`team.task.step.remove`), offers no removal for a single step or a done task, and the board names the current step. No provider |
| Team planning by pull request (ADR 2026-12-14) | `faifocode_team_planning_pull_request_tests`, `faifocode_team_protocol_tests`, `faifocode_team_leader_checkout_tests`, `faifocode_team_page_tests` | coordinator on a real journal with a fake host and fake remote: opening planning numbers the plan branch, holds only unstarted tasks and refuses the leader's tasks; the plan branch's pull request is found, a closed one or one into another base is dropped, and the merge ends planning across a restart and tells the leader to split the plan; the Markdown plan answers `plan_read_only`. Protocol: `team.create` with `planning_mode` `pull_request` or `document`, `team.update` opens and ends planning. Desktop: **New planning**, the planning banner with its branch, the plan PR link and the read-only earlier plan. No provider, no network |
| Team SDD artifact validation | `faifocode_team_sdd_artifacts_tests` | Qt Core fixture using the four task-filter examples from the [artifact contract](../tasks/team-sdd/artifacts.md). Covers baseline operations, artifact dependencies, coverage, lanes, cycles, verification, reader limits, byte locations and unsafe snapshot entries. Uses local data only. |
| Team without a reviewer (ADR 2026-12-14) | `faifocode_team_reviewers_tests`, `faifocode_team_store_tests`, `faifocode_team_protocol_tests`, `faifocode_team_agent_tools_tests`, `faifocode_team_dialogs_tests`, `faifocode_sidebar_teams_tests` | coordinator: the leader holds the one review slot, is sent the review where it is (no worktree move), its verdict moves the task and seals `leader_review`, the slot survives a restart; a joining reviewer takes the review in flight as the same round and the leader's late answer is ignored; the last reviewer leaving or deleted hands the reviews back without a pause; a leader on Codex without Full access keeps the last reviewer, refuses a team without one and leaves a deleted reviewer's team paused. Protocol: an empty `reviewers` creates the team, a Codex leader is refused before any conversation starts. Desktop: New team offers 0/1/2 reviewers, 0 sends an empty `reviewers`, disables the reviewer's agent and refuses a leader that cannot review; the last reviewer can leave |
| Sidebar multiple selection | `faifocode_sidebar_multi_select_tests` | ⌘-click (Ctrl elsewhere) toggles and adds the open conversation, Shift-click takes the rows shown from the last one clicked, team branches included, a plain click or Escape clears, neither modifier click opens a conversation; a context menu on a selected row is the selection's, elsewhere it clears the selection. Delete leaves every leader, a selected team's conversations count once; Archive archives loose conversations and deletes a selected team with all its conversations and worktrees; the confirmation offers "Also delete worktrees with changes" only for teams and has nothing to accept while one runs; `removeLinkedWorktree` keeps a dirty worktree unless told to discard and never removes a main checkout |
| Leader updates (ADR 2026-12-30) | `faifocode_team_leader_updates_tests` | coordinator with a fake runtime: the class of each update, holds that count from the first one, what takes the rest along, settings that apply to running teams, a team's own values, refused values, and `leader_waiting` for an idle, busy and paused team; then the scripted fake providers: a held message, its receipt and the request that takes it along |
| Leader updates, desktop (ADR 2026-12-30) | `faifocode_team_leader_updates_dialog_tests`, `faifocode_team_page_refresh_tests`, `faifocode_sidebar_members_tests`, the agent workspace view's session tests | the Settings section and the team's dialog against a fake daemon, saved choices, custom values and refusals; the leader's row, chat notice and sidebar clock while it gathers. `FAIFOCODE_LEADER_UPDATES_CAPTURE=<folder>` saves screenshots |
| Leader context overhead (ADR 2026-12-21) | `faifocode_leader_context_budget_tests`, `faifocode_team_digest_actor_tests`, `faifocode_team_agent_tools_tests`, `faifocode_daemon_worktree_context_tests`, `faifocode_agent_messaging_tests`, `faifocode_provider_handoff_tests` | synthetic input only: 40 leader turns, 36 digests, `tools/list` for each role and two screenshots, each part printed in bytes (`context-budget` lines) and held to a bound; to compare revisions, run the same test file on each. Digest: one routine line a task with the newest note and checks, no line of its own from a member's text, whole characters, every update opened again through `updates_before` after a restart, refused to other roles. Execution context: whole after a switch, a compaction, a failed turn and a restart, short otherwise. Images: `high` for a Codex leader, the sender's `original` kept, other roles and providers untouched, the stored original named, nothing sent again on the next turn or after a provider change |
| Team context reset (ADR 0114 §11) | `faifocode_team_context_reset_tests` | coordinator with a fake runtime: task boundary for developers and reviewers, threshold for every role, `cache_cold` for every role (the idle and the 50,000-token size both needed, unknown size or turn end, `never`, an idle of 0, the older reasons first), `threshold` and `never`, a threshold of 0, a new thread adopted, `context_size` at and below the limit, custom and disabled limits, the limits by role of a new team, of one saved before them and through `team.create`, one update with the old and new values, settings validated and kept, briefing within 4 KiB with multibyte truncation, deduplicated task file hints and criteria excerpts, and the leader's 20 open tasks; then the scripted fake providers: the leader's team turns start fresh past the threshold with the transcript note and briefing, user turns never do, a woken leader starts fresh with `cache_cold` on a fake clock timed from the end of a long turn, and a transcript that cannot be written keeps the thread; ADR 0142: a reviewer's context parked at a task change and resumed on return with its own turns counted; since 2026-12-09 a reviewer keeps one context per pull request (no turn, size or cold-cache reset under either policy, resumed past every rule for the same provider, every open task's context kept); not resumed for another provider, at the turn or size threshold or with a cold cache, at most four parked for open tasks, parked contexts stored and read back, the briefing's last review with six findings and the `git diff` since, a provider handoff's context taking the next turn's task (a review that comes back is not a new task), parked contexts kept when a new thread is adopted, and through the daemon a developer, on Codex and on Cursor, that returns to T-1 resumes T-1's thread with `session.context_resumed` and the note (Cursor loads it by name, never a fresh thread in another worktree); `faifocode_team_flow_tests` checks end to end that a blocked question wakes the idle leader at once and flushes a pending routine digest |
| Leader handover (ADR 2026-12-29) | `faifocode_team_leader_handover_tests`, `faifocode_sidebar_teams_tests` | daemon with a fake Claude: note opens the new context, busy leader, failed, stopped and note-less turns, messages meanwhile, restart, UTF-8 cut; menu only for the leader |
| Leader handover limit (ADR 2026-12-29) | `faifocode_team_handover_limit_tests`, `faifocode_team_context_settings_tests`, `faifocode_new_team_form_tests`, `faifocode_team_form_fields_tests` | daemon with a fake Claude: range and order against the context limit, no compaction, off, below, equal and above it, context-limit and manual compaction, failed handover, paused team, restart, awaiting reply; the desktop fields, new-team default and an engine without the feature |
| Team refresh and past rounds (ADR 2026-12-28) | `faifocode_team_refresh_tests`, `faifocode_team_refresh_remote_tests`, `faifocode_team_refresh_fixture_tests`, `faifocode_team_refresh_dialog_tests` | coordinator and daemon with fake providers: what is archived and what stays, busy blockers, new threads for developers and reviewers only, history deletion across a restart; paired-device commands with `expires_at`, the `DELETE` confirmation and redelivery, compared with `tests/daemon/fixtures/team-refresh-v1.json`; the sealed metadata sample; the desktop dialogs against a fake engine, light, dark and every zoom step |
| Worktrees removed with a refresh (`teams.refresh_worktrees/1`) | `faifocode_team_refresh_worktrees_tests`, `faifocode_team_refresh_dialog_tests` | daemon with fake providers and real Git in a temporary repository: only ticked worktrees go, locked and changed ones stay with a reason, a refused refresh removes nothing, freed tasks move to the round, a command delivered again closes one round; dialog with a fake engine: groups, counts, a slow or failed list, an engine without the feature, what stayed |
| Reading the handover before a refresh (ADR 2026-12-29) | `faifocode_team_refresh_handover_tests`, `faifocode_team_refresh_dialog_tests` | daemon with a fake Claude: the whole flow, the team hold and queued messages, discard, the three ways on after a failure, restarts, retried and late saves, old clients and paired devices, compared with `tests/daemon/fixtures/team-refresh-handover-v1.json`; the dialog steps against a fake engine. `FAIFOCODE_TEAM_REFRESH_CAPTURE=<folder>` saves light and dark pictures |
| Read marker | `faifocode_read_marker_tests`, `faifocode_desktop_session_discovery_tests`, `faifocode_turn_acceptance_tests`, `faifocode_idle_compaction_tests` | scripted fake providers: a rename or background job state recorded before or after `session.mark_seen` leaves the conversation read, across a restart too; a result, failure, approval, agent message or unknown type does not; a late mark for one turn does not hide the next; the marker query seeks the primary key and is bounded |
| Idle compaction (ADR 0139) | `faifocode_idle_compaction_tests`, `faifocode_daemon_push_signal_tests`, `faifocode_claude_credentials_settings_tests` | policy: 90% of a Claude 1-hour or assumed Codex 30-minute cache, never a 5-minute cache, other providers or developers, after a compaction or when turned off; refusals when lapsed, small, busy or without a thread; then the scripted fake providers on a fake clock: Claude at 54 minutes (not 53) with `/compact` and `compact: true`, a read conversation stays read, a short cache, a small context and a late timer left alone, Codex through `thread/compact/start` at 27 minutes, `agent.options.*` with revision conflicts, invalid input and the control v2 refusal, and an unfinished reviewer's current task compacts while a completed or switched task does not; no push signal for a compaction; the Settings checkbox applies with the daemon revision and shows a conflict |
| Manual compaction (ADR 2026-12-21) | `faifocode_manual_compaction_tests`, `faifocode_idle_compaction_tests`, `faifocode_desktop_daemon_client_tests`, `faifocode_provider_transcript_tests`, `faifocode_provider_compatibility_tests`, `faifocode_agent_tests` | scripted fake providers on a fake clock. Codex and Claude: the same thread, generation, provider and context revision, a repeated request compacts once, no-op reported as not compacted, failure, Stop, every refusal with its reason, a team leader in a Git checkout (also while it moves) alone and against the post-turn compaction, a waiting reply kept, and a manual request just before the idle one or at the end of a leader's large turn compacts once. Copilot and Antigravity: the advertised command as one text block, refused when absent, differently named, withdrawn or after the agent stopped, failure and Stop. Desktop with a real daemon: the composer's `/compact` for every provider, the wording of its end and the next message; the slash menu follows the conversation's agent. No provider quota |
| Session handover (ADR 2026-12-30) | `faifocode_session_handover_tests`, `faifocode_idle_compaction_tests`, `faifocode_claude_credentials_settings_tests`, `faifocode_agent_workspace_interaction_tests` | scripted fake provider: the next turn opens a new thread with the note, read once; a turn above the saved limit hands over by itself; a client without the limit leaves it; refusals. No provider quota |
| Held-message Desktop release (#130) | `faifocode_agent_messaging_tests`, `faifocode_provider_transcript_tests`; Agent Workspace `heldMessageRequiresExplicitClickAndFencesDuplicates` | scoped authorization, all three guards, whole-batch validation, busy receiver, agent/remote refusal, expiry/deletion/generation fences, command replay, recovery before/after the durable input, explicit click/retry and typed notice projection; fake providers only |
| Agent messaging (ADR 0027) | `faifocode_agent_messaging_tests` | number allocation, uniqueness, restart stability and legacy-journal backfill; idle delivery and automatic reply from the final answer; busy receivers batched at turn end; `urgent` steering of a running turn; hop, chain and hourly holds released with the next user turn, the per-sender backlog and the per-turn delivery budget measured on the serialized message (escapes and sender title), with oversize messages refused at send, and the 24-hour request expiry; `#NNNN` references; token, number, size and reply validation; deletion quarantine and token revocation; per-provider `faifocode_agents` injection (Claude `mcpServers`, Codex dotted per-thread config, Cursor ACP); agent-token IPC scope without broadcasts; MCP tool mapping; `sent` and `replied` notices and the running automatic turn's sender in `session.list`; the number and that sender sealed into the phone's session metadata (`faifocode_daemon_cloud_privacy_tests`); Desktop notice text (`faifocode_provider_transcript_tests`) and the sidebar "from #N" label (`faifocode_workspace_tests`). Fake providers only; the one authorized live run is recorded in ADR 0027 |
| Conversation fork | `faifocode_daemon_session_fork_tests` | `threadFork` gating, Codex/Claude native fork, transcript copy at the same cursors, idempotent retry, active source isolation and unknown refusal, next turn resumes the forked thread; a fork of an archived conversation is unarchived and outlives its source's expiry (ADR 0100) |
| Daemon Cursor adapter | `faifocode_daemon_cursor_adapter_tests` | ACP turns, login/install errors, approvals, an approval from a restarted process that reuses an unanswered question's request id is answered as an approval, missing/false/mistyped `loadSession` skips `session/load`, `agent models` fixtures, a CLI from 2026.11.11 started with `--trust` and an older one without it |
| Provider CLI compatibility | `faifocode_provider_compatibility_tests` | version parsing and statuses, manifest, Homebrew update command, version probe cache, outdated CLI blocked, untested CLI journaled once, `provider.runtime_status`, dialects and capabilities, `-32601` narrowing and steer gate, unknown Codex input (ignored notifications counted, protocol errors, declined requests, unknown item types) |
| Copilot CLI policy | `faifocode_copilot_cli_tests` | injected macOS/Linux/Windows discovery, override precedence/refusal, PATH and fallback order, runnable-file checks, native and Windows wrapper invocation, authentication versus network/model/policy errors, and daemon `--copilot` parsing through `--build-info`; never launches Copilot; a local fake `.cmd` runs only on Windows |
| Dev-build agent updates | `faifocode_agent_updater_tests`, `faifocode_agent_updates_policy_tests`, `faifocode_production_control_tests` | npm, Homebrew formula and cask detection from the resolved path, version order, npm reinstall only for a newer version and with the CLI's own prefix, no install while a turn runs and a sooner retry, Cursor `agent update`, missing CLI or npm runs nothing, the sidecar SDK installed into a copy (never the bundle), a wrong npm result kept out, a copy unused after the bundled files or SDK change, old copies removed on every pass, also while turns run, but never the current, previous or running copy, a link, another folder, one replaced after it was listed, or anything when `current` cannot be read; the configure policy (on only for dev relays, `ON` refused for staging, production and Sparkle builds) and `agent_updates` in `--build-info` refused for production or when it differs from the build. Fake npm, Homebrew and CLIs: no network |
| Provider readiness | `faifocode_provider_readiness_tests` | version check before probes, Claude `runtime_missing`, probe `since` kept per state, reported failures outrank an account until a working turn, limits until reset, owner-only persistence across restarts, Codex `account/read` and Cursor `cli-config.json` probes, per-platform commands, `runtime.error` codes (structured first, the #170 messages), Check again keeps an unexpired limit and reports a CLI file that is not a program as `missing`; in `faifocode_provider_compatibility_tests`, a limited Codex turn is coded and keeps its reset, and a working turn clears a persisted failure |
| Provider setup guide | `faifocode_provider_setup_guide_tests`, `faifocode_settings_integration_tests`, `faifocode_agent_tests` (`providerSetup*`, `claudeSignOutGuidesWithoutHoldingTheMessage`, `aHeldMessageGoesWithItsDraft`, `modelPickerOpensTheProviderSetupGuide`) | in the Agent Workspace, the guide above the composer holds the message until a fresh read lists the same provider without a guide (not a stopped daemon, not a guide that stops blocking), and lets it go when the draft is edited or another conversation opens; Hide and the model button, Type in Terminal, Check again with `still`; a coded failed turn shows the guide with the provider's words and Retry, and turns back into a notice once the user writes again; Claude's sign-out never holds a send; Model & context keeps a guided provider's tab without models, shows its banner, keeps Apply off there, and Show setup steps opens the guide dialog, which closes once the provider works; `FAIFOCODE_SETUP_CAPTURE_DIR` saves the composer, transcript, model picker and dialog captures; `everySetupStateRendersInBothThemesAndZooms` renders all ten #169 states in light and dark at zoom 1 and 1.25, and `FAIFOCODE_SETUP_MATRIX_DIR` saves them as `<state>-<theme>-<zoom>.png` to set beside the mock's `--screen=workspace --state=setup-<state> --zoom=… --screenshot=…`; `anAccountChangeClearsAReportedFailure` (provider compatibility tests) checks that Codex `account/updated` drops a reported failure; guide ids follow the mock for every state and error code, the daemon's commands and the provider's own words, empty rows left out, the limit reset text, a turn error over readiness; in Settings → Providers, the guided badge and card, Copy and Type in Terminal (never run), Check again sends `recheck` and shows `still`, a fixed provider loses its guide; `FAIFOCODE_SETTINGS_CAPTURE_DIR` saves `providers-setup-{light,dark}.png` |
| Agent self-install card | `faifocode_agent_install_tests`, `faifocode_provider_readiness_tests` | every card state from what FaifoEngine reports, above the composer and in Settings; vendor and terms on each card; Type in Terminal types the daemon's command without Return (a real terminal shows it and nothing runs); no provider is started or downloaded | capture the card with `FAIFOCODE_SETUP_CAPTURE_DIR` and `FAIFOCODE_SETTINGS_CAPTURE_DIR`, compare with the mock in light and dark |
| Provider setup Check again | `faifocode_provider_recheck_tests` | The real `ProviderRuntimeStatus` over a fake daemon, wired as the desktop wires it: an unchanged answer, the same problem, sign-in then Retry of the old message (never sent without the click), a refused call, a lost connection, a late answer and an overtaking request, a check that finds another problem, and the dialog or composer changing agent; no provider is started. `FAIFOCODE_SETUP_CAPTURE_DIR` saves the card before and after a check in light and dark |
| Change the agent of a sidebar selection | `faifocode_sidebar_agent_change_tests`, `faifocode_team_sidebar_window_tests` (`changeAgentOfASidebarSelection`) | each conversation counted once; whole team versus lone members and the team default; a pending switch taken back; a reviewer that cannot review never asked; the dialog's when-labels, a partial refusal and a lost connection with a result per line; a choice kept across a restart unless moved elsewhere; the menu entry, one request per team and the composer draft kept. Set `FAIFOCODE_SIDEBAR_AGENT_SHOTS` to a directory for PNGs of the menu, dialog and results, light and dark |
| Model list after a provider is set up | `faifocode_team_models_tests`, `faifocode_claude_pair_tests` (`nothingInstalledListsNoModels`), `faifocode_team_provider_dialog_tests`, `faifocode_team_dialogs_tests`, `faifocode_new_team_form_tests` | the real `AgentSessionManager` over a fake daemon: Claude installed after the app started is listed and offered in Change provider…, a dialog already open takes the new list, a list asked for before the install is read again, a failed read keeps the last one; a machine without Claude lists no Claude models; a newer list keeps what the user chose in each team dialog |
| App-wide toasts and update notice | `faifocode_settings_integration_tests` | status messages outside the editor show as the kit toast near the bottom, never the idle `Ready`; the sidebar reminder reads Review and install, then Restart to install; `FAIFOCODE_OVERLAYS_CAPTURE=<dir>` saves `toast.png` and `update-pill.png` to set beside `FaifoCodeMock --open=toast` and `--screen=workspace`. The app toast keeps the neutral icon on purpose: a status message may be a failure, while every mock toast is a confirmation |
| Updates on Windows | `faifocode_settings_integration_tests` (`windowsInstallsSayWhoUpdatesThem`) | the Store package's page names the Microsoft Store and its button opens `ms-windows-store://downloadsandupdates` (caught by a test URL handler); the ZIP's page says to replace it by hand and opens nothing; neither shows the automatic check and download boxes; on Windows the test binary, which belongs to no package, reads as the ZIP. Whether an installed package is recognised needs a real install: see [development](development.md#microsoft-store-package-msix) |
| Store updates (ADR 2026-12-08) | `faifocode_store_app_updater_tests`, `faifocode_daemon_store_update_hold_tests`, `faifocode_daemon_store_update_idle_tests`, `faifocode_schedule_runner_tests`, `faifocode_relay_preparation_host_tests`, `faifocode_daemon_client_upgrade_policy_tests`, `faifocode_settings_integration_tests` | with a fake Store and helper: background download, a restart that waits for running work and other windows and never installs by itself, unsaved documents, a helper that does not answer, a failed or cancelled install, one unattended attempt a day after five quiet minutes; the engine gate refusing while work runs, holding queued messages, schedules and remote commands, and releasing with its connection; the helper script refusing values that could leave their quotes and waiting without a deadline; an overdue install cancelled and still awaited; an engine leaving still held when the Store never answers, a late answer ignored and the day's pause kept by the next engine; a late relay poll and a late new worktree held and run after release; no terminal for a second window while held; no Store in a QA engine; each hold, finish and release request ending when the engine says nothing or is gone; the sidebar's install states and Later keeping Restart now. The real Store needs a published package: see [release process](release-process.md#microsoft-store-submission) |
| Waiting for you (#125) | `faifocode_awaiting_reply_tests`, `faifocode_conversation_attention_tests` | the fake Claude `ask-approval` and `needs-approval` prompts set `awaiting_reply`; a plain summary does not; it survives a daemon restart and clears on a new message and `session.mark_done`; the desktop row reads AwaitingReply after `turn/completed` and clears on the next turn; the Dock badge counts a worktree once across windows; `waitingOnJob` turns a finished row into WaitingOnTask while a projected job is queued or running (detail names the job, not unread, not waiting for the user), into TaskNeedsAttention for `needs_attention`, and back to Completed when the job ends, republishing the list only on a change; `faifocode_agent_tests` (`managedTaskWaitIsShown`) checks the conversation row and the opened job's facts, and `FAIFOCODE_JOB_WAIT_CAPTURE_DIR` saves `job-waiting.png`; `session.list` sends `open_question` in the shape of `tests/fixtures/attention-open-question-v1.json` and drops it once the question is answered, put away or stale |
| Attention (2026-12-22) | `faifocode_attention_model_tests`, `faifocode_attention_board_tests`, `faifocode_attention_page_tests`, `faifocode_pull_request_facts_tests`, `faifocode_sidebar_teams_tests`, `faifocode_team_sidebar_window_tests` | one entry a conversation, priority, machine and repository identity, reconnect, an old head, shared checkouts, failures and failed checks left out, filters, offline and empty states, keyboard, narrow width, both themes and zoom; the window opens a decision against a scripted daemon, unfolds the sidebar to its team and sends no command that changes anything; the sidebar reveals a folded, filtered or not yet listed conversation. `FAIFOCODE_ATTENTION_CAPTURE=<folder>` saves the pages. No GitHub or provider; question cards: replies sent only by Send reply and only once, a changed or vanished question, a failed send, Mark as done, Waiting N days, several pull requests of one conversation, Mark as read, focus and Escape |
| Tag catalog (#429, ADR 0117) | `faifocode_tag_catalog_tests`, `faifocode_desktop_session_discovery_tests`, `faifocode_agent_tests`, `faifocode_workspace_tests`, `faifocode_daemon_cloud_privacy_tests` | daemon: defaults until saved, restart persistence, invalid catalogs refused, renames kept and removals dropped on every conversation; sealed phone metadata carries tags and awaitingReply. Desktop: lists no tags, takes another client's `tags.changed` without an error or a warning, and the header and sidebar draw no user tag, Add tag, Manage tags… or tag filter |
| Header openers and composer suggestions | `faifocode_agent_tests` (`changesPaneListsTheWorktreeChanges`, `composerPlaceholderTracksCaret`, `headerKeepsTitleAndBranchOnly`), `faifocode_agent_shell_tests` (`headerChangesOpensTheDetailsPaneChangesTab`) | the header's Changes opens the details pane's Changes tab (the worktree's uncommitted files, each opening its diff, and Open Source Control); Changes, Terminal and Report stay in the header with the pane open, beside its Open content menu; Open tabs lists the tabs and Hide content pane keeps them; the header has no @agent number or Reviewer choice, the branch button under the composer fits a short name, stops at 200 points and opens the picker by keyboard (`faifocode_composer_schedule_tests` `composerRowFits` measures the row at every width and zoom step); `FAIFOCODE_CHANGES_PANE_CAPTURE` and `FAIFOCODE_MENTION_CAPTURE` save the Changes tab and the file mention popover, to set beside `FaifoCodeMock --screen=workspace --open=mention|agent-mention|skill|slash` |
| Cursor catalog output | `faifocode_cursor_catalog_bounds_tests` | stdout/stderr draining before exit, shared 1-MiB boundary/excess, unsuccessful exit, coalesced callers/cache, timeout after output and failed launch; self-hosted CLI fixture only |
| Codex protocol contract | `faifocode_codex_contract_tests` (Node) | declared Codex usage exists in every tested schema snapshot; daemon code names only declared methods |
| Copilot CLI contract | `faifocode_copilot_contract_tests` (Node) | the minimum and every tested version have an offline record with ACP v1, `session/load`, images and the launch MCP server's tools; FaifoEngine passes no launch flag a record lacks. Records come from `python3 tests/providers/copilot/offline-contract.py --executable <copilot>`: a real CLI, no account, no model turn |
| Antigravity CLI contract | `faifocode_antigravity_contract_tests` (Node) | the minimum and every tested version have an offline record with ACP v1, `session/load` and images; FaifoEngine runs no command a record lacks. Records come from `python3 tests/providers/antigravity/offline-contract.py --executable <agy>`: a real CLI, no account, no model turn |
| Hosted service browser sign-in | `faifocode_daemon_browser_sign_in_tests` | hosted service paths appended to a base path, loopback redirect, PKCE S256 challenge, wrong state/path refused, one-time callback |
| Daemon lifecycle/IPC | `faifocode_daemon_lifecycle_tests` | authentication, protocol minor and features, reconnect replay, isolation, fencing; failed stream ordering, bounded recovery queues, deletion guards (active turn, live background task)/shutdown and SQLite writer-lock retry; `session.tags.set` validates, deduplicates and keeps tags across restarts and row rewrites (ADR 0107); `session.set_archived` keeps the first archive time across restarts and row rewrites, and archived conversations are deleted after 30 days one per pass, oldest first, skipping a busy one (ADR 0100) |
| Daemon upgrade | `faifocode_daemon_upgrade_tests` | version advertisement, idle replacement, active-turn deferral |
| Desktop daemon attach | `faifocode_desktop_daemon_client_tests` | detached UI lifetime, discovery, normalized transcript replay, negotiated features, provider capabilities, fork through the daemon; in-flight writes failed rather than sent again after a disconnect, oversized/zero/malformed daemon frames drop the connection, one replacement request to an older daemon and keeping a daemon that refuses |
| Quoted text attachments | `faifocode_attachment_quote_tests`, `faifocode_attachment_send_tests`, `faifocode_session_preparation_host_tests` | the shared quoting: unchanged contents, a code absent from the file and its name, a name kept on one line; then a file with closing tags, a second header and an order to the agent, sent as a turn and as guidance from the Agent Workspace and from another device through the daemon, read back from FakeCodex; the 256 KiB message limit at its exact boundary |
| First-turn remote attachments (ADR 0122) | `faifocode_session_preparation_store_tests`, `faifocode_session_preparation_host_tests`, `faifocode_relay_preparation_host_tests`, `faifocode_machine_preparation_tests` | Private allocation/retry, atomic activation/cancel, restart/expiry and bounded receipts; authenticated hosted service routing and creator-key barrier before ACK; encrypted staging through the first fake-provider turn; offscreen composer retry, visible/removable pending files during preparation/refusal, text-only recovery, late cancellation after view destruction, restart-safe durable cancellation and old-hosted/old-daemon fallback. Run the existing Machine attachment/conversation and SSH/hosted service backend suites too. |
| Images to a Linux machine from the Agent Workspace (ADR 0144) | `faifocode_machine_image_send_tests`, `faifocode_machine_end_to_end_tests` (`aLinuxMachineOverSshOpensItsOwnWindow`) | a real daemon behind a loopback sshd with FakeCodex: first message, later message and guidance read from the machine's staging store, conversion to PNG, inline text files, limits, a missing file, cancel, a connection lost while uploading and while submitting, an older daemon, a text file removed while the images are sent, guidance whose turn was replaced from another device during the upload and while the guidance was on its way, guidance without images refused the same way with its draft kept and sent again to the new turn, a provider whose capabilities arrive or change after the images, or never arrive because the connection was lost or the machine stays silent; a conversation opened again during the upload whose history never loads; the composer's progress, error, Cancel and per-conversation draft; the composed window's send. The SSH cases skip without `/usr/sbin/sshd` |
| macOS bundle layout | `faifocode_macos_bundle_layout_tests` | embedded matching daemon, loadable Qt runtime plugins for the daemon and the job executor (`--check-runtime` on both), and absence of bundled Codex. Only the installed bundle (`cmake --install`) proves plugin loading: build-tree helpers find Qt's plugins on their own |
| Computer use host side | `faifocode_computer_tool_launch_tests`, `faifocode_computer_provider_integration_tests` | settings, host key permissions, token vector shared with the agent, remote-turn markers, server merge, Claude/Cursor injection by settings only (fake providers) |
| Computer use settings | `faifocode_settings_computer_page_tests` | opt-in disabled without the agent app, persisted toggle, deny list and work display, reverted toggle on save failure |
| Computer use agent | `cd apps/computer && swift test` | tiers and actions, token vector, key parsing, control lease and Esc revocation, geometry, owner-only socket, background click planning, stale references, Esc scope, keyboard target, menu shortcuts, scroll steps, work display choice and window placement |
| Standalone browser feasibility | `cd apps/browser && npm test` | Chromium observe/act fencing, node re-verification, proxy-enforced origin policy, secret redaction, structured comparison, JSON-RPC, MCP discovery, and a server that loads Playwright and the origin proxy only for its first session |

Run the relevant target while iterating. The manual compact-window picker has
a deterministic native/offscreen lane:

```sh
cmake --build --preset dev --target faifocode_agent_tests
QT_QPA_PLATFORM=offscreen build/dev/faifocode_agent_tests manualCompactWindow composerPreview selectsModelsInUnifiedPicker
FAIFOCODE_DISABLE_DAEMON_AUTOSTART=1 FAIFOCODE_COMPACT_WINDOW_CAPTURE=build/context-harness-mock/native-desktop build/dev/faifocode_agent_tests manualCompactWindow
```

The capture prefix's parent directory must exist. The test uses a fake catalog
and configuration receipts; it does not launch a model turn. It checks draft
Cancel/Apply/Auto, invalid input, revision-conflict Retry, foreground/background
locks, offline/old-runtime compatibility and keyboard focus/arrow/Escape. Its
15-state matrix covers 1000×900 and 420×480 windows in both themes and measures
popup/footer bounds. Platform renderer and DPR are recorded with captures.
These are framework key-event tests, not certification of OS foreground activation.

Example for the Atlas module:

```sh
cmake --build build/dev --target faifocode_atlas_tests
build/dev/faifocode_atlas_tests
```

Managed Atlas consent regressions run in `faifocode_managed_atlas_viewers_tests`;
the fake-CLI cases use a Unix shell and skip on other platforms. The normal
ctest lane renders offscreen and intercepts browser URLs. For native permission
dialog acceptance on macOS, use the secondary work display:

```sh
QT_QPA_PLATFORM=cocoa FAIFOCODE_DISABLE_DAEMON_AUTOSTART=1 \
FAIFOCODE_ATLAS_PERMISSION_CAPTURE_DIR=build/dev/atlas-permission-captures \
  build/dev/faifocode_managed_atlas_viewers_tests liveThemeZoomAndLayout
```

The native lane skips without a secondary display. It checks live light/dark/
system theme, 90/100/110/125 percent zoom and narrow/wide dialog bounds, saving
light/dark captures when requested. These checks do not start a real browser,
project renderer, provider, or installed application bundle.

For changes to CMake, shared UI, application composition, `core/`, or any cross-module
interface, build and run the tests of each consumer.

Claude usage/budget regressions additionally run `faifocode_claude_account_usage_tests`
(Admin storage separation, pagination, cents-to-USD conversion, validation, cache,
rotation and sanitized authorization failure), sidecar `session-usage.test.mjs` and
`usage.test.mjs`, the daemon Claude adapter suite, and native workspace/settings suites.
These use fake SDK/network/storage only. The native panel test checks distinct query
budget/session total/account total and captures `faifocode-claude-usage.png` in the temporary directory.
Live organization reporting requires the user's separately configured Admin key; tests
never use a real key, Keychain item or inference quota.

Review guard changes (ADR 0067 profiles) run `faifocode_claude_sidecar_tests`, which
includes `review-guard.test.mjs` and `review-profile.test.mjs`, and the daemon's
`faifocode_turn_review_tests`, `faifocode_team_review_tests` and
`faifocode_agent_messaging_tests`. The sidecar tests use a fake SDK that runs every
command and edit the guard allows, so a wrong allow changes the test checkout.

Claude team tool exposure uses the sidecar `team-tool-policy.test.mjs` and
`faifocode_team_agent_tools_tests`. The latter checks per-tool eager-loading metadata
and compares the advertised operations and schemas with their ordinary listing.

The same suite exercises `team_status` through the authenticated MCP dispatch:
board counts, member wait state, pagination and off-team refusal. Run
`faifocode_work_report_tests` for `work_report_read` pagination, stable-key lookup,
conversation isolation and reading without a write or publication.

Bounded review policy changes additionally cover `faifocode_team_review_policy_tests`,
`faifocode_team_finding_resolution_tests`, `faifocode_team_finding_routing_tests`,
`faifocode_team_severities_tests` (the one question for a verdict's severities),
`faifocode_team_verdict_tests`,
`faifocode_team_review_place_tests` and `faifocode_team_language_tests` (ADR 0132).
Fake-host receipt tests establish consumer gates; the finding routing suite checks
actual three-revision Git proofs, authenticated host receipt closure and attacks
using ignored gitlinks/replacement trees. The other required checks still apply.
Routing lifetime coverage in `faifocode_team_routing_tools_tests` uses an active
team, the real producer/store and authenticated decisions: unrelated notes remain
valid, task/settings races fail closed, concurrent replies are independent, and
an injected monotonic clock tests expiry before deterministic team-local eviction
and duplicate-ID nonrenewal (ADR 0133).

Team reply/worktree diagnostics use `faifocode_team_reply_tests`. Its existing
owner-worktree and resume-Git assertions retain their conditions and timeouts;
on failure they read up to eight `team.task.get` pages (`history_limit=6`) and
report bounded synthetic task-history/worktree-error metadata,
owner state/context/turn counters and pending approval kinds. Approval arguments,
prompts and auth fields are excluded; a failed approval-page read is distinguished
from an empty page. History totals come from the page API, with separate read
status/error metadata; a summary or failed read must not appear to be empty
history. `diagnosticsExcludeInputsAndBoundHistory` checks the projection and
read status; `collectorReadsRealWorktreeFailureHistory` creates a real fixture
worktree-switch refusal and verifies its paged history/error through the actual
collector. For order-sensitive failures, preserve the failed
log and run a bounded sequence of relevant predecessors (`team_flow`, `team_goal`,
`team_title`, then `team_reply`) sequentially, recording source/binary identity and
resource/concurrency metadata. A passing isolated run does not classify an earlier
failure. Pair a reproduced failure with the integration baseline under the same
conditions; do not relax assertions/timeouts or loop the full suite blindly.

A team reviewer's verify turn writes only in its scratch directory (ADR 0067). Build there:
`cmake -B <scratch>/build`, `xcodebuild -derivedDataPath <scratch>/DerivedData
-clonedSourcePackagesDirPath <scratch>/SourcePackages`, and run a script that writes into
its own tree (for example a font or asset generator) in a copy of the checkout in the
scratch directory. The turn points the usual cache variables into the scratch directory.
The scratch lasts for the review round only: the daemon removes it when the round ends, so
nothing in it carries over to the next round.

Atlas tunnel completion (`faifocode_atlas_live_tunnel_tests`, ADR 0084) exercises
per-frame, half-window and delayed full-window credits against a synthetic
loopback origin. It requires complete binary response bytes and exactly one EOF
without a final credit grant. Run the runtime, cloud-privacy and remote-control
client targets alongside it; no real CLI/provider or hosted service is required.

`faifocode_atlas_access_tests` checks that a live Atlas runtime stops when its device is revoked
or its conversation generation is deleted, with and without negotiated peer transport, and
that other devices, conversations and generations keep theirs. It also checks that a device or
machine revocation moves the access fence an in-flight `atlas.start` checks before it creates a
runtime.

Daemon Atlas readiness (`faifocode_atlas_live_runtime_tests`, ADR 0083) includes a
Unix synthetic Python CLI: wrong/longer port, embedded/partial/truncated banners,
LF/CRLF/slash/split compatibility, stop-time output and a one-shot start callback
when the process exits immediately after readiness. Invalid-output repair starts
a fresh owned runtime. These cases do not opt into a real CLI, renderer or
provider. Header changes build and run the consumer tests; keep the existing real
KetAtlas lane opt-in and report its skip separately.

## Usage card and the team's context limits

`knowsTheLimitTheEngineApplies` in `faifocode_team_context_settings_tests` lists the limit each role
is held to for default, typed, Native and missing fields under every `context_reset` rule, and a
reviewer's while its context belongs to an unfinished task. The daemon's side of that is
`theReadModelNamesAReviewersUnfinishedTask` in `faifocode_team_context_reset_tests` and the `never`
rows of `aReviewerOnlyCompactsItsCurrentUnfinishedTask` in `faifocode_idle_compaction_tests`.
`usageNamesTheTeamMembersLimit` and `usageFollowsTheTeamsLimit` in `faifocode_agent_tests` cover
the card's text by role, limit and provider, a change while the card is open, another conversation,
and uncut text in light, dark and at 150% zoom. `usageScalesToTheTeamsLimit` covers the figure, bar, ring, model window
line and auto-compaction mark measured against the team's limit, below and above it. `theUsageCardFollowsTheTeamsContextLimits` in
`faifocode_team_sidebar_window_tests` saves Context… in the real window and reads the card, also with
an engine without the fields. Set `FAIFOCODE_USAGE_LIMIT_CAPTURE` to a local directory for PNGs.

## New team dialog layout

`faifocode_new_team_form_tests` uses a fake daemon and renders the real Qt form. It covers four
columns at 1280 × 900 and 1024 × 420, two at 700 × 640 and one at 360 × 640, in English and
Vietnamese; every control inside the form and every line of text shown while an open dialog is
resized and zoomed through 100%, 125% and 150%; Tab in reading order; and the context limits sent
with the defaults, with chosen values, refused in place, and left out for an engine without
`teams.context_limits/1`. `faifocode_team_form_fields_tests` covers the grid, the fields with their
info buttons (tooltip by keyboard) and the Members table; `faifocode_new_team_form_tests` also reads
a cut model name by Tab and Shift+Tab. `faifocode_team_context_settings_tests` covers Team actions ›
Context…: what `team.update` sends, Restore defaults, a refused number, a failed save that keeps the
draft, an older engine, and what it says of the developers' limits under each `context_reset` rule.
`faifocode_team_context_engine_tests` joins both dialogs to a real `faifoengine` process through the
app's own client, with its data in a temporary folder and scripted fake providers: what New team,
Context… and Restore defaults send is read back from the engine, also after it restarts. Set
`FAIFOCODE_TEAM_CONTEXT_ENGINE` to an older `faifoengine` to run it against an engine without the
limits, which must show Not available and still create and change the team. For PNGs of both dialogs
in light, dark, narrow and zoomed, set `FAIFOCODE_TEAM_CONTEXT_CAPTURE` to a local directory and run
`captureForReview` in `faifocode_new_team_form_tests` and `faifocode_team_context_settings_tests`.
The mock's are in
`mockups/qt/evidence/team-context`. `faifocode_team_dialogs_tests` covers the other values New team
sends, its defaults and Add member. `faifocode_team_goal_form_tests` covers
mentions, multiline entry and submit shortcuts; `faifocode_team_page_language_tests`
covers language behavior. No provider or real team is started. The notice at the top (what a
team is for) is checked for its place, its text for a screen reader, every line shown at each
zoom, and that Create needs no acknowledgement. `faifocode_team_review_settings_tests` covers
the review rows New team shares with Review…: `developer_fixes_minor` sent on, off and on
again, then read back by Review…; `faifocode_team_protocol_tests` covers `team.create` with it
true, false, absent and of another type. For PNGs of both dialogs in light and dark at 100%
and 150%, set `FAIFOCODE_TEAM_REVIEW_CAPTURE` to a local directory and run
`faifocode_team_review_settings_tests captureForReview`. Add member's Number of
developers (T-4) is covered there too: the count offered, the prefilled names and lanes,
rows kept when the count changes, refused duplicates and the `developers` payload;
`faifocode_team_protocol_tests` covers the daemon side (one change, refusals before any
conversation starts, a conversation that cannot start leaving none).

`faifocode_team_provider_dialog_tests` (T-3) renders Change provider… against a fake
daemon: the provider select and its company-first labels, every member checked by
default, a member left out, a reviewer that stays without Full access or moves with the
team's Full access acknowledged, each member's
result from `team.provider.set` with its state badge and a refusal, in light and dark at
100%, 125% and 150% in a 1024 × 640 window, with the theme switched while the dialog is
open. Once the results replace the taller form, the banner and every result row keep
their own height, the card shrinks to them, the body ends above the footer and scrolls
only when the results do not fit. Set `FAIFOCODE_TEAM_PROVIDER_SHOTS` to a directory to
save each case's window as a PNG. An unready provider's tooltip names it. No provider or real team is started.

The [layout verification record](evidence/new-team-dialog-layout.md) retains the
full Pro matrix results, initial failures, one isolated retry and platform skips.

## Team page live updates

For a PR Planning destination switch, run `faifocode_team_leader_checkout_tests`,
`faifocode_team_planning_pull_request_tests`, `faifocode_team_protocol_tests`,
`faifocode_team_page_tests`, `faifocode_team_planning_view_tests` and
`faifocode_team_repository_settings_tests`. Use temporary Git repositories and
fake providers. Check that a dirty source draft survives, that the new round
ignores observations from the old branch, and that only an explicit confirmation
can carry previewed files. Verify cancellation and the repository shortcut from
the End Planning confirmation in the rendered Qt page.

`faifocode_team_page_refresh_tests` drives the team page and the task dialog with
`team.changed` from a fake daemon. It counts how often each page section and the
dialog's details are built and how many `team.get` and `team.task.get` requests
go out: a change of another team, another task or a member's activity builds
nothing in the dialog, a burst of changes builds each section once, and a section
is built again only for its own data. It also checks the scroll position, focus,
current task and an open task dialog across changes, the theme and every zoom step,
that building makes no top-level window, that a task going through every state
moves neither a column of the task table nor a choice of its filter, and that the
directory form of a team already read changes nothing. Run it with
`faifocode_team_page_tests` after changing `apps/desktop/src/teams`.

For desktop Spec-driven Planning, run `faifocode_new_team_form_tests`,
`faifocode_team_page_tests`, and `faifocode_team_protocol_tests`. The fake
daemon exercises legacy and V2 negotiation, Cancel, exact historical reads
and out-of-order replies. For Planning progress PNGs, set
`FAIFOCODE_PLANNING_GRABS` to an existing directory and run
`faifocode_team_page_tests specDrivenProgressUsesOwnerReadAndReflows`.
It captures V1 and V2 at 380 and 1050 logical pixels for Light, Dark and
System at every supported zoom step.

## Minimum verification

For the Pro daemon SDD reader, run `faifocode_team_sdd_artifacts_tests` and
the directly affected Team Planning PR, task steps and lane fixtures. Changes
to build wiring build and run the tests of the affected targets.
The same focused fixture is available with `daemon-dev` for the headless build.
For the Spec Kit V2 reader, also run `faifocode_team_spec_kit_tests`. It reads
the pilot artifacts as data and checks stable IDs, dependency ordering, coverage,
fenced examples, invalid references, unsafe snapshot entries and Team limits.
For SDD PR Planning, also run `faifocode_team_protocol_tests`,
`faifocode_team_planning_pull_request_tests` and
`faifocode_team_acceptance_record_tests`. The local Git fixture compares checked
and merge objects, an absent baseline, a later commit and a missing object. The
fake host and real journal cover a stale answer, moved head, failed atomic
write, restart and change reservation. The protocol checks actor permissions,
checkout binding, exact revisions and Standard compatibility. Build and run
the consumer tests for this shared wire contract. The Spec Kit suite also
exercises the V2 Git manifest, including optional project rules and unrelated
changes. The protocol checks historical V2 reads across restart, and the
Planning PR fixture covers V2 receipt mismatches and atomic retry.

For V2 amendments, run the Spec Kit, Team Planning Pull Request, Protocol, Task,
Planning View and Dialogs suites. The Planning PR fixture uses 21 original
groups, seven cross-repository tasks and fourteen independent follow-ups. It
checks approval fencing, owner-only handoff, protection against a wrong-repo
binding, retry after a partial write, unchanged task IDs and absence of
fabricated evidence for a legacy Done task. The Planning View fixture shows
amendment scope, dependencies and mappings at narrow width and 125% zoom.

For SDD handoff, the Planning PR fixture also exercises owner-only dispatch,
stable lanes and dependencies, rollback on task or assignment journal
failure, restart, replay and a manually changed task. The protocol fixture also
checks source drift on the local integration fallback, a renamed lane on
leader replay, and the verified checkout base after integration moves. Separate
rows exercise the SC-002 fixture and step IDs, coverage and criteria at the
briefing size limit. Run the Team flow,
agent tools, context reset, provider switch, and review fixtures with the
Planning PR and protocol suites. The handoff request is a shared daemon
contract: build and run its consumer tests.

The Team reply fixture exercises the durable outbox and broker with a fake
provider when dependencies change after an assignment is posted. It checks
that the same lane receives the prerequisite and a decision answer in the
prerequisite's checkout, that a busy owner keeps that checkout, and that the
follow-up runs once across daemon restarts.

For desktop Spec-driven Planning, include the New Team form, Team page and
Team protocol fixtures. Verify the workflow gate with both
capabilities, the saved selection and Cancel, owner validation on current
and historical rounds, stale revisions, and archive evidence. Use
`FAIFOCODE_PLANNING_GRABS` with the Team page fixture to capture the native
Qt Planning progress panel at both widths in Light, Dark and Follow System
across every interface zoom step.

For SDD archive, run the SDD artifacts, Planning PR and Team protocol tests
after the Pro build. The Git fixture compares exact
artifact and baseline blobs, verifies the archive tree at a commit and retries
from a partial write. The Planning PR fixture covers two linked implementation
tasks, an open PR, wrong head, a separate archive task, historical round lookup
and an exact merge receipt replayed through the journal. Run the existing
Team review, acceptance, merge and Done fixtures and keep provider fixtures
local.

The Team protocol fixture runs the owner archive preparation in a linked Git
worktree, rejects the leader's checkout and a moved spec baseline, and
checks offer withdrawal after integration moves. It uses a local fetch and
scripted host answer to verify the exact archive merge through the normal
monitor, then reopens the journal and reads the archived round. The artifacts
fixture also checks replacement and removal by ID with unknown-text refusal.

Team token changes run the ACP browser/provider fixtures, agent messaging, Team agent tools,
Team flow, idle compaction, managed fork and work report fixtures. These use fake providers.
Run `python3 -I tests/daemon/test_journal_usage.py` for reporting by UTC week, cumulative
Codex and Claude usage deltas, replay overlap and replay-only rows, missing snapshots
and generation boundaries, wake attribution, compact occupancy pairs, runtime stops,
intermediate counter resets, and read-only journal access.

For Agent Team post-turn compaction (ADR 0139), run the idle compaction,
turn acceptance, context harness, Team context reset, push signal and Claude
sidecar suites in addition to the Team token matrix. The Codex and Claude
fixtures exercise 149,999, 150,000 and 150,001 context tokens, and each role
below, above and without its team's own limit, also one changed during a turn.
They also exercise missing or stale occupancy, unsuccessful outcomes, native
compaction, the idle timer, review task changes, queued agent messages, a live
background task, a daemon host restart and compaction failure. The Git-backed
Codex leader fixture verifies that checkout preparation resumes the candidate
exactly once on the same thread and context. The fake providers report 20,000
context tokens after their explicit compaction. From
the 150,001 fixture, that is 130,001 fewer context tokens. At a hypothetical
fixture price of $1 per million input tokens, the difference would be $0.130001
for one full-price reread, before compaction cost or caching. The fixtures do
not measure real usage, billing, or compaction effectiveness.

For Desktop retry after a stopped provider's setup, run
`faifocode_desktop_daemon_client_tests`, `faifocode_desktop_transcript_window_tests`,
`faifocode_agent_tests` and `faifocode_awaiting_reply_tests`. The Qt composer fixture uses authenticated
local IPC and shared fake ACP. It checks a refused message is absent from the
transcript and journal, Retry preserves command identity and uses the current
read-only policy, and permission changes are refused during admitted provider
setup. It checks original image bytes after a post-admission path replacement
and refusal before journaling for an overwrite, deletion, replacement, or
symlink before Retry. The newer draft and the draft in another conversation
remain independent. A Qt bridge fixture uses real authenticated IPC and a
socket barrier in fake Codex during shared and isolated `thread/resume`. It
checks an unchanged checkout dispatches once with the original image, a
deleted or replaced checkout fails without dispatch even when the main
worktree has the same image path, and Stop fences a late setup reply.
For shared Desktop and IPC headers, build and run the consumer tests.

Staged inventory/review-gate changes run
`python3 -m unittest discover -s tests/hygiene -p 'test_*.py'` and
`python3 tests/packaging/test_linux_desktop_packages.py`. These use disposable
staging/artifacts and no SDK, network, provider quota or signing keys. They verify
evidence integrity/completeness; actual per-platform package, source/notice,
signing and final release acceptance remain separate in
[artifact inventory](artifact-inventory.md).
The npm archive comparator uses synthetic lock-pinned tarballs in those tests;
real archive collection is a separate read-only provenance exercise. Notice
supplement tests reject changed package manifests, changed pins, escaping paths
and attempts to overwrite a different upstream notice.

Shared About changes run `faifocode_brand_lockup_tests` and the
other affected Lite tests offscreen. The focused target checks edition/platform notice layouts, public source
identity, keyboard URL actions, missing files and live light/dark/zoom layout at the
Lite minimum window size. `FAIFOCODE_ABOUT_CAPTURE_DIR` saves representative Qt renders
for visual review; URL actions are intercepted without opening a browser.

Paired member-role contract: run `faifocode_team_remote_tests`,
`faifocode_team_remote_cloud_tests`, `faifocode_team_protocol_tests`,
`faifocode_team_store_tests`, `faifocode_team_reviewers_tests` and
`faifocode_team_review_policy_tests`. Cover Developer/Reviewer/omitted role,
strict type/enum rejection without new sessions, actor/policy injection, cached replay,
member limits and stale member revision. The cloud fixture applies capability/owner/
key/session/pairing refusals to settings and both assignment roles. No live provider
is needed. See [paired-team-member-roles.md](paired-team-member-roles.md).

Team leader checkout changes run `faifocode_team_leader_checkout_tests`,
`faifocode_team_protocol_tests`, `faifocode_team_repository_tests`,
`faifocode_team_reply_tests`, and the Agent Workspace View suite. The reply
fixture checks that slow Git does not block team outbox delivery. The checkout
fixture uses local Git repositories and fake providers. It checks the leader's
own `team/<id>/leader` branch and worktree, that a dirty or busy user checkout of the
integration branch holds neither the leader nor an assignment up, branch and
repository changes, a local IPC leader turn waiting for slow checkout preparation
while other commands get replies, a ready leader's turn answered while a fake `git`
holds the fetch, or while another team's Git runs in the same or another repository,
a running turn or managed job whose checkout stays put until a later one, also when it starts
while that Git is under way, a turn or job that waits for a checkout Git is already moving and
can still be stopped, a refused turn that leaves the time of the one still waiting, a worktree removal that waits for the fetch, a
turn right after a merge that is told its checkout may miss it, a turn answered while idle leaders hold every thread of theirs, a failed fetch told once across restarts and
again when it then refuses a turn, idle leaders of one repository
that all reach a new integration commit while one holds the repository for long, without a
notice, a turn that arrives meanwhile, fetches that fail behind an idle leader without a
notice, a failed fetch that leaves the checkout and is told to that turn or to the next one
and noted once until a fetch works again, checkout refusal privacy, preservation of
local work, retry of queued messages, and cleanup of daemon-created checkouts.
Its bare-origin fixtures verify creation and polling fast-forwards, an untracked file
that follows the leader's branch, and a leader turn that still runs on its checkout when
a colliding file, unpublished commits, divergence or an actual merge conflict stop the update,
an assignment whose fetch failed and that says nothing on the leader's checkout,
plus the review file list when the local integration branch lags origin.
Run `faifocode_team_task_git_tests` for the assignment and review Git paths, and for any change
to where the daemon runs `git worktree add` or which Git commands take the repository lock.
Changes to how a failed conversation move is recorded run `faifocode_team_task_tests`:
an outbox move retried with the same failure is noted once without a commit, a different
failure is noted again, and repeated move notes stored by earlier versions are dropped on load
except before an entry whose whole text the journal keeps by index. A Planning assignment
whose worktree is gone is withdrawn across a restart: it is noted once, the task loses its
owner, the leader is told, the member's later message goes out, nothing retries after another
restart, and the task is assigned again into the restored worktree.
The Agent Workspace View suite checks the locked control with both the configured
branch and a different actual checkout. For shared daemon and Desktop changes,
build and run the consumer tests.

Team plan document changes run `faifocode_team_protocol_tests` for owner and
leader access, stale edits, persistence, and task creation without approval.
Run `faifocode_team_task_tests` for migration of held assignments and normal
task dependencies and transitions after restart. The Team Page suite exercises
opening and editing the Markdown from the production board with a fake daemon.
For the shared daemon and Desktop contract, build and run the consumer tests.

Team Planning round changes additionally run `faifocode_team_task_tests` for owner
authentication, typed fences, replay after journal restart, and the legacy flag bypass
refusal. A managed round with unrecognized persisted metadata must not load as legacy.
The Planning fixture matrix also includes Team store, flow, review, protocol, repository,
reply, task Git, checkout, context reset, wait and agent-tools. The leader checkout fixture
uses local Git and a fake `gh` to verify registered worktrees, symlink refusal, single-file
authoring, recovery that rejects second parents and hidden intermediate changes, exact
content reads, fresh PR preflight, SHA-fenced merge, follow-up host confirmation, and
idempotent verification of an already merged PR. The fake host simulates changed base before
and during the request and a head change rejected at the request. Coordinator tests cover
the persisted owner prompt, retry and restart/replay, and refusal to release work after an
observed wrong-target merge. They also cover owner-only approval and finalization, the target hold across a revised
draft, and assignment retry after an unsuccessful or unconfirmed checkout switch.
Protocol fixtures confirm that reviewer deletion is independent of owner finalization
and that two releases for one developer start different turns in their respective worktrees. The handover fixture holds delivery
on the wrong branch or detached HEAD, restores the expected checkout, and restarts around
the turn claim to check both retry and duplicate prevention. A narrow-fetch clone leaves a verified merged checkout
without discarding dirty or unpublished work. Task coordinator fixtures also cover a
retired legacy gate and restart before the broker
records a released or directly assigned task. Git fixtures also cover late origin
registration without changing a draft's branch, base or content. No provider quota or hosted API is used. For the shared daemon and
Team contract, build and run the consumer tests.

Transcript file-opening regressions click rendered Markdown reference links and
links containing parentheses, and open a changed-file card's source in the
editor after a checkout switch and replay. The daemon worktree-context suite
uses fake Claude and Cursor providers to verify that canonical assistant items
keep the revision of the accepted turn context across journal replay. Cursor's
existing worktree-switch restrictions still apply. The same suite exercises
checkout replacement at the same path, identity capture after a legacy journal
upgrade without authenticating old or late events, and reference links in both
inline and chunked long messages (including refusal when a fragment is missing).
Recovery coverage keeps fallback links attached to the primary worktree after
the original path returns and checks a new turn in a same-path replacement
without revalidating links from the old checkout. The
desktop fixture checks that literal hash and percent characters in read-card
file paths reach the editor unchanged.

The Agent Workspace View suite exercises the current revision controls in the
leader conversation, including a revised draft, unresolved impacts and a different
member. The task coordinator fixture also checks legacy round recovery and the
verified merge message to the leader.

The native desktop Planning fixtures in the Team Dialogs and Team Page suites
use fake daemon replies. They cover capability negotiation, reopening, current
revision gates, live read-only Markdown, and the changed-target owner prompt.
Set `FAIFOCODE_PLANNING_GRABS` to a local directory while running
`faifocode_team_page_tests` offscreen to save the production Qt panel in three
widths across Light, Dark and System modes and each zoom step. The target-change
capture uses a fake-daemon host receipt. The daemon fixtures independently
verify host requests, accepted-head fencing and post-merge host facts.

Team wait changes run `faifocode_team_wait_tests`, `faifocode_team_agent_tools_tests`,
and `faifocode_team_protocol_tests`.
The coordinator fixture uses a local journal and fake host to check validation,
timed reminders, leader notification and deduplication, paused delivery, and
automatic-turn accounting. For shared daemon headers, build and run the consumer tests.

Messages to a turn that is being stopped are checked in `faifocode_team_agent_tools_tests`
with the fake Claude provider: the leader's interrupt message and urgent or normal messages
sent before the provider ends the turn go to the next turn, in order and once, and none is
steered into the stopping turn. The cases read the next turn's own prompt, because the
provider log also holds a steer the provider refused.
A provider that refuses the stop (fake Claude and fake Codex) keeps its turn: what waited and
the next urgent message steer that turn, and a later stop still ends it.
`faifocode_session_host_reply_lifetime_tests` covers several stops of one turn, answered in
either order or after their turn. A stop kept while the turn starts holds urgent messages until
the provider has refused that one too, keeps who asked for it, and ends with its turn. The
same holds for a compaction: only the user's stop of it ends the member's `team_wait`.

Changing what a package installs, a pinned component or a script under `packaging/` runs
`python3 tests/packaging/test_component_sbom.py`. It needs no build: synthetic packages must
fail without an SBOM, with an unknown library or without a license text, and a small CMake
project shows that an install only warns while `cpack` stops.

Renaming a CMake target or a CTest name runs `python3 tests/packaging/test_build_recipes.py`.
It reads sources only and fails when a recipe under `packaging/`, a workflow, a script or a
documented command names a target or test that no CMake file defines. The
`public-tree-hygiene` workflow runs it on pull requests into `integration`, where the
package recipes themselves do not run.

Changes to the Claude sidecar staging, to `packaging/CheckNoClaude.cmake` or to a step that
calls it run `faifocode_package_without_claude_tests`
(`python3 tests/packaging/test_check_no_claude.py`), and the signing, update and Linux package
tests below for the step they change.

Linux Pro packaging changes run `tests/packaging/test_linux_desktop_packages.py`,
the offscreen bundled-browser/Claude-adapter tests and production build-info
checks through `packaging/linux/build-desktop.sh`. Verify both actual package
formats in `Dockerfile.desktop-smoke` with `--network=none`, no SDK and fresh
home/config/data directories. Run each native architecture separately; an amd64
result is not ARM proof. See `linux-desktop-packaging.md` for the build commands
and outstanding publication gates.

Update-preparation changes run `python3 tests/packaging/test_update_archive_cli.py`
for invalid notes/version, output collisions, cleanup after a failed signing step,
the existing feed as generator input and its mode, no rollback after the feed is
replaced, and repair/retry using synthetic
Apple/archive/appcast tools. No signing key or network is used.

macOS Sparkle build configuration changes run
`python3 -I tests/packaging/test_macos_update_build_policy.py` (also registered as
`faifocode_macos_update_build_policy_tests`). The test uses the actual CMake
presets, a synthetic Sparkle framework layout and fixture Mach-O files for both
architectures. Changes to the compiled update feed also run the standalone
`faifocode_updater_feed_policy_tests` with the pinned Sparkle SDK as described in
[Desktop update QA isolation](#desktop-update-qa-isolation).

Microsoft Store package changes (`packaging/windows/Msix*.cmake`, the manifest) run
`faifocode_msix_version_tests`, also as `cmake -P tests/packaging/MsixVersionTest.cmake` on any
platform: the package version of each release and the manifest versions the Store refuses. The
`msix` target itself needs Windows.

Update publication and rollback changes run
`python3 -I tests/packaging/test_update_r2_cli.py`. The fixture uses a local
S3 CLI stub for conditional writes, archive collisions, scope and QA rejection,
upload ordering and metadata, failure recovery, and appcast snapshot restore.
No Cloudflare account, credentials, or network is used.

Local IPC receive-buffer changes run the lifecycle loopback flood and resume
regression before/after hello, plus the directly affected protocol, headless,
credential, upgrade and desktop IPC targets. The fixture uses valid exact-limit
frames and measures actual unread bytes, rather than only checking a configured
property; no provider account is required (ADR 0077).

Changes to the desktop bundle name run
`python3 tests/packaging/test_macos_install_destination.py` on macOS. The
fixture uses a disposable prefix and checks that the install guard accepts a
fresh destination and the IDE, and rejects the old Lite editor, a foreign
bundle, and a symlink. See the [native upgrade checks](release-process.md#desktop-rename-and-upgrades)
for signed release acceptance.

Changes to macOS signing also run `python3 tests/packaging/test_signing_cli.py`.
These fixtures stub signing/Apple tools and never use a private key or notarization
account. A replacement artifact additionally needs real Developer ID authority,
Team ID, certificate-based designated requirement and strict nested-signature
verification. Run the signed daemon `--build-info` and bundled Node `--version`.

Local image-activity regressions cover retaining viewed/generated PNG bytes after
source deletion, relative paths and unavailable/oversized files in the daemon
protocol suite. The daemon lifecycle suite reads a viewed image through the
session media API after cleanup and rejects another session's read. The Agent
Workspace suite renders both retained activity types to `Image.Ready` in native
QML after deleting their source path. Mobile's `SentImageTests` verifies the same
reference envelope is consumed without treating the Mac path as a phone file.

The Linux headless lane uses `-DFAIFOCODE_EDITION=pro -DFAIFOCODE_BUILD_DESKTOP=OFF`; it runs all daemon
tests and requires no provider account or display. The new focused targets are
`faifocode_owner_workspace_files_tests` (ADR 0144 phase 3 `fs.*`: list, stat, read,
write against an expected SHA-256 and without replacing, rename and folders in a registered
checkout; `..`, relative, sibling and symlinked paths and files over 512 KiB refused;
larger files in parts, with a changed file, a wrong digest and an abandoned upload leaving
the old file; a pipe in place of a file refused at once while the daemon keeps answering;
the hosted route refused and `fs/1` and `fs.parts/1` advertised), `faifocode_owner_atlas_bundles_tests`
(`fs.*_bundle*`: what is found and left out, links in every part of the path, a pipe, a file
replaced after the listing, every limit before hashing, the hosted route refused, and a
checkout left as it was), `faifocode_owner_workspace_search_tests`
(`search.*`: ignore rules, globs and match options, a repeated page or start, every
limit, cancelling, a forgotten search, 60,000 files, links and unregistered folders
refused, a worktree, folder or file replaced by a link before or during a search, the hosted
route refused), `faifocode_terminal_history_tests` (every
platform: kept output, cuts between characters and escape sequences, the modes a replay
restores), `faifocode_machine_terminal_tests` (Linux only, with real shells and sockets:
`pty.*` open, input offsets, resize, reattach, take-over, flow control, limits, clean-up of
processes, the shell's environment, its prompt marks when asked, nothing logged, the hosted route refused, the update
refusal, and endless output beside diffs and a search on a slow link), `faifocode_headless_daemon_tests` (zero-session catalog, local auth, bounded
credential admission/preservation/repair at daemon startup and client hello,
isolated real daemon/CLI, SIGTERM), `faifocode_device_authorization_tests` (PKCE, polling,
cancellation and expiry) and `faifocode_remote_control_client_tests` (host/client
E2EE, key-bound pairing, refresh recovery, immutable command retries and signed
results), `faifocode_remote_control_projection_tests` (sealed metadata projection
with tampered and unpinned rows, transcript paging across a large event, a tampered
restore response, a changed host key version and an unpinned host key, against the
synthetic loopback hosted service) and `faifocode_remote_ssh_tunnel_tests` (loopback `sshd` with throwaway
keys: host-key accept, reject and mismatch, auth failure, missing daemon socket
and reconnect), `faifocode_remote_ssh_backend_tests` (SSH machine backend states,
identity fail-closed and re-trust, machine store) and
`faifocode_remote_ssh_daemon_integration_tests` (a real `faifoengine` with
FakeCodex behind the loopback `sshd`; see [`ssh-transport.md`](ssh-transport.md)) and
`faifocode_ssh_fixture_tests` (a test that is killed, exits or fails under a real `ctest`
is reported within seconds, with the `sshd` and daemon log in its output and none of its
processes left, on Linux including one that detached from its ssh session, while another
process that names the fixture's directory keeps running; a test that starts its own process
beside `SshFixture` passes it to `own()`; not on Windows). The normal full Desktop suite still covers the shared build/interface
changes. Also run the standalone Release cloud-privacy characterization, then
stage/install and check the runtime outside the Qt SDK; see
[`linux-headless-daemon.md`](linux-headless-daemon.md).

`faifocode_relay_machines_window_tests` lists two hosted-service machines at once from
stand-in links, and keeps one heading, with its order and fold, for a machine on both
routes. `faifocode_remote_workspace_tests` checks that the
signed-out Linux section shares the introduction's 24 px column at wide/narrow widths.

`faifocode_one_window_benchmark` measures the one window (specs/003, plan, quality gate 4). It
is built only on request and ctest never runs it. Build it in Release with
`-DFAIFOCODE_BUILD_TESTS=ON`, and run it on a real, unlocked display with
`FAIFOCODE_BENCH_MACHINES=0` (this computer alone) and `=3` (four machines). It prints the
memory for each machine never shown and shown, the time from a switch to its first frame, and
the frames every machine behind renders in 60 seconds.
The first switches also draw each view built behind for the first time, which costs more
than a later return.

`faifocode_machine_search_matcher_tests` checks how a machine's workbench turns search pages into
results: their order, a tab past the match limit reported as incomplete, and an expression that
is slow on an open tab leaving the window's thread and Cancel free. A lost connection, between pages
or after the last one, ends the search at once with what was listed, as incomplete results.

`faifocode_machine_end_to_end_tests` (macOS Desktop, offscreen) is the #419
acceptance: the real `MainWindow`, given the app's one `LinuxMachines` set
through `useLinuxMachines()` as `main()` does, with SSH and hosted service backends over
the fixtures, selects a Linux machine through the window's own
Connections wiring, starts a conversation in a remote
worktree, answers an approval, sees the transcript update, survives a stopped
daemon or hosted service with Reconnecting/Offline shown and automatic recovery, and
returns to This Mac. The SSH case needs `sshd` (it skips without one) and uses a
real `faifoengine` with FakeCodex; the hosted service case uses
`tests/daemon/SyntheticRelay.h` and in-memory credentials. Set
`FAIFOCODE_E2E_SCREENSHOTS=<folder>` to save the Connections page and the window
for each route (the PR evidence under
`mockups/qt/evidence/linux-e2e/`). Its ADR 0144 case gives the same SSH fixture
to `MachineWindows`: opening the machine from this computer's workbench brings the
machine's workbench forward in the same window, whose sidebar lists the machine's conversation, whose turn
reaches the machine's FakeCodex, whose Files list the conversation's worktree through
the daemon and open a file that saves back to the machine. Source Control and Git
View show the SSH checkout, diff the saved file, stage it and commit the index. Files
edited, renamed, removed and committed by a shell, and a branch switch, appear
without Refresh, unsaved text is kept, and a restarted daemon is read once and
watched again.
Discard refuses a file edited after it was shown, then restores it. Search
finds saved files and a tab's unsaved text with each option and opens a match at its
line, Replace All saves on the machine and names a file it could not save, Quick Open
opens a listed file, and another folder, a stopped daemon or removing the last
repository drops the results. A new
conversation gets a worktree cut from a branch of the machine, and an existing
conversation moves to it from the picker. Add repository registers a checkout on
the machine (and keeps the dialog for a folder that is not a checkout's root).
Removing it keeps its files and This Mac's saved pins and lists for the same path,
and adding it again restores it. The window closes when Connections removes the
machine.

On macOS the fixture's daemon learns of file changes from `fseventsd`, one service
for the whole computer. Overloaded, it reports a new file seconds to over a minute
late, or not at all, and the window then looks broken although it is not. The ADR
0144 case (`aLinuxMachineOverSshOpensItsOwnWindow`) therefore times up to eight new
files with `QFileSystemWatcher` (`tests/FileEventHealth.h`, about 1.5 s on a
healthy computer) just before its shell changes. When one takes over a second it **skips** with the measured delays; the
rest of the case is then untested on that computer. Real Linux machines use
inotify and are not concerned. To recognise the state:
`ps -o pid,pcpu,time,lstart -p $(pgrep -x fseventsd)` shows `fseventsd` at about a
whole core or more for minutes. It is a shared system service: on a shared
computer, ask whoever looks after it instead of restarting or killing it.
`faifocode_file_event_health_tests` checks the judgement with made-up delays.

The Git owner test covers argument and checkout refusal, linked checkout discovery,
binary index content and staging and committing in a temporary repository.
`faifocode_owner_workspace_git_queue_tests` covers waiting for a turn: a commit sent
while the refreshes of two windows hold every slot (real Git behind a script that
delays reads), a connection that closes with a commit waiting, order around a change,
a new worktree without the commit sent after its request, one asked for during a fetch,
the four-command limit, the wait against the client's time, a full queue and shutdown.
It also covers a change whose checkout is still being looked up: what waits for it, a
lookup that ends too late, is refused, or loses its client, and the slot it takes.
`faifocode_owner_worktree_lookup_tests` covers how `git.branches` and `git.worktree.add`
find checkouts: worktrees linked with relative paths, also through symbolic links, the
repositories saved for them, and a disk that does not answer. Except on Windows, a worktree
entry that is a pipe stands in for that disk: the daemon answers other requests, a commit
sent meanwhile stays out of the new worktree, and nothing is created once time runs out,
the window closes or the daemon stops.
`faifocode_owner_workspace_git_queue_tests` also has a window that reads slowly or not at
all while diffs, search pages, Atlas bundles, files and a large event are sent to it.
`faifocode_unread_git_commands_tests` covers commands that lie unread because the window
reads slowly, on every system, with the real daemon, socket and Git. Through
`DaemonClient`, a commit, a Discard and a new worktree that the window gave up on change
nothing once the connection moves again, nor do those of an app that sends no
`timeout_ms`; a commit held for a moment runs. A plain socket covers a request in two
parts, many at once, a full buffer, a busy event loop, a commit sent just before reading
resumes and a connection that closes. After each refusal a new commit succeeds.
The same test holds requests back on their way, as a connection that stands still does: a
commit, a stage, a Discard and a new worktree that the window gave up on change nothing when
they arrive, and those held for five seconds run. A commit held on its way and then kept
waiting by the daemon runs when either takes 14 seconds, but not when both together take
longer than the window listens. A delete, a save, a rename and a new folder kept waiting
the same way change nothing once their time is over, and run while some is left. Except on
Windows, a new worktree whose
time was mostly spent on its way stops looking for its base checkout when the rest is over.
`faifocode_owner_workspace_git_queue_tests` moves the clock that counts sleep ahead while
commands wait: those the machine slept through never start, before or after their checkout is
found, and a short sleep leaves less time. `faifocode_sent_clock_tests` covers the
estimate of the daemon's clock with given times (slow answers, drift, a clock that stood
still), what the daemon makes of `sent_clock_ms`, and `clock_ms` at the frame limit.
`faifocode_daemon_client_reconnect_tests` covers daemons with and without
`git.sent_clock/1` and `fs.sent_clock/1`, and changes that wait in order for `daemon.clock`.
No automated test puts a computer to sleep.
`faifocode_late_file_changes_tests` does the same for files, on every system, with the real
daemon, socket, disk and `DaemonClient`: a delete, an overwrite, a save, a rename, a new
file, a new folder and each step of a large save that the window gave up on change nothing
when they arrive, also when a new file has taken the name, and late uploads keep no place.
Those held for five seconds run, and a refusal that arrives in time says that nothing was
changed. `faifocode_owner_workspace_files_tests` covers which requests can be too late and
whose upload a late step drops, and `faifocode_machine_file_system_tests` that a refused
save keeps the unsaved text.
`GitParserTest` fails the status after a successful stage (busy and unanswered, with
and without the machine's change notice) and checks that the list catches up, that the
tries end and that the panel's notice is then set; `faifocode_machine_git_refresh_tests`
does the same through a real daemon and its socket, with statuses that are killed or
hang past the daemon's 15 seconds. Both also change files while a status waits for its
turn or runs: no second status starts beside it, one follows for all the changes, and
the refreshes then end. `GitChangesPanelTest` renders the
notice (`FAIFOCODE_GIT_OUTDATED_CAPTURE=<folder>` saves it).
`GitParserTest::machineRunnerKeepsTheSamePathLocalRepositoryUntouched` gives the
two machines the same pathname and checks the actual local file and index.
`faifocode_owner_git_actions_tests` covers `git.discard` (staged text, deletion,
conflict after a write or after staging and unstaging, a new file named like a staged
deletion, scope escape, option-like names, filters, unmerged files), `git.branches`,
`git.worktree.add` and their refusal over Control v2. Its Trash cases run only on
Linux, where `XDG_DATA_HOME` points the Trash at a test folder. They include the
copy to the home Trash that Discard and the Explorer's Move to Trash (`fs.remove`)
use for an item on another disk, and a file written while that copy's original is
being removed. A new file whose copy outlasts the client's wait is checked on every
system: it stays where it was.
`GitParserTest::machineDiscardKeepsTheSamePathLocalFile` and
`ExecutionWorktreeDialogTest::aMachineCreatesTheWorktreeInsteadOfThisComputer` keep
a real local repository at the machine's path and check it is unchanged.
The paired Control v2 fixture sends authenticated file requests after an owner
save and checks paging, search, file, diff, stale revision, ignored data and
refusal of `fs.write`, `git.run` and `search.start`.

`faifocode_remote_relay_backend_tests` drives ADR 0119's `RelayMachineBackend`
against a loopback hosted service whose replies are shaped like the deployed hosted service's
session, worktree and command DTOs, with a synthetic host that decrypts each
command, runs it once and signs its result: a full turn with an approval and a
question, a session created in an empty host-verified worktree, per-worktree
verification (a mismatched scope, an ungranted worktree, the bound), an outbox
retry of the same ciphertext across a simulated restart, offline and
reconnect, and a revoked credential that fences an in-flight result. It also
covers lazy, cached and bounded worktree verification that never delays a
listing, a backend destroyed mid-request, live events resuming after a fence
during an events poll, requests held while reconnecting, a failure reported
only for a command that is never sent (one the hosted service holds is queued and
completes once), and a result applied only after its completion is recorded
and re-read while the link stays up. A `pendingApprovals` read never reaches
the outbox or a restart, a refusal without a code fails only its command while
a 503 without a code keeps it for the link, event polls stop for twenty closed
conversations (a read does not restart them) and stay bounded to the one that
is open, and a worktree granted after a `worktree_not_granted` verdict appears
once the verdict expires. An account refused with `entitlement_required`, on
sending a command, while one runs or on a read, ends the link and its commands;
nothing is sent again after access returns, after a restart, by a new backend
whose outbox could not record the end, or because the session rotated while the
command was in flight, also when another machine of the account was the one
refused. `faifocode_remote_control_client_tests` covers the session rotation
behind it, once per refusal and also when it names no entitlements, and
`faifocode_machine_end_to_end_tests` the hint in Connections, the conversation
window and the pairing card.
No network, account or provider is used.

The worktree-context lane is isolated: `faifocode_daemon_worktree_context_tests`
uses temporary repositories/journals and a fake Codex process;
`faifocode_daemon_worktree_activity_tests` uses the same kind of fixture with a git wrapper
first on `PATH` to show that a tool call's worktree activity runs no git process, that
adding or removing a linked worktree is seen on the next tool call, and that a local
`session.worktrees` waits for its git off the daemon thread (POSIX only);
`faifocode_daemon_context_relay_tests` uses production hosted service encryption/serialization
against in-memory and private loopback hosted service fixtures, with in-memory credentials. A
paired phone's `session.worktrees` is also held at a gated git on `PATH` (POSIX only) to show
the daemon thread keeps answering and the page is acknowledged only after git ends. It never
attaches to the user's running daemon or hosted service. Do not install/restart the app or
enable live-provider flags when running this lane. UI changes require updating
the corresponding Atlas mock first.

Changes to recorded outside-file access also run
`faifocode_daemon_workspace_files_tests`, `faifocode_transcript_file_opening_tests`,
and `faifocode_daemon_session_fork_tests`. Verify a completed tool read/edit
in a plain directory and through macOS temporary-directory aliases, denial of
forged paths or sibling access, cross-conversation and fork isolation, symlink
and traversal refusal, and rejection of an authenticated relay write attempt.
For transcript source changes, activate the actual Read title (mouse and keyboard)
and Open resource button in live and restored rows after switching checkouts.
Verify the normal source editor, line position, and literal percent escapes and
special characters. Exercise dynamic reads and Codex structured `cat` and `sed`
read actions before switching, after switching and after daemon restart. Include
leading and interior dot components, and refuse parent traversal, malformed
selectors, and symlink aliases even when they would lead to a recorded file. A
relative title must refuse without a source cursor or the event's recorded checkout;
a relative path the reply names only as inline code opens from that checkout, and an
absolute path opens without either, as any file the user can read. After deleting a recorded file, click the Read title and verify
the missing-file message without opening a tab.
Fork and reopen the journal to check inherited
turn receipts, rejection without a receipt or with a replacement checkout, and
separate source receipts for new fork turns.

- Documentation-only: `git diff --check`; validate any edited YAML/JSON.
- Multirow journal append changes: the daemon protocol fault fixture verifies
  complete/partial ignored writes, rollback, repair and reopen; activity tests
  also exercise running-turn lookup plans over 100,000 historical rows.

- Journal startup changes: deferred commit-failure fixtures cover turn/replay/
  activity backfills, unchanged stored rows, diagnostic preservation, write-lock
  release while the failed object remains alive, repair and reopen.

- Journal migration copy protection (ADR 0087): the journal-space target observes
  a synthetic 64-MiB copy while SQLite writes under umasks 0022 and 0077. It checks
  private staging, final POSIX permissions, retained hashes, integrity, bounded
  stale-artifact cleanup, preservation of unknown entries and repair/retry.
  POSIX-specific cases skip Windows; this is not Windows ACL or multi-GB evidence.

- Media cleanup changes: temporary reference catalogs exercise malformed data,
  file/directory symlinks, unsupported filenames, per-file/catalog limits, preserved
  shared bytes and metadata, repair/retry and absent/empty-catalog compatibility.

- Media dedup changes: attachment/inline-item fixtures cover valid files, corrupt/
  short/oversized bytes, directories, symlinks, unreadable files, owner-only
  permissions and repair/retry without changing unsupported entries.
- Media publication changes: attachment/inline-resource/local-image fixtures
  verify unsupported ownership preservation, no false publication, dedup and
  shared repair/retry. An isolated POSIX child with a file-size limit checks real
  partial-write rollback; other platforms explicitly skip that one fixture.
- Fork media changes: fake-provider tests cover invalid/unsupported source and
  target metadata, retained conflicts, rollback, matching retry, missing-source
  compatibility and reopen cleanup following a deferred journal commit failure.
- Reference-preview changes: `faifocode_daemon_media_preview_tests` exercises
  canonical references, ownership bounds/types/links, blob identity, byte limits,
  unchanged invalid data and repaired JPEG output; no UI or live media is used.
- Tombstone catalog pagination: `faifocode_provider_deletion_tests` covers actual
  keyset plans, row/byte limits, removed cursor rows and malformed storage;
  `faifocode_desktop_daemon_client_tests` covers real local IPC with 30,000
  tombstones, legacy fallback, malformed pages, fresh live-catalog ordering and
  stale reconnect callbacks. Opt in to 100k/300k synthetic deletion/catalog
  probes with `FAIFOCODE_RUN_DELETE_BACKLOG_TESTS=1`; they use temporary journals.
- Journal startup (ADR 0096): `faifocode_daemon_journal_startup_tests` checks that
  legacy turn-number, title and turn-start backfills run only below format 1.
  It also checks that activity indexing runs after open in passes bounded by rows
  and payload bytes, that a failed, busy or marker-losing pass keeps its marker,
  that a new event waits for its session's backfill, which goes first, that a
  partly indexed group is not published and that drained rows match live indexing
  (ADR 0097). Opt in to the 300k-row timing over 20k sessions and over one session
  with `FAIFOCODE_RUN_STARTUP_BACKLOG_TESTS=1`; the first open, an append to a
  marked session, each activity backfill pass and the second open must each stay
  under 250 ms.
- Activity files backfill (ADR 0102): `faifocode_daemon_activity_groups_tests`
  checks that a journal indexed before `activity_files` keeps its groups hidden
  until their files are listed, that a failed pass keeps its marker, that edits
  completed during the listing are kept, and that forks and deletions carry or
  remove the marker.
- Journal migration recovery: `faifocode_daemon_journal_migration_recovery_tests`
  migrates a pre-format journal (60k rows in 2,000 sessions, without five later
  columns, the turn indexes and the activity tables) on a nearly full 256-MiB disk
  image (macOS `hdiutil`; skipped without it) and kills a child process at six
  times during the migration. The open must report the full disk, leave an intact
  journal without the format marker, and finish on the next open with the same
  schema definitions and table contents (worktree catalog without its clock) as
  an uninterrupted migration. The child opens only `LocalJournal`; startup
  compaction has its own interruption tests in `faifocode_daemon_journal_space_tests`.
- Media retirement: `faifocode_daemon_protocol_tests` leaves media behind an
  interrupted release and an unreferenced write, and expects startup retention to
  delete both while keeping media a live session shares, a foreign file and a FIFO
  with a canonical name; a media root that links to another directory is left alone.
- Media reads: `faifocode_daemon_lifecycle_tests` sends 24 deferred previews at
  once and expects 8 `busy` answers and 16 previews, then a free slot again;
  `faifocode_daemon_protocol_tests` gives a viewed-image path that is a FIFO and
  fails if reading it blocks for 2 s.
- Journal query audit: `faifocode_daemon_journal_query_audit_tests` traces every
  statement of 26 journal operations (append, transcript reads, activity pages,
  large-event fragments, fork including its snapshot reader, delete and purge,
  backfill, a late changed-files pass over 100k items in five groups, retention and
  garbage passes) on a conversation with 100k events of its
  own, next to 2,000 other sessions with 200k events and a conversation whose large
  tool results include three orphans. It fails a statement with more than 5,000
  full-scan steps, an automatic index or 200k VM steps. It reads SQLite's counters
  through the driver handle, so it is built only when CMake finds SQLite3 and skips
  when the driver uses a different SQLite build. Statement counts do not bound bytes,
  memory or the total work of an operation; media files are outside it.
- Journal format (ADR 0095): `faifocode_daemon_journal_space_tests` refuses a newer
  journal in both startup compaction and `LocalJournal` with byte-identical file
  contents, including a newer format only in an uncheckpointed WAL (written by
  `python3`; skipped without it), keeps a newer journal's `.compact` artifact,
  refuses a negative format, and records the format for new and pre-versioning
  journals.
- Staged fork copy (ADR 0094): `faifocode_daemon_session_fork_tests` covers one
  read snapshot while the source changes, byte-exact malformed TEXT, interrupted
  copies recovered as purge work at open, ignored purge/staging writes on abandon
  and at open, duplicate destinations and source
  deletion during a host fork. The 1k/2049-row fixtures assert the ADR 0094
  per-pass limits (2048 rows or 8 MiB), progress and bounded completion. Opt in
  to 100k/300k characterization with `FAIFOCODE_RUN_FORK_BACKLOG_TESTS=1`.
  Begin, slowest-pass and finish timings remain diagnostic; a shared runner's
  filesystem/scheduler latency is not a correctness threshold.
- Bounded history purge (ADR 0093): `faifocode_provider_deletion_tests` covers an
  ignored purge marker, tombstone retention while purge is pending, a stalled
  pass, an ignored marker delete, event-loop draining, reopen, and that the
  deletion itself leaves a long history in place. The opt-in
  backlog probe asserts the delete command stays under 500 ms and each purge
  pass under 250 ms. `faifocode_daemon_cloud_privacy_tests` covers 413 retry, late
  202 and a fresh upload of a deleted generation's residual history.
- Paged live catalog (ADR 0131): run `faifocode_provider_deletion_tests` (bounded,
  complete, ordered pages over the frame limit; malformed requests) and
  `faifocode_desktop_daemon_client_tests` (refresh and discovery read every page).
  `faifocode_sidebar_scale_tests` covers building only the rows the sidebar shows.
  `benchmarks/run-large-workspace.sh` measures the real app with a large install.
- Live-only discovery (ADR 0092): run provider deletion, Desktop daemon client,
  Desktop session discovery, lifecycle and headless CLI targets. Real temporary
  daemons with fake providers cover 20k/100k retained tombstones and zero repeated
  deletion signals; scripted peers cover legacy/paged fallback and replay gaps.
  Server tests prove tombstone tables are not read and retain the wire limit.
- One Pro module: focused target plus its directly affected tests.
- Shared header or desktop shell: build and run the tests of its consumers.
- Client transport-buffer changes: `faifocode_daemon_client_upgrade_policy_tests`
  observes unread bytes with dispatch paused before/after hello, then verifies
  exact-limit pipelined frames and subsequent delivery without reconnect.
- Daemon client reconnect changes: `faifocode_daemon_client_reconnect_tests` against a
  local fake daemon checks that a lost connection is replaced by a new socket object (the
  old one is destroyed) and that replies arrive afterwards, and that a client started before
  the daemon exists still gets replies once it appears. The hang seen on Windows when an aborted
  socket was reused is documented in `AgentMessagingTest` (T-17); this test does not reproduce it.
  It also checks, with a script in place of the engine, that several clients start one engine
  between them and start another after 10 seconds when none answered.
- `core/` change: build and run the related Lite tests (`lite-dev` preset) and the related Pro
  tests.
- C/C++ definition navigation: run `faifocode_lite_window_tests` with `clangd` on
  `PATH`. Its disposable compilation database and source files exercise exact
  overload selection, unsaved edits before and between requests, UTF-16 position
  conversion and navigation without opening Search.
- Git/workspace symlink fixtures use native filesystem symbolic links, including
  directory and dangling links. `QFile::link()` creates Windows shortcuts and
  must not substitute for these fixtures. Git fixtures set repository-local
  `core.symlinks=true`; inability to create a real link fails setup rather than
  silently skipping the boundary assertion.
- QML layout or native rendering: offscreen tests plus the relevant native
  screenshot/pixel check documented in `agent-workspace.md`.
  `agentQmlUsesBoundedAnimationsAndKitPrimitives` rejects infinite animation loops,
  unexpected frame animations, and the removed local metrics/icon/tooltip resources.
  `measurementTimerStopsAndRestartsForNewRows` exercises measurement exhaustion,
  layout changes and window visibility. The row-measurement suite checks that
  resource-backed bodies do not starve text and that a new layout re-enables work.
  `faifocode_interface_font_tests::agentThemeUsesKitAndEditorMono` changes the
  shared theme and zoom without a host update and checks the rendered header,
  page colour, profile typography and configured mono font. It runs first in its
  process so earlier font tests cannot preload Porto Faifo Sans and hide a startup bug.
  It also checks code-frame/caret alignment, table header baselines and the brand
  image bounds after zoom changes. `markdownTableAfterCodeKeepsHeaderCells` covers
  Qt Markdown's leading empty cell paragraph and preserves intentionally empty
  headers across repeated formatting. Set
  `FAIFOCODE_THEME_AUTHORITY_CAPTURE=<prefix>` in its native Cocoa run to capture
  light/dark at 1/1.25 zoom. These captures cover the theme-authority regression;
  the complete app/mock state matrix remains a separate acceptance item.
  These checks do not replace the Apple Silicon foreground/background CPU
  measurements required by #126 or the app/mock comparison required by #136.
- Performance-sensitive behavior: Release build and the matching script under
  `benchmarks/`; record hardware and raw results.

### Terminal CPU gate (#599)

A change to the terminal (`core/src/terminal`, `core/src/terminal_app`) made for epic #599 is
compared with the committed baseline on the baseline's machine with nothing else running. The
features of the epic were measured after they merged, one build for each merge commit, so that the
wait for a quiet machine held up no feature (owner's decision, 2026-12-23):

```sh
./benchmarks/run-terminal.sh --compare benchmarks/results/raw-20261222-terminal-baseline.txt
```

It runs offscreen without a provider, takes about eight minutes and prints the change in CPU
time, wall time and wakeups of each workload: throughput, full scrollback, resizing, Find, and
one and ten idle shells. On a machine that other work shares, use
`benchmarks/measure-terminal.sh`, which waits for quiet before each run and drops disturbed
ones; the baseline was recorded with it. Post the table on the sub-issue. If any workload is
marked (15% or more CPU time), or an idle terminal shows any sustained CPU above the baseline,
stop and ask the owner, and name the merge that caused it. Only when the runs of an idle
workload differ by more than 7% CPU, judge it by instructions and wakeups instead: neither may
exceed the variation of the baseline's runs (owner's decision, 2026-12-23). The features' rise of
about 5% in idle instructions was accepted on 2026-12-24. #1164 then took them to about 90% below the
baseline, so compare idle workloads with a build that has it as well. The numbers of each feature are in
`benchmarks/results/2026-12-24-terminal-features-macos-m6.md`; workloads, columns and options are in
`benchmarks/README.md`.

### Native idle CPU (#126)

Run this manual check for native UI acceptance and before release. The dedicated
fixture mounts the production Agent Workspace with three synthetic conversations
and a short transcript. It uses temporary preferences and no provider or daemon.
It measures the UI surface, not the complete desktop/daemon process topology.

```sh
cmake --preset release -DFAIFOCODE_BUILD_BENCHMARKS=ON
cmake --build build/release --target faifocode_agent_idle_benchmark
python3 benchmarks/run-agent-idle.py build/release /tmp/idle-running-active --capture
python3 benchmarks/run-agent-idle.py build/release /tmp/idle-running-background --visibility inactive
python3 benchmarks/run-agent-idle.py build/release /tmp/idle-no-work --work idle
python3 benchmarks/run-agent-idle.py build/release /tmp/idle-hidden --visibility hidden
python3 benchmarks/run-agent-idle.py build/release /tmp/idle-minimized --visibility minimized
```

`--visibility minimized` minimizes the window a second after `ready` and expects no
held clock. For captures, the fixture binary also accepts `--open=mode`, `model` or
`limits` to open that composer panel first, like the mock's `--open`, `--open=reviewer`
for the header's Reviewer menu, `--open=composer` to focus the input, or
`--open=welcome` for an empty conversation like the mock's `workspace/welcome`. `--open=viewer` opens the
image viewer on the mock's sidebar capture, and `--open=tasks` shows the mock's three
background tasks (running, completed and failed) like its `workspace/running` strip. With `--open`, the
active conversation is the mock's Claude Opus 5.5 conversation with its fixed catalog and
usage (context, session cost and tokens, and three plan limits); runs without `--open`
keep the default CPU workload. `--transcript=claude`, `codex` or `cursor` replaces the
messages with the message rows of the mock's `workspace/<provider>` transcript, projected
from synthetic journal events through `daemonWindowMessages` (`--transcript=error` is the
mock's `workspace/error`: a prompt, a `runtime.error` and the failed turn end), and
`--scroll=0` to `1`
positions the transcript like the mock's `--scroll`; `--expand-groups` opens every
activity group first. `--display=secondary` (or a screen index) places the window like
the mock's `--display`, so review windows stay off the main screen, and `--hold` keeps
the window open for review without measuring. Under `QT_QPA_PLATFORM=offscreen` a
`--capture` run only saves the window and exits. It is not a CPU measurement, but it
lets a locked or headless Mac compare against the mock's offscreen `--screenshot`, both
at 1×.

Use an Apple Silicon Mac with a 2× display. The macOS app bundle lets computer use
identify the fixture separately from the installed app. After `ready`, focus the
fixture for `active`, or another native app for `inactive`. Keep that state until
the result; do not type, hover or scroll during measurement. The fixture waits for
three stable seconds, stops its readiness polling, then samples for 12 seconds.
Optional captures finish before a second warm-up period. Changing application
state during a visible-window sample invalidates it. A readiness timeout is not a
low-CPU result.

The runner saves JSON events, environment metadata, stderr and the requested
`top -l 5 -s 2 -pid <pid>` samples. Use a new, empty output directory for every
attempt, including invalid ones; the runner refuses a directory that already has
files. It stops the fixture and reports a collection failure when the run exceeds
`--timeout` (150 seconds by default) or `top` did not record all five samples for
the fixture process. The fixture also invalidates a sample when the window is
resized, minimized, moved to another screen or changes device pixel ratio while
it is measured, and checks the fixture conditions again at the end. Compare the four interval samples after top's
initial sample, alongside the fixture's process-CPU and rendered-frame counts.
Check `fixtureValid` and `valid`: Cocoa/Metal, 1440×900 at 2×, three realized rows,
stopped transcript measurement, expected activity-clock ownership and stable
window state are required. Working QML sidebar rows hold the animation clock
beside the running transcript, so a running sample reports three
`sidebarClockHolders`. The desktop shell draws its sidebar with Widgets
`faifo::ConversationRow`, which this fixture does not measure.

The #126 targets are ≤7% running in front or behind another app, and
approximately zero with no running work or when hidden or minimized. They were
relaxed from 5%/1% on 2026-11-08 after the native measurement, because each tick
of the kit's shared clock redraws the whole 2× window. On 2026-11-09 the
background target moved from ≤2% to ≤7%: the kit (ad86196) now keeps 20 Hz behind
other apps instead of 4 Hz, which stuttered visibly on a watched secondary display.
On that DELL display at 1× (so `fixtureValid` false), with three working sidebar
rows and the transcript, running behind another app measured 3.4–6.6% over three
runs, up from about 1.6%. A qualified 2× sample at the new rate is still to be
recorded. Earlier, at 4 Hz behind, `feat/new-ui` 3a9117b8 with kit d476382 measured:
- running in front 2.1–5.3% over three runs;
- running behind another app 0.5–1.0%;
- no work 0.2%;
- hidden or minimized 0.04%.

All samples were valid, on an M1 Pro built-in display at 2×. Foreground samples
vary between runs, so record at least three. Also run `--work idle --visibility inactive` and
`FAIFOCODE_REDUCED_MOTION=1` when checking stop conditions. The sample must show no
new frames when its activity and measurement timers have stopped. Record invalid
attempts and unmeasured states; this fixture alone does not qualify Atlas Widgets
or every application state.

Automated stop checks cover the rest of #126:
- the QML scan in `agentQmlUsesBoundedAnimationsAndKitPrimitives` rejects
  `Animation.Infinite` and any `FrameAnimation` outside the self-stopping
  allowlist;
- the transcript measurement timer, row-window growth and wheel glide stop on
  their own;
- hidden, minimized (alone or inside a main window) and reduced-motion views hold
  no clock;
- in the daemon, the approval expiry timer runs only while a request can expire,
  and the remote-peer tick only while a peer is connected
  (`expiryTimerRunsOnlyWhileARequestCanExpire`,
  `helloEpochSupersedeAndRevocation`).

Browser and SDK wiring changes also run:

```sh
(cd apps/browser && npm test)
node --test apps/daemon/providers/claude-sidecar/test/browser.test.mjs apps/daemon/providers/claude-sidecar/test/transcript.test.mjs apps/daemon/providers/claude-sidecar/test/input.test.mjs apps/daemon/providers/claude-sidecar/test/tasks.test.mjs
```

Computer-use changes also run `(cd apps/computer && swift test)`. TCC grants
cannot run in CI. After changing the agent, run `apps/computer/scripts/e2e.mjs`
on a Mac against a `--testing` build and the fixture app (see
`apps/computer/README.md`). It covers background input under a covering window
and foreground input on the work display. With two displays connected it also
checks that granted apps move to the secondary display. Use `--manual-esc` when
the kill switch or Stop changed.

The sidecar test uses a temporary fake SDK, never an authenticated model. The
browser suite includes reset-after-denial socket regressions and read-only engine
readiness checks. CI installs pinned Playwright Chromium for this lane.
The browser runs only with its sandbox: on Ubuntu 24.04 and later these tests need an installed
Google Chrome, or `kernel.apparmor_restrict_unprivileged_userns` at 0, which the CI job sets.

The economic context harness also runs fake-SDK tests with no provider quota:

```sh
node --test tests/daemon/claude-sidecar/compact-window.test.mjs tests/daemon/claude-sidecar/idle-compaction.test.mjs tests/daemon/claude-sidecar/usage.test.mjs tests/daemon/claude-sidecar/background-tasks.test.mjs tests/providers/codex/contract.test.mjs
```

They check Claude's per-launch flag on new/resumed queries, inherited environment,
invalid input refusal, background-task preservation, and the resolved threshold
remaining separate from physical capacity. Wire assertions do not demonstrate
native threshold resolution, boundary-only compaction, actual cache hits or cost
savings; those require an explicitly authorized provider experiment.

A 2026-10-07 metadata-only check against native Codex CLI 0.160.0 accepted compact
config on start and successive resumes (272k then 500k). An empty generated
rollout was flushed with archive/unarchive before resume, then archived and
removed. No `turn/start` or model request was sent. This does not verify the
provider's unreported resolved threshold or actual compaction behavior.

## Opt-in tests

For activity and transcript loading performance, run the local IPC and Qt Quick
fixture with
`FAIFOCODE_RUN_LARGE_ACTIVITY_TEST=1 ctest --preset dev -R '^faifocode_desktop_activity_groups_tests$' -V`.
It expands an activity group during a synthetic running turn and switches to a
completed member. The first rendered details and the first rendered answer must
each appear within 500 ms of their respective actions. The temporary journal
contains 12 conversations, 96 earlier turns each, and two 1,600-step groups. It
starts zero provider sessions.

Authenticated and native tests are excluded from routine automation:

```sh
FAIFOCODE_RUN_LIVE_AGENT_TEST=1 \
  build/dev/faifocode_agent_tests liveCodexSmoke

FAIFOCODE_RUN_LIVE_DAEMON_TEST=1 \
  build/dev/faifocode_daemon_lifecycle_tests liveCodexDaemonSmoke

FAIFOCODE_RUN_LIVE_DESKTOP_DAEMON_TEST=1 \
  build/dev/faifocode_desktop_daemon_client_tests liveDesktopDaemonSmoke

FAIFOCODE_NATIVE_ATLAS_TEST=1 \
  build/dev/faifocode_atlas_tests nativeAtlasSmoke
```

The live Codex test consumes provider quota and requires explicit user intent.
Do not enable it merely to obtain broader coverage. Native UI checks require an
interactive graphical session and must not replace deterministic tests.

Provider transcript changes also run `faifocode_provider_transcript_tests` and
`faifocode_claude_sidecar_tests`. The latter runs Node's built-in test runner with a
local fake SDK; it never authenticates or consumes provider quota. It covers SDK
snapshots/deltas, tool results, AskUserQuestion, interrupting a pending tool
permission, and allowing `faifocode_agents` tools only when the daemon injected the
server. Conversation navigation tests cover background approvals followed by
Confirm or Stop. Cursor adapter tests cover provider-specific permission option IDs
and cancellation while a permission is pending.

For Codex reconnect handling, run `faifocode_turn_acceptance_tests`,
`faifocode_daemon_activity_groups_tests`, `faifocode_provider_compatibility_tests`,
`faifocode_provider_handoff_tests` and `faifocode_daemon_push_signal_tests` alongside
the provider transcript checks. FakeCodex reconnects during an open tool step with a
staged image. The same turn completes once and releases the image at the end.

Bundled UI skill changes run `faifocode_bundled_browser_runtime_tests` and
`faifocode_provider_skill_policy_tests` for discovery and equivalent routing
across Team roles and ordinary conversations.
Claude Team skill changes run the sidecar permission and query-option fixtures
plus the pinned SDK prompt fixture. Point `FAIFOCODE_CLAUDE_SDK_DIRECTORY` at the
local SDK package and run
`node --test tests/daemon/claude-sidecar/background-sdk-offline.test.mjs`.
The prompt fixture sends synthetic requests only to loopback and checks that
project and user memory and the allowed skill appear, while unrelated project
and plugin skills disappear. Synthetic model responses invoke a listed and an
unlisted skill to check the actual Skill tool results. For a token comparison,
use matched fresh
sessions with the same model, workspace, input and cache conditions. Compare
first-request uncached input, cache-read input and cache-write input separately
and sum them for total input. Request bytes from the loopback fixture do not
measure provider token counts or cache behavior.

The September 2026 local Release verification has a known baseline in
`faifocode_agent_tests` (14 existing UI assertions, including typography and
interaction expectations). Compare failure names against the pre-change run;
provider/daemon and transcript navigation suites must pass independently.

For a synthetic native zoom capture (no provider calls):

```sh
QT_QPA_PLATFORM=cocoa QSG_RHI_BACKEND=metal \
FAIFOCODE_DISABLE_DAEMON_AUTOSTART=1 FAIFOCODE_ZOOM_CAPTURE=/tmp/faifocode-zoom \
  build/dev/faifocode_desktop_zoom_tests fontAndGeometryFollowZoomWithoutCompounding
```

This checks the same geometry assertions on the native platform and writes
sidebar/chat captures at each zoom size. Inspect text clipping, spacing and
control alignment at Small and Large as well as the unchanged Medium baseline.

### Execution worktree UI lane

`faifocode_daemon_claude_worktree_tests` checks Claude capability/availability,
same-thread A → B → A continuation after host restart, stale revision refusal,
and turn/approval/background-task fences. Run the sidecar `resume.test.mjs` and
`tests/daemon/claude-sidecar/background-tasks.test.mjs` too: they cover newest-history
copying on a return visit and refusal to terminate tasks for a cwd change.
These use fake providers and temporary Git repositories; they do not test an
installed iPhone or consume provider quota.
The desktop daemon-client target also builds the daemon executable: discovery
checks that this binary exists even when the test runs its service in-process.

Worktree lifecycle changes also run `faifocode_team_storage_tests`,
`faifocode_team_task_git_tests`, `faifocode_agent_shell_tests`, and
`faifocode_conversation_worktree_tests`. The real Git fixtures cover ignored files,
index flags, unpushed commits, an external process with a nested cwd, and literal
branch and checkout names. Run the cwd case on Linux and macOS because the probes
differ. All fixtures use temporary repositories and fake providers.

Build `faifocode_execution_worktree_ui_tests`, `faifocode_daemon_worktree_context_tests`, `faifocode_daemon_context_relay_tests`, and `faifocode_desktop_daemon_client_tests` in the isolated context worktree. These cover the 1,248-entry paged picker, usage attribution, signed encrypted read/switch commands through a fresh loopback HTTP hosted service, and stable desktop conversation identity across switch/reconnect. Fake providers only. The dialog test captures `/tmp/faifocode-worktree-desktop-ui.png`; this is a widget interaction artifact, not production theme/device parity evidence.

## Atlas live isolated lane

Build `faifocode_atlas_live_tunnel_tests`, `faifocode_atlas_live_runtime_tests`, and `faifocode_atlas_tunnel_fixture`. Run the first two with CTest; set `FAIFOCODE_KETATLAS_CLI` to a private KetAtlas 0.5.2 executable for the real-runtime test (otherwise that case explicitly skips). No provider invocation, credentials, user daemon or running desktop app is used.

The codec/tunnel suite checks tampering, replay, direction/channel binding, credit-window crossing, binary EOF integrity and unregistered-origin refusal. The runtime suite checks synthetic CLI readiness and startup cancellation. Its optional real-CLI case serves static project files, verifies live reads after changing source, reattaches with fresh keys and a stable viewer port, and checks process cleanup. It does not authorize a project renderer. `faifocode_atlas_access_tests` exercises paired-device static starts with a fake CLI, including refusal/cancel assertions and fresh starts after Stop. These remote assertions are not a renderer-permission API.

Companion hosted service and mobile acceptance procedures are maintained privately. The public fixture executable remains available for native daemon tests.

Confirmation questions with one single-choice Yes/No (or Có/Không) pair submit the
original option ID on one click. Other questions retain their choice/text flow.
Free-text-only questions have no synthetic Other option. Test the card with
`QT_QPA_PLATFORM=offscreen qmltestrunner -input tests/qml`.

### Claude turn completion and response preferences

`node --test tests/daemon/claude-sidecar/steer.test.mjs` includes a fake SDK
that returns a final result but leaves output open after prompt input closes.
The turn must complete once, while accepted pending steering still receives an
answer. It also covers queued/stale/task-notification results during startup,
synthetic no-response frames, prompt UUID matching, explicit startup errors, and
visible failure on EOF or a bounded wait without an answer. These use a fake SDK
and consume no provider quota. `faifocode_daemon_worktree_context_tests` verifies that the response
preferences reach the Codex developer instructions once, stay out of start and
steer input, and stay out of the journal. Switched turns retain the provider-only
path and revision note without requiring another checkout check or announcement.
`faifocode_browser_provider_integration_tests`
checks that Claude, Codex and Cursor host instructions contain them exactly once. Claude/Cursor adapter fixtures retain the full provider prompt in
their logs and strip the suffix only when dispatching test commands.

### Shared background-task presentation

Run `faifocode_background_task_transport_tests` and `faifocode_agent_tests` after
changing task presentation. The transport suite uses a private local protocol peer,
not a daemon or provider: it covers registry pages beyond 16 rows, opaque cursors,
stale-cursor refetch, negotiated control/read permissions, cleanup revision payloads
and offline refusal. Agent Workspace tests `backgroundTaskBar`,
`managedTaskCleanupRequiresUserConfirmation`,
`managedTaskOutputFencesRequestsAndKeepsCursors`,
`managedTaskOutputRetriesAfterReadError` and `managedTaskStatesRender`
cover legacy compatibility, non-dismissable cleanup warnings despite a successful
root exit, explicit revision-fenced user confirmation, duplicate suppression,
read-only/offline/recovery, keyboard focus during registry loading, live theme/zoom
switching, output pagination/cache/request fencing, a failed output read followed
by a real Retry click and successful recovery (disabled offline, without read
permission or while pending), and all shared
states with 25 tasks. The render cases use light/dark at 900px and a 390px content
surface at 125% zoom, with the product sidebar hidden as in the embedded workspace.
`FAIFOCODE_BACKGROUND_CAPTURE_DIR` saves their Qt Quick offscreen captures. These
checks consume no provider quota and do not verify actual executor cleanup.

### Approval questions

`faifocode_approval_question_tests` runs the daemon with a fake provider: what each kind of question
shows, what the journal, the relay and phones get of it, and which clients may read the exact copy.
`faifocode_codex_approvals_tests` covers what Codex asks: commands with extra permissions, a network
host or input for a running terminal, file changes and MCP tools, each with and without the data that
says what they do. Its fake Codex sends the messages a test wrote, so no other provider is needed.
`faifocode_approval_card_tests` opens the cards of This Mac and of a remote machine on the same
questions; `FAIFOCODE_APPROVAL_CAPTURE` names a folder for their light and dark captures. Neither
uses a provider.

### Claude background tasks

The shared MCP/provider surface has a narrow offline Qt target:

```sh
cmake -S tests/daemon/agent-background-tools -B build/agent-background-tools -G Ninja
cmake --build build/agent-background-tools
ctest --test-dir build/agent-background-tools --output-on-failure
node --test tests/daemon/claude-sidecar/managed-background.test.mjs
```

It checks owner-free schemas, exact request-key/spec/cursor forwarding,
permission errors and the absence of any cleanup operation. The
sidecar fixture checks native Agent/Task/Workflow and explicit background denial
before permissive approvals, settings composition and review-hook preservation.
All providers use the existing injected conversation-bound MCP server. Its read
credential is insufficient for mutation: the host supplies a separate immutable
origin capability through MCP bootstrap, never through prompt/model arguments.
The narrow target also tests this capability state machine and credential capture.
Without a bootstrap mutation credential, MCP discovery omits start/stop while
retaining list/get/output. Concrete Cursor/Copilot Host fixtures verify that
capability opt-in still rejects start/stop until the exact epoch ACK, and that
review revocation removes authority. An unverified adapter remains a negative
control even after ACK; these tests never launch provider binaries.

For an explicit, no-inference check against an already installed SDK 0.3.354,
set `FAIFOCODE_CLAUDE_SDK_DIRECTORY` to that SDK package directory and run:

```sh
node --test tests/daemon/claude-sidecar/background-sdk-offline.test.mjs
```

The tests skip unless opted in. They yield no prompt and request only startup,
MCP refresh and background control, verifying rejection even when project settings try to
reenable background tasks. An earlier env-only configuration failed this test;
the host settings overlay is required. A synthetic MCP worker is removed and its
actual PID exit confirmed before its replacement starts; a removal ACK alone is
insufficient. This is not a live-model Bash/subagent
execution or timeout test. The normal sidecar fixture suite uses fake SDKs and
requires no installed SDK, provider account or quota.

The daemon build adds focused origin and Codex-isolation tests:

```sh
cmake --build build/daemon-dev --target faifocode_managed_task_origin_host_tests faifocode_codex_session_isolation_tests
ctest --test-dir build/daemon-dev -R 'faifocode_(managed_task_origin_host|codex_session_isolation)_tests' --output-on-failure
node --test tests/daemon/claude-sidecar/managed-transport.test.mjs apps/daemon/providers/claude-sidecar/test/process-barrier.test.mjs
```

These use trusted fake bootstrap acknowledgements, temporary journals and actual
local fixture processes, never a model. They cover review read/verify fences,
missing/spoofed/expired origins, idle/drain and queued requests, accepted child
policy snapshots, two-conversation process isolation, stale response IDs,
history/MCP setup failure and timeout, and SDK close failure before actual exit.
Concrete Cursor/Copilot host rows also verify start/stop rejection before ACK,
authorized dispatch after ACK, review revocation and retained read access; an
unverified adapter remains a negative capability control. Delayed/missing epoch
ACK rows run with concrete Codex, Cursor and Copilot adapters.
Synthetic history proves adapter behavior; it cannot prove installed-provider
history preservation. Installed-provider controls remain explicit opt-ins.

After the reviewed T-8 recipe, an explicit installed-Codex test uses the production
adapter and its real process/isolation/MCP lifecycle:

```sh
cmake --build build/daemon-dev --target faifocode_codex_offline_refresh_tests
FAIFOCODE_CODEX_OFFLINE_REFRESH=1 FAIFOCODE_CODEX_TEST_BINARY=/path/to/installed/codex \
  ctest --test-dir build/daemon-dev -R '^faifocode_codex_offline_refresh_tests$' --output-on-failure -V
```

Without the opt-in, its body skips before launching a CLI. It uses a fresh
child-only profile without credentials and a local model endpoint which always
rejects requests. An allowlist excludes model-turn methods; the sentinel must
record zero requests. The real adapter injects synthetic context through the
public API, restores the same thread ID, confirms prior MCP exit before new
provider launch, and discovers a new MCP epoch. Only the provider writes the
owned rollout; the test reads its marker without editing storage. This does not
test completed-turn history or model recall. See the
[provider gaps](decisions/0127-provider-origin-refresh-evidence.md).

The separate `faifocode_codex_bounded_refresh_tests` and
`faifocode_cursor_bounded_refresh_tests` targets default to skipping before any CLI
launch. They are not part of the quota-free acceptance matrix. A live run needs
an explicit provider opt-in (`FAIFOCODE_CODEX_BOUNDED_REFRESH=D-3` or
`FAIFOCODE_CURSOR_BOUNDED_REFRESH=D-3`), the installed executable in
`FAIFOCODE_CODEX_TEST_BINARY` / `FAIFOCODE_CURSOR_TEST_BINARY`, and the decision
owner's existing private ledger in `FAIFOCODE_BOUNDED_TEST_LEDGER`. Supply the
verified source head in `FAIFOCODE_BOUNDED_TEST_HEAD` and ledger owner in
`FAIFOCODE_BOUNDED_TEST_OWNER`. Never create a fresh ledger to repeat a consumed
allowance. The ledger requires `decision`, `maximum_per_provider`,
`owner_conversation`, `recall_allowed`, `retry_allowed`, and per-provider
`sent_or_uncertain` fields. Reservation occurs before delivery; errors and
timeouts do not refund it.

The separately authorized **D-7** additional Cursor turn uses
`FAIFOCODE_CURSOR_BOUNDED_REFRESH=D-7` and a distinct private ledger whose
`decision` is `D-7`. It retains the common owner/no-recall/no-retry/per-provider
fields above, plus `allowed_providers: ["cursor"]`, `maximum_total: 1`,
`previous_ledger` and `previous_ledger_sha256`. The previous ledger must still
be the unchanged D-3 ledger with all three provider allowances consumed and
the same owner. D-7 reserves its own Cursor count before forwarding and cannot
authorize Codex/Copilot or reset/refund D-3. Never recreate a consumed D-7
ledger. The quota-free proposal suite covers rejection of changed parents,
wrong scope/owner/decision, recall/retry, and reused allowances. The same
control/attestation, cheap named model, text-only, no-tools and history-refresh
barriers apply; no production mutation is enabled by this additional probe.

A later direct user instruction authorizes a separate **ten-prompt Cursor**
budget. Use `FAIFOCODE_CURSOR_BOUNDED_REFRESH=cursor-extra-10`, the existing private
ledger/owner/head variables, `FAIFOCODE_CURSOR_EXTRA_REFERENCE` matching its audit
reference, and an explicit `FAIFOCODE_CURSOR_TEST_PURPOSE` (initially
`canonical_failure_diagnostic`). This is a direct instruction, not a fabricated
decision answer. The ledger has `scope: "cursor-extra-10"`, Cursor-only scope,
total/per-provider maxima of ten, `authorization` metadata and two `parent_ledgers`
entries binding the unchanged consumed D-3 and D-7 files by SHA-256. Parent owners,
consumed counters and the D-7-to-D-3 hash chain must match. Private authorization
metadata stays out of source and prompt text.

The `invocations` journal records each reserved ordinal, purpose, source head and
model. Counter/journal mismatch, altered parents, broadened scope, reused ordinals
or an eleventh prompt are rejected. Atomic reservation remains before forwarding;
an error or ambiguous timeout consumes the ordinal. The owner chooses each next
verification step explicitly and stops once sufficient evidence is obtained;
there is no automatic retry loop. The current fixture still forwards only its
first prompt and intercepts the replacement prompt after real same-ID load.
Any later follow-up/recall that is explicitly added must also consume an ordinal.
Quota-free tests include `python3 -B tests/providers/cursor/extra-budget-test.py`
and the integrated ten-fake-prompt/eleventh-refused proposal case. These tests
cannot authorize a live provider run by themselves.

For the deliberate second additional probe, `FAIFOCODE_CURSOR_TEST_MODEL=composer-2.5`
and purpose `completed_history_refresh` select the catalog's non-fast named model.
Only that model and the original Haiku-low choice are accepted; Composer requires
the control or additional-budget mode. Its ACK must name the non-fast base ID or
explicit `[fast=false]` form and must not carry a conflicting fast option. Auto,
default, fast variants and mismatched ACKs fail the barrier. This opt-in changes
only the synthetic session, never the provider's default configuration.
Load diagnostics distinguish an optional response echo from the requested load
identity: `echo_present=false` has `echo_matches_requested=null`. A successful
ACP load may return an empty object; an absent echo is not an identity mismatch.

The separate inventory continuation uses purpose `injected_epoch_inventory`,
`FAIFOCODE_CURSOR_INVENTORY_ORIGIN=extra-ordinal-2` and
`FAIFOCODE_CURSOR_ORIGIN_SUMMARY` pointing to the private ordinal-two summary.
It accepts only the extra ledger with two consumed invocations, the matching
owner/cwd and the completed second invocation's original ID. Its summary hash,
completed-history outcome and confirmed cleanup must match. Composer non-fast,
attestation and no-tool gates remain required. This is separate from the old
D-3-only `READ_OWN_HISTORY` control; changing its purpose label is not a shortcut.
The wrapper rejects `session/new`, wrong IDs, failed loads, mismatched echoes,
absent/wrong-session history and duplicate prompts before reservation. Control
mode consumes nothing; live mode can reserve ordinal three exactly once. The
inventory path stops after that one prompt and requires inventory attributed to
its fresh injected worker before reporting success. Run the quota-free boundary
fixture with `python3 -B tests/providers/cursor/inventory-origin-test.py`.

These probes keep official inherited provider authentication, create a new
synthetic session and empty temporary cwd, and never scan existing history.
The native observer can record `assistant_refusal_rule` with only an allowlisted
P1–P6/U1–U2 rule ID and `plan`, `model` or `quota` category. These are stream
observations, not entitlement assertions; raw assistant text is never logged.
The Cursor adapter fixtures also cover ordinary answers quoting plan/usage
wording and split-chunk provider refusals. Run `faifocode_daemon_cursor_adapter_tests`
alongside the focused bounded-refresh classifier and Python attestation tests
when changing that refusal boundary, without enabling any native opt-in.
They pin cheap named models and check control/MCP before delivery. Cursor's
`control` opt-in intercepts the first prompt before the provider, without
reserving quota. Its live run passes only the initial authorized prompt;
the replacement transport's prompt is intercepted after the real load/model
response. History replay and MCP readiness come from the actual provider,
not that synthetic cancellation response. Both tests observe owned-process
cleanup; neither asks a model to recall history.

`faifocode_copilot_bounded_refresh_tests` follows the same opt-in pattern with
`FAIFOCODE_COPILOT_BOUNDED_REFRESH`, `FAIFOCODE_COPILOT_TEST_BINARY` and the existing
ledger/owner/head variables. Its default body also skips before CLI launch.
The separately approved D-6 Auto mode requires `copilot_auto_decision: "D-6"`
in that ledger; this changes the allowed model mode, not the allowance count.
The observer passes process-local `--model auto`, disables exposed model tools,
and checks the official session-scoped Auto configuration response and MCP
discovery before reserving/forwarding the one synthetic model prompt. The
replacement prompt is intercepted after real same-ID load. Underlying model
IDs are recorded only when the inspected ACP fields explicitly disclose them.
No default provider configuration is changed.

The Cursor discovery-approval proposal is separate from those model probes:

```sh
python3 -B tests/providers/cursor/discovery-proposal-test.py
python3 -B tests/providers/cursor/attestation-regression-test.py
python3 -B tests/providers/cursor/discovery-proposal.py --prepare --root /path/to/new-private-directory
```

The quota-free fixture tests use no provider. They verify the static
single-tool inventory, rejected mutation, matching project/ACP launch tuples,
private ledger writes before forwarding, refusal to reuse a mock allowance,
and refusal to credit one MCP instance's discovery to another instance. Private
attestation tests reject wrong nonce/epoch/tuple/OS peer PID and project-only or
incomplete handshakes. A real Node/Python fixture checks the actual preload and
Unix peer credentials without launching a provider.
The offline attestation regressions deliver socket events out of order and
verify immutable observation-time sequence/payload capture. `attested` and
`inventory` describe historical evidence; only `ready` can authorize a prompt
barrier. Exact-worker exit, close, EOF or error revokes readiness permanently
for that worker, including when older handshake records arrive later. Mock
wrapper tests revoke readiness during the wait, after the wait and at the final
barrier; the synthetic ledger stays at zero and no prompt reaches the fake
provider. A different instance's exit cannot revoke the injected instance.

The same suite drives RPC error, exit, timeout and assistant plan/usage-pattern
paths through a fake provider and wrapper. Diagnostics retain only an allowlisted
phase/reason and bounded integer RPC code/exit status, alongside event/PID/epoch
metadata. They do not retain raw error messages, configuration-command output or
assistant text. Assistant pattern enums are observations, not an attribution of
native RPC failure. Outstanding requests get a diagnostic after 30 seconds
(the Auto configuration wait also records its explicit 10-second timeout).
Timeout observation does not retry, refund a reservation or fabricate a response;
the adapter continues to own request completion/cancellation. These offline tests
launch only fixture Python/Node processes, never a provider CLI or model.
The observer also revokes readiness when its owned provider transport closes,
even if Node cannot deliver a child's terminal callback during shutdown. This
does not invent child lifecycle evidence or replace the independent PID closure
check. The bounded Cursor target has an always-offline canonical-diagnostic
classification test; only allowlisted adapter phase/reason enums escape it,
never the original message or unknown completion status. It runs with the live
opt-in unset and never launches a provider.
The full adapter's fake-ACP plan-refusal regression also verifies that successful
`end_turn` transport completion can still yield a failed canonical turn and no
completed assistant item. Its Auto plan-refusal and team-usage cases are likewise
quota-free. This is conditional adapter behavior, not proof of a live refusal's
cause when the original message was not retained.
Preparation starts no provider and executes no approval. Review its manifest,
checksum and `REVIEW.txt` before seeking the user's approval for the exact
native enable command. See the [proposal scope and revocation](decisions/0127-provider-origin-refresh-evidence.md#reviewable-cursor-discovery-approval-proposal).

After that exact approval, the Cursor production-adapter `control` run can set
`FAIFOCODE_CURSOR_APPROVED_PROPOSAL` to the existing proposal root, with its same
`CURSOR_CONFIG_DIR` and `CURSOR_DATA_DIR`. It uses the unchanged cwd and server
tuple from `session-new.json`, observing each newly spawned fixture instance.
By default this option is rejected in live mode: a static read-only approval does
not authorize a different mutation bootstrap. The explicit amended text-only
probe also requires `FAIFOCODE_CURSOR_ATTESTED_PROBE=1`, private per-transport
attestation, and the existing D-3 ledger. Cursor mutation remains disabled. A
project instance listing tools never establishes discovery for a separate
request-injected instance. Test-only `NODE_OPTIONS` instrumentation is restricted
to owned probe processes; no installed files, auth or default settings change.

`FAIFOCODE_CURSOR_READ_OWN_HISTORY=1` is a separate no-model diagnostic after the
allowance is consumed. It requires attested `control` mode and the existing
private ledger/owner. Only that ledger's synthetic Cursor ID and matching cwd
can be loaded; the target never scans history or delivers a native prompt.
It reports whether the known synthetic assistant marker replays, without
turning a failed or partial turn into completed-history evidence.

The earlier empty-session controls are retained for reference, not a loop to
repeat when their hypotheses and errors have not changed:

```sh
python3 tests/providers/codex/refresh-offline.py --executable codex
python3 tests/providers/cursor/refresh-offline.py --executable agent
```

The D-3 environment checkpoint adds a pinned Copilot control. Prepare an external,
test-only npm prefix, then invoke the already-installed CLI explicitly:

```sh
npm install --prefix "$TEST_PREFIX" --no-audit --no-fund @github/copilot@1.0.112
python3 tests/providers/copilot/refresh-control.py \
  --executable "$TEST_PREFIX/node_modules/.bin/copilot"
python3 tests/providers/copilot/refresh-control.py \
  --executable "$TEST_PREFIX/node_modules/.bin/copilot" --mcp-source launch
```

It creates and removes its own empty home/profile/cache/workspace, inherits no
credentials, and enables offline BYOK with a rejecting local endpoint. It sends
initialize/new and the informational `/mcp list` command, never a model question
or tool call. Exit 2 means MCP discovery was not proved; it must not trigger a
model fallback or automatic retry. The corrected 1.0.112 launch control exits 0:
the peer answers vendor `server/discover` with method-not-found before standard
MCP initialize/tools-list completes. Request injection still exits 2 without
worker startup within five seconds. Both record zero endpoint requests and zero
remaining workers. These are bounded observations, not an unsupported-provider
conclusion. This control is not in the default
suite and does not establish production-adapter history preservation. The bounded
live-turn budget and remaining authentication/discovery gates are recorded in the
[origin evidence](decisions/0127-provider-origin-refresh-evidence.md).

These controls do not send a model question, read existing user history or fabricate provider
storage. Empty-session load failure is recorded as a validation gap, not proof
that non-empty history cannot load.

The dedicated ACP transport has a separate small Qt target:

```sh
cmake -S tests/daemon/acp-isolation -B build/acp-isolation -G Ninja
cmake --build build/acp-isolation
ctest --test-dir build/acp-isolation --output-on-failure
```

It builds the production ACP engine and concrete Cursor/Copilot adapters, then
uses fake persisted sessions to check independent conversations, old-process
exit before replacement, history/epoch preservation, load errors/timeouts without
new-session fallback, and isolated worker failure. Provider runtime evidence is
separate; see [the refresh evidence record](decisions/0127-provider-origin-refresh-evidence.md).

The isolated storage/executor targets use temporary SQLite databases and no
provider accounts. They cover transaction-abort injection, byte paging across
UTF-8 boundaries, reopen, bounded 10 MiB retention, cursor gaps, short-write
coalescing, start retry, revision races, atomic terminal/outbox and wake acceptance,
quota admission/park/resume, pagination above 16 jobs, and native cleanup audit.
On macOS the executor suite starts a native supervisor and test-owned workloads;
it exercises a durable pre-launch handshake, reconnect without replay, timeout,
known detached descendants, supervisor crash, lease expiry, changed birth
identities, a pre-exec identity barrier, Stop before its commit and short-lived
commands that exit before Qt started notification. This is best-effort cleanup evidence, not proof that all possible
unobserved descendants are contained. The isolated target does not exercise SessionHost API or UI:

```sh
cmake -S tests/daemon/background-output -B build/background-output -G Ninja
cmake --build build/background-output
ctest --test-dir build/background-output --output-on-failure
```

The daemon build adds `faifocode_managed_task_host_tests` and
`faifocode_managed_task_ipc_tests` on macOS and Linux. Both use the scripted FakeCodex provider
and temporary journals; they consume no account quota. They cover independent
child sessions/output/approval, foreground Stop fencing without cancelling process
jobs, busy-owner durable enqueue without steering, and one turn for a burst of
accepted failed and completed jobs even while frequent team events are arriving.
They also verify UI-only completion, resume on failure, and authorized tail reads.
The isolated ledger and output tests check atomic batch claim and crash recovery,
plus bounded tail reads across UTF-8 boundaries and output gaps. The host
tests check the visible hold reason and its removal after Resume, that a held
notice every client has read is not written again after journal cleanup or a
restart, and the QML
test checks hold text and timing for new and older receipts. Other checks include
duplicate completion/start requests, actual IPC token authentication, owner forgery, retired-generation
local administration, complete registry pagination beyond 16 rows, an owner job
summary in `tasks.changed` and the session catalog that counts all 17 live jobs and
returns to `{live_jobs: 0}` once they end, and that a job
queued behind its root's full slots wakes its idle owner once with a notice before its
timeout (ADR 0127 §7a). The ledger and
runtime suites cover each notice's idempotence, reason and suppression once the job
moves on, and `faifocode_team_wait_tests` that a member owning a live job is not nudged,
that its `team_wait` for unrelated work still fires, and that the watchdog nudges it once
its last job ends without a wake, as after the user's Stop. The ledger
suite also injects prune failure and reopens tombstones to verify expired requests
cannot execute again after defaults change.

A successful descendant wakes its parked managed child both with free slots and with its
root's four slots occupied. One row gates the fake provider's first start reply, because
the provider logs a turn before the host has its ID: the test waits for the ID the host
observed before it injects the completion, with the original time limits. On failure it
prints the parent, leaf and child-session state; the native executor reconnect case prints
its completion and persisted receipts.

`faifocode_managed_task_continue_tests` covers `background_task_continue` (ADR 0143). It
rebuilds an older registry's child table without losing a link, refuses a continuation of a
job that is still running, that another owner holds, or whose child is gone or already has
a job, and checks that work the child starts belongs to its newest job. Through FakeCodex it
continues an ended agent job: the new job runs in the same provider thread, its request key
deduplicates, and a changed request or a start under that key is refused.
`faifocode_managed_task_spec_tests` checks the strict continue request, its own
fingerprint, and the refusal of a child whose permissions are broader than its owner's;
`faifocode_agent_background_tools_tests` that the MCP bridge lists the continue tool, and
the agent spec's `context` and `isolation`, only when the Engine's handshake accepts them.
The spec tests also check `context` and `isolation`, that a fork names no configuration, that
the spelled-out defaults keep a request's fingerprint, and the child's first-turn block.
`faifocode_managed_task_fork_tests` runs through FakeCodex: a fork is the provider's fork of
the owner's thread, named for its job and listed with `spawned_by`; a fork starts no agent job,
an owner without provider history cannot be forked, and fresh children nest two levels deep. A
clean worktree job leaves no checkout or branch, and a checkout with uncommitted or committed
work is kept and described. `faifocode_sidebar_agent_children_tests` checks the desktop side:
nesting in the sidebar, two levels at most, a team member's children under it, the fold that
follows live children and the user's choice, and filtering.
`faifocode_provider_transcript_tests` covers the "Started by" and "Continued by" notices.

```sh
cmake --build build/daemon-dev --target faifocode_managed_task_host_tests faifocode_managed_task_ipc_tests faifocode_managed_task_continue_tests faifocode_managed_task_fork_tests
ctest --test-dir build/daemon-dev -R 'faifocode_managed_task_(host|ipc|continue|fork)_tests' --output-on-failure
```

The Pro `faifocode_managed_background_e2e_tests` fixture connects the real local IPC
server and registry to the Desktop client and `AgentSessionManager`. A test-owned
native process completes through FakeCodex, and the fixture checks the Desktop
task state/output, durable owner wake, retry/deduplication, conversation switching
and offline mutation refusal. It starts no installed daemon or live provider.
On Linux this fixture requires `FAIFOCODE_RUN_LINUX_JOB_TESTS=1` in the exclusively
owned delegated guest. The native QML task-bar states and controls remain covered
separately by `faifocode_agent_tests`; protocol-peer paging and stale-response tests
remain in `faifocode_background_task_transport_tests`. The end-to-end fixture also
compares the named, timed completion between the live Desktop stream and the journal
projection. The QML notice test `backgroundTaskWakesRenderAsNotices` in
`faifocode_agent_tests` exercises legacy, long Unicode, batch and terminal notices across
themes and zoom. Set `FAIFOCODE_BACKGROUND_WAKE_CAPTURE_DIR` to save representative PNGs.

For the start grace contract, run the managed-task IPC, ledger, host and agent
background tool tests together. The IPC fixture invokes the bundled MCP bridge
over stdio and local IPC, with fake agent turns and test-owned process commands.
It checks inline success/failure, shorter test grace for queued replies, duplicate
requests, disconnect replay, user Stop, leader interrupt and the completion
policies. The Claude-sidecar exit row kills a fake sidecar while a gated process
job is running, checks that the dead turn loses its reservation before grace
expires, and verifies one wake after the gate opens. Restart cases reconstruct
the Engine host, journal, provider and
authenticated IPC server before route selection, after the background reply,
and after the inline commit. Reopening again checks wake deduplication. The ledger fixture
checks deadline arbitration, rollback and reopening the database on both sides of
route selection. For the shared host changes, also build and run the consumer tests.

Additional portable background-task builds and tests run over SSH in a task-owned
Linux workspace. Git and source edits stay on the Mac. Export tracked working-tree
source on the Mac (stage new source files there first), mirror that export with a
named one-way Mutagen session, and exclude Git metadata, builds, caches, local
authentication state and evidence. Keep remote build outputs and evidence outside
the source mirror. Flush synchronization and compare the complete file/mode/SHA256
manifest before testing; record the Mac commit and any uncommitted source hashes.
Do not edit source or perform Git writes on Linux, and do not rerun passed checks
merely to move them to the new host.

The native macOS identity/audit-token executor checks and macOS renderer-specific
Mermaid responsiveness classification require the Mac. Model-only Desktop,
Discovery and Attention checks are portable, as are runtime, storage, IPC and fake
provider checks. Select a Qt 6.11 toolchain explicitly on Linux; desktop/model
targets also require its WebView module. Missing toolchain components are a setup
blocker, not a reason to move portable work back to the Mac. Dependency preparation
must respect the same source-sync and no-remote-Git-write boundary.

The Host/IPC fixtures alone do not verify the shared UI, SDK native-background blocking or a
signed deployment bundle. On Linux, process tests require a non-root user with
a working systemd user manager, delegated cgroup v2/`nsdelegate`, `cgroup.kill`,
and permission to create isolated user/mount/PID/cgroup namespaces. Missing
capabilities reject start with `containment_unavailable`; do not lower host
policy to make the suite pass. A read-only cgroup mount alone, PGID cleanup or
same-UID delegation is not migration-containment evidence.

A test that starts a process job begins with `REQUIRE_LOCAL_JOBS()` (`LocalJobSupport.h`). It
asks the kernel and the user manager directly, not the daemon's probe: a transient user service
creates and kills a cgroup domain below its own, and a child enters the namespaces. It skips
only on a machine that lacks a capability, names that capability in the skip, and still fails
where the machine is capable and the daemon's probe is not. A check that itself breaks (no
fork, a killed child, an unexpected error) fails the test, since it says nothing about the
machine; `faifocode_local_job_support_tests` covers both. Set `FAIFOCODE_REQUIRE_LOCAL_JOBS=1`
on a machine that is set up for these jobs to turn such a skip into a failure.

Namespace setup errors keep `containment_unavailable` and exit status 125, and add
bounded `stage`/`op` fields: non-root admission, user-namespace unshare, setgroups/UID/GID
map open or write, the combined mount/PID/cgroup unshare, mount propagation, the job
mounts (`job_mounts` validate, open and mount), the locking namespace (`lock_namespace`,
`lock_*_map`, `lock_cwd`) and the namespace-init and cgroup steps. Mapping failures keep the
failing operation's errno across descriptor cleanup; a short write reports EIO and root
refusal EPERM. These labels name the failed operation, not the host policy behind it. On
Ubuntu 24.04 the user-namespace step fails with EACCES until
`kernel.apparmor_restrict_unprivileged_userns` is 0, which the Linux CI job sets.

`faifocode_linux_isolation_diagnostics_tests` is a Linux-only fault-injection unit suite. Its
test subprocesses link the actual isolation source with test-only syscall wrappers: no
namespace, mount or workload descendant is created, and setup stops at an injected fork
failure. It checks each initial failure stage, errno preservation when close overwrites
errno, and the unchanged refusal status. It needs no privileged guest and is not a
production-executor acceptance test:

```sh
ctest --test-dir build/daemon-dev -R '^faifocode_linux_isolation_diagnostics_tests$' --output-on-failure
```

The owner-Stop and concurrent-fork timeout cases retain bounded state/timing
diagnostics on failure. Set `FAIFOCODE_MANAGED_TASK_DIAGNOSTICS=1` to include those
diagnostics in a passing control too. They report lifecycle milestones, the
terminal state and cleanup result without command arguments or credentials.
The fork case keeps the exact count bytes used by the assertion (at most 64
bytes as hex), parse status and an independent boundary snapshot before that
assertion. The owner-Stop case includes bounded executor metadata flags; the
executor currently records no actual launch, root-exit or timeout timestamps,
so registry milestone times must not be treated as those execution times.
Preserve the original failing run and binary identity before a
control; a passing control alone does not classify an earlier failure. Do not
relax the assertions or deadlines to obtain a passing result.

The native short-command fixture also reports its iteration and bootstrap phase
(`directory`, `process_start`, `connect`, `ready`), elapsed time, process/socket
state and error enums, valid exit information and bounded receipt readability
before destructor cleanup. The same diagnostic opt-in includes passing iterations.
It retains the 12 iterations and existing deadlines, and logs no protocol bodies,
lease values or command arguments.

Integration acceptance at `cc914a05` ([PR #763](https://github.com/ketvietlab/faifocode/pull/763))
ran the fresh serialized Pro matrix: 242 passed, one skipped and eight failed
out of 251 suites. Failures were in ChatMermaid, DaemonLifecycle, SessionFork,
AgentMessaging, DesktopDaemonClient, ConversationAttentionDaemon,
DesktopSessionDiscovery and NativeJobExecutor; the native failure refused
`Executor::start()` in an iteration before its short-command identity assertions. TeamReply
passed 11/11 in this run, which does not resolve its historical failure recorded
in the provider refresh evidence. The original Linux matrix passed five of seven
suites; owner-Stop expected `completed` but observed `timed_out`, and concurrent
forks failed the count predicate before the cleanup assertions. Isolated and
predecessor-order controls passed. After the Mac matrix ended, one final serial
run of the two Linux cases with exact-count/boundary diagnostics also passed;
the fork sample was 71 with successful parsing, a removed boundary and verified
cleanup. These controls do not classify the original failures. The team leader
accepted this Linux validation risk for integration after independent evidence
verification; this does not accept all T-5 checks, release or packaging. The Mac
failures remain pending classification and explicit disposition. No assertion or deadline
was relaxed and no full matrix was retried. CMake-installed daemon/helper staging
passed the runtime and capability checks; the whole-tree Runtime install stopped
at the unbuilt runner target, so this is not a full packaging pass.
One subsequent native short-command case control with bootstrap diagnostics passed
all 12 iterations; each reached `ready` in 45–74 ms with a readable receipt. This
does not identify or fix the original bootstrap failure, and native controls stop
at that single run. The team leader accepted the separate native validation risk
for integration, retaining the original failure as unclassified.

One authorized serial A→B→C control then ran only the 17 originally failed rows
from the other seven suites (15 methods, seven invocations). Every requested row
passed, with no skips or unintended rows; binaries matched the original full-run
hashes, and assertions, deadlines and fixed waits were unchanged. Mermaid measured
baseline/worst/threshold values of 20/47/150 ms and 26/32/150 ms. Controls stopped
after that single sequence; they do not replace the original full-run result or
classify its failures. Cleanup sampling observed one reparented SDK helper after
Attention, followed by empty inventories after Mermaid and on a later check.
Its operation and cleanup timing were not captured, so this is not a claim that
every intermediate inventory was empty. After independent verification of the
append-only summary correction, the team leader accepted the seven-suite validation
residual for integration, including these cleanup attribution limits. Original
failures remain unclassified; this is not all-T-5, release or full-packaging acceptance.

The seven-suite summary has an append-only evidence correction: version 2
supersedes only the original blanket cleanup sentence. The original summary,
its hash, the 30-file manifest and raw samples remain unchanged. The corrected
summary explicitly retains the Attention helper observation and the later empty
samples; neither establishes closure before that fixture ended or identifies the
helper's birth, launch, request or managed-job ownership. D1 owns correlation and
closure follow-up at a future assigned verification; no new run is authorized to
reconstruct missing historical data.

#### Integration review coverage and remaining gates

The following maps T-5's six criteria to the retained evidence. Coverage is not
formal acceptance; the original full-matrix failures and their separate residual
decisions remain part of the review.

| Criterion | Direct coverage | Remaining gate or limit |
| --- | --- | --- |
| 1. Fake-provider start, UI state, one owner wake and output | `ManagedBackgroundEndToEndTest::registryEventsReachDesktopAndWakeOnlyTheirOwner`; actual socket RED → GREEN and fresh full-matrix pass; native Agent UI suite and four-provider transport checks | Model/socket and synthetic native UI coverage; no live-provider inference claim |
| 2. Crash, restart, owner lifetime, races, descendants and held wake | `ManagedTaskRuntimeTest` restart/close/commit-failure cases; `ManagedTaskHostTest` provider exit, busy/permission/Stop and nested-child cases; Linux executor daemon/supervisor death and Stop/complete race | Original Linux owner-Stop and fork-count failures remain unclassified under the leader's integration-only residual decision; formal review pending |
| 3. Wake/auth fences, complete registry and platform assurance | Ledger atomic-outbox/dedup/generation/quota/pagination cases; IPC owner/grant checks; `ManagedTaskOriginHostTest` review/delayed-origin cases; Linux real-helper boundary tests; native birth/audit-token checks | Native bootstrap original remains unclassified under its separate integration-only residual decision; seven-suite integration-only residual retains the intermediate SDK-helper attribution limits; no absolute macOS containment claim |
| 4. Build/matrix, honest limits, no quota or app replacement | Fresh Pro build and 251-suite run; offline SDK/contract/public-tree checks; Linux acceptance and CMake-installed daemon/helper staging; source/binary/hash records | Full Mac remains 242 pass / 1 skip / 8 failed suites; whole-tree Runtime install stopped at an unbuilt runner; no full packaging, release or installed-app validation |
| 5. Reviewed PR into integration and cross-lane resolution | PR #763 contains the minimal deferred IPC routing fix and socket regressions; provider/UI dependencies are merged | Formal PR approval and integration acceptance remain outstanding; evidence-only residual reviews do not substitute for that approval |
| 6. Native faults, slots and durable owner fences | Original native detached-descendant, supervisor-death, reconnect and lease-loss cases; ledger/IPC/UI attention, slot and user-only CAS/audit cases; the targeted real-native attention follow-up below carries one incident through file-backed reopen and each distinct owner-close/generation-change path | Reviewer confirmed this criterion has sufficient evidence in the agreed scope at runtime `0eba074c` / review `ce4d31d0`. The unrelated SDK-helper sample remains unattributed; no absolute native containment or full packaging claim |

Portable follow-up work uses the verified SSH/Mutagen workflow above. Mac-only
identity and renderer checks stay on macOS. This mapping authorizes no additional
control, provider invocation, toolchain change or production fix.

#### Daemon-owned cleanup

The daemon settles every job's cleanup itself (ADR 0127 §4a), so the former attention
incident suite (`faifocode_managed_attention_recovery_tests`, with its opt-in real-native
flag) is retired. Its guarantees are covered by:

- `ManagedTaskRuntimeTest::lostSupervisorOutcomeFollowsTheJobGroup` (macOS, real
  processes): the supervisor and root of a running job are SIGKILLed and the runtime is
  restarted, so recovery runs again after the restart. `group-empty` ends `interrupted`,
  `verified`, `process_group_empty`, never `executor_result_commit_failed`.
  `known-member-stopped-by-retry` leaves a member the supervisor recorded by identity;
  the retry signals it and the job ends verified, with the member gone.
  `unidentified-member` leaves a live member absent from the receipt: after the bounded
  window the job ends `interrupted` with `best_effort_complete`, one diagnostics row and a
  released slot, and the member is still alive, because the daemon signals only verified
  identities. A `setsid` survivor is deliberately not used: it leaves the job group, so an
  empty group is the correct result. A process of another user is covered at the unit level
  by the probe and `originalMayBeAlive` cases in `faifocode_native_job_executor_tests`
  (unreadable or foreign PIDs never count as proof of exit and are never signalled). Not
  covered: a member that appears after recovery's last listing; that race cannot be built
  deterministically.
- `ManagedTaskRuntimeTest::aRetiredAttentionJobEndsWhenTheRegistryOpensAndReleasesItsSlot` and
  `BackgroundTaskLedgerTest::aRecordRetiredAsNeedsAttentionEndsAsInterruptedWhenTheRegistryOpens`:
  the startup migration (state, reason, slot, suppressed completion, idempotence).
- `BackgroundTaskLedgerTest::exhaustedCleanupEndsTheJobWithDiagnosticsAndReleasesItsSlot`: the
  ledger refuses `needs_attention` as a transition and accepts the diagnostic end.
- The remote job suites (`faifocode_remote_job_*`, `faifocode_remote_jobs_*`,
  `faifocode_managed_task_remote_jobs_tests`) check that a runner that stays away, is removed
  or reports no cleanup confirmation ends the job without a user, and that the retired
  command answers as unsupported.
- `AgentWorkspaceViewTest::managedTaskNeverShowsCleanupToTheUser`: no warning, banner,
  dialog, button or assurance line in the task bar, and a legacy record reads as an ended task.
- `tests/daemon/background-task-contract.test.mjs` and its fixture carry the new contract.

`faifocode_linux_probe_wait_tests` covers the containment probe's bounded wait for an
emptied boundary without a cgroup: `populated 1` then `0` succeeds; still populated
at the deadline fails exactly there, checked on a fake clock that records every sleep; an
unreadable or unclear `cgroup.events` fails at once; a launcher that was not placed,
exited nonzero or was killed fails without waiting.

#### Background job runtime verification record

On 2026-11-16, the T-2 runtime checkpoint passed the following checks without
provider accounts or changes to an installed application:

| Check | Environment | Result |
| --- | --- | --- |
| Host, IPC, native executor and runtime CTest suites after review fixes | macOS arm64, Qt 6.11.2 | 4/4, 61.51 s |
| Production-helper executor, Host, IPC, output, ledger and spec CTest suites after review fixes | Ubuntu 24.04 arm64, kernel 6.8, systemd 255, Qt 6.11.0 | 6/6, 114.37 s; no skipped executor cases |
| Runtime-component install into a separate prefix | Same Linux reference guest | Install succeeded; staged daemon `--check-runtime` succeeded with loader/plugin environment overrides removed |
| Staged executor capability probe in a delegated user unit | Same Linux reference guest | `available=true` |
| Contract fixtures and public-tree hygiene | macOS host | 9/9 Node tests and 4/4 Python tests |

The Linux helper suite verifies inherited environment plus explicit delta/removal,
durable start retry and output, migration attempts, detached descendants, timeout
during active forks, Stop/complete races, supervisor SIGKILL, daemon lease expiry
and journal reopen without command replay. Host/IPC fixtures use scripted providers
and exercise approval, busy/Stop fences, provider exit, descendant cancellation and
owner/grant checks. The separate T-7 primitive probes are not counted as these
runtime results. Only the disposable guest had the documented namespace-policy
bootstrap; the acceptance script and product installer do not apply it.

An earlier full Linux run failed the Host assertion that a managed permission
remained pending. The focused case subsequently passed (2.59 s), as did the full
matrix above. Its cause was not established. The test now checks and prints the
start reply before checking approval so an admission rejection can be distinguished
from an approval-lifetime failure. Earlier failure logs are retained locally for
review; the green rerun does not erase that observation.

During regression development the Qt-based fake bus listener aborted in Qt
Network's incoming-socket path. A GDB backtrace was retained; the fixture now
uses an independent POSIX listener instead. The focused stalled-manager test
passed (8.44 s), followed by the complete Linux matrix and staging checks above.
This change does not attribute or fix a general Qt Network defect.

This record does not verify SDK native-background blocking, shared desktop UI,
cross-provider live inference, Linux amd64, signed macOS distribution or an
installed service. Those remain separate provider/UI/release acceptance checks.

The accepted provider-neutral contract is [ADR 0127](decisions/0127-daemon-background-tasks.md).
Run its design-fixture check without a build or provider account:

```sh
node --test tests/daemon/background-task-contract.test.mjs
```

This validates the behavioral contract and required fault-matrix inventory in
`tests/daemon/fixtures/background-tasks-v1.json`; it does **not** test a running
registry, executor containment, SDK background blocking or completion delivery.
The ADR names those separate implementation gates. Existing tests below remain
legacy-behavior evidence during migration.

The opt-in Linux daemon-user environment and containment probes are documented
in [the Linux evidence record](decisions/0127-linux-containment-evidence.md).
They run synthetic workers in an exclusively owned disposable guest, including
expected escape controls. They are not part of the default suite and do not
establish production registry/executor acceptance.

`node --test tests/daemon/claude-sidecar/background-tasks.test.mjs` runs a legacy
fake SDK that deliberately ignores the native-disable options and reports an
existing background shell, solely to verify drain compatibility. The turn must complete while the
query stays open, the next user turn must reuse that query, stopping a turn must
leave the task running, and `task/stop` must end with the agent's own reply turn
before the query closes. `apps/daemon/providers/claude-sidecar/test/tasks.test.mjs`
covers the `tasks.changed` snapshot: level replacement, ambient and foreground
filtering, progress throttling and orphaning.

`faifocode_daemon_claude_adapter_tests` (`reportsAndControlsBackgroundTasksAcrossRestarts`)
checks the daemon side with a fake sidecar: malformed rows are dropped, `session.list`
carries `background_tasks`, `session.task.output` returns at most the last 8 KiB,
unlisted and ended tasks are rejected without reaching the provider, and a restarted
daemon reports a task that was running as stopped with reason `worker_restart`.
`faifocode_agent_tests` (`backgroundTaskBar`) covers the desktop bar: confirmation
before Stop, the output pane opening under its own task's card, ignoring answers for
another task, a refresh keeping the shown tail, the pane closing when its task leaves
the report and a worktree switch clearing the bar. `managedTaskHeaderTracksStatus`
checks that, with nothing running, the header names how the newest task (by creation
time) ended, and that its label sits one pixel under the conversation's body text.

## Desktop transcript Atlas alignment verification

Validated with synthetic fixtures, without provider calls or replacing the running app:

- `faifocode_agent_tests`: focused history/live normalization, renderer, command details,
  copy, grouping, paging and anchor tests passed. `transcriptAtlasLayout` captures the
  native fixture when `FAIFOCODE_ATLAS_TRANSCRIPT_CAPTURE` is set; Cocoa capture passed.
- `faifocode_agent_viewport_tests`: 29 passed, including collapsed file groups, mixed
  image heights, warm conversation switches, streaming and historical reader anchors.
- `faifocode_agent_streaming_tests`: 12 passed; three opt-in performance benchmarks skipped.
- `faifocode_provider_transcript_tests`: 9 passed, including hiding commentary deltas
  when their settled item identifies the commentary phase.
- Row geometry, row measurement, window model and activity-group CTest targets passed.
- Desktop target built successfully; `git diff --check` passed. No installed bundle
  or live daemon was replaced. Real-history load benchmarks remain unmeasured.

The group IPC/UI fixture uses a temporary socket, token and journal with an
unavailable provider executable. To capture its rendered expanded group at
1100 and 520 px, set `FAIFOCODE_GROUP_CAPTURE_PREFIX` to a writable artifact prefix
and run `faifocode_desktop_activity_groups_tests` in a native graphical session.
It does not attach to the user's daemon or run a model turn.

`faifocode_daemon_client_upgrade_policy_tests` uses an authenticated loopback IPC
fixture to check older, matching, newer and incompatible daemon versions. Its
expectations follow `FAIFOCODE_AUTO_UPGRADE_DAEMON`; it never attaches to the user's
running daemon.

### Remote peer transport verification

Build `faifocode_daemon_peer_transport_tests`, `faifocode_daemon_push_signal_tests`, `faifocode_daemon_relay_peer_link_tests`, `faifocode_peer_link_tests`, `faifocode_peer_link_ice_failure_tests`, `faifocode_daemon_relay_wakeups_tests`, `faifocode_daemon_cloud_privacy_tests`, `faifocode_cloud_trust_lifecycle_tests`, `faifocode_sender_key_cache_tests` and `faifocode_daemon_context_relay_tests` in a Release headless tree. The peer suite uses a real loopback peer connection with signed session descriptions, in-memory credentials, temporary SQLite and a fake provider that is never started. It covers transfer caps, order and expiry, strict send priority, grants, revocation, supersede and epochs, subscriptions, cloud-safe encryption and the same command retried over both command paths. No user daemon or provider account is accessed.

`faifocode_daemon_push_signal_tests` covers the content-free notices without a network. `faifocode_daemon_relay_peer_link_tests` needs no network: the frame envelope, the 4 KiB client and 64 KiB host caps, page trimming, `gap` on a full live queue and for an oversized event, `session.reset`, links closed by refused frames, drops, socket loss and revocation, expiry 10 minutes after the last `subscribe` on a test clock with `gap` for each subscription first, and a frame within 64 KiB whose envelope is not. `faifocode_daemon_peer_transport_tests` also checks, with real pins, that a listed but unpinned device gets no link, and that replacing the pin, a device list with another key version and the client's revoke path each close the link before any refresh. Physical devices and fallback paths need a separately configured local test stack.

`faifocode_peer_link_tests` links only `faifocode_peer_link`: an offerer against an answerer over loopback carries frames on all three channels both ways, a transfer of exactly 8 MiB both ways and a refused 8 MiB + 1 transfer; a wrong expected fingerprint refuses the answer, and a rewritten answer fingerprint fails the handshake, with no frame either way; closing or destroying a link while negotiating or mid-transfer is safe. It also forces the three races `cmake/patches` fixes in libdatachannel: the DTLS MTU order, a stale OpenSSL error on the reading thread, and an answer applied while DTLS connects. It holds library threads through an appender on libdatachannel's logger, at log lines of the library and one the patch adds. It holds 1,500 IPv4 UDP ports and checks that no link's ICE socket takes one of them (`cmake/patches/libjuice-dual-stack-port.patch`: macOS lets a dual-stack socket share such a port, and it then hears nothing over IPv4). It also floods a receiver whose Qt thread is busy, which must slow the sender without closing the link, never holds more than 64 messages for that thread, also for what arrived before the thread took the channels, and opens a new link while others are full, with the library's thread pool at its minimum of two. On macOS, also run it under `MallocStackLogging=1 leaks --atExit --` after changing link lifetimes. `faifocode_peer_link_ice_failure_tests` offers to an address that answers nothing, waits for ICE to give up (about 40 seconds) and checks that the link keeps `ice_failed` as its reason for the log.

`faifocode_sctp_retransmission_tests` links only usrsctp: two associations in one process over packets the test carries itself, with timers fired by hand. It fires the retransmission timer while a message is leaving, loses what is in flight and expects the data to be sent again (`cmake/patches/usrsctp-send-timer-count.patch`). Build it together with the peer link tests after changing either patch or a pinned WebRTC dependency.

`faifocode_cloud_trust_lifecycle_tests` holds native fake HTTP replies across sign-out and re-enrollment (including the same machine/workspace), and independently changes each scope identifier. Device sign-in interleavings also hold enrollment, start approval, finish enrollment with the same identity and release the old claim or approval reply; pending sign-in must clear without restoring pins or issuing another approval request. The same interleaving is checked when storage fails after resetting pins. It verifies that stale replies cannot write pins or wrapped keys, issue follow-up uploads, refresh a new enrollment's pending peer, or complete pairing/revocation. It also checks that legitimate restored-enrollment migration works for distribution and sender-key fallback, while initialized empty pins and missing enrollment do not permit adoption. The standalone Release lane exposes the same suite as `r03_cloud_trust_lifecycle_tests`; it uses in-memory credentials, generated synthetic keys, a temporary journal and no provider turns.

`faifocode_sender_key_cache_tests` (standalone: `r03_sender_key_cache_tests`) warms the cache before sign-out and same-workspace enrollment, verifies denial until a new local pairing approval, and checks authorized reuse without another HTTP request. It rechecks removed/replaced pins and scope, sign-in/cancellation, enrollment, device/machine revocation, and held key replies across those transitions, including revoke/re-pair with identical keys. The command regression separately delivers a signed, encrypted `session.rename` through the command execution path: the journal stays unchanged before re-pairing and changes after it. This is native command-path coverage with a fake transport, not a physical-device or hosted-service end-to-end test. Run it alongside the T-4 trust-lifecycle suite; all credentials are synthetic and no provider is started.

## OS credential storage

Run `faifocode_daemon_credential_store_tests`, `faifocode_credential_keychain_tests`
(macOS), and `faifocode_credential_secret_service_tests` (Qt DBus and `dbus-daemon`
required). The focused standalone build is:

```sh
cmake -S tests/daemon/credential-store -B build/credential-store -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/credential-store
QT_QPA_PLATFORM=offscreen ctest --test-dir build/credential-store --output-on-failure
```

Keychain tests create and delete only a disposable keychain with synthetic values;
a second executable must be denied without prompting. Secret Service tests start
and stop their own private Unix bus and fake service; they never use the user's
session service. They verify missing/locked/denied stores, prompt dismissal and retry.
Migration tests preserve unsafe/corrupt sources, verify writes before cleanup, retry
after write/read-back failure, reject conflicting backups and preserve atomic removal.
Production storage refuses access in ordinary QStandardPaths test mode; fixtures
explicitly inject their backend. Also run the cloud trust-lifecycle, sender-cache,
remote-control client/projection/backend and peer transport host phase 3 suites for account
and sign-out interactions. No provider quota or real user credentials are used.
Desktop session discovery links the same in-memory credential fixture and resets
it before each case so its synthetic daemon identity never accesses an OS store.
Tests that start a daemon subprocess use `faifocode_fixture_daemon`: the production
entry point linked with a test-only persistent credential backend. Its synthetic
records live beneath the explicitly supplied temporary `FAIFOCODE_DAEMON_DATA_DIR`,
so restart/fingerprint checks work without accessing a native OS store. The fixture
is neither installed nor bundled, and production has no environment switch to
enable this backend. A data-directory override alone does not isolate native
credential namespaces and must not be used as that isolation boundary.

`faifocode_credential_batch_tests` links the production record codec and lock with a
counting, synthetic backend. Its standalone equivalent is
`r03_credential_batch_tests` in `tests/daemon/cloud-privacy`. It checks bounded
fetches for heartbeat metadata, distribution, pairing and command-key lookup as
session counts increase; cold keys and wraps commit once. It also covers aborted
batches, unavailable reads/writes, metadata-cache rollback, current pins, competing
store instances, and a child process denied by the held lock. Distribution sends a key
the relay accepted again only after the resend interval, and keys beyond one append go
with the next heartbeat. Subsequent operations
must observe committed mutations. Run it with the credential-store, cloud-privacy,
trust-lifecycle, sender-cache and remote-control suites. For shared headers and CMake
changes, build and run the consumer tests as well.

For an optional synthetic performance run, set `FAIFOCODE_CREDENTIAL_MEASURE=1` only
on this target. It emits counts and raw timings for 2,000/8,000/20,000 accounts,
100 active sessions and a two-millisecond fake backend delay. Retained padding
values are 420 bytes; seeded wraps exercise the cached path, not cryptographic
throughput. A queued `session.interrupt` against a loaded idle session must return
`turn_not_running`; its dispatch time observes event-loop delay, not cancellation
of an active provider turn or IPC end-to-end latency. These are synthetic backend
fetches, not measured native OS calls. Record native-store measurements separately,
including dataset, sample count, environment and cleanup; label any extrapolation
explicitly. Keep raw security-audit evidence outside the public tree.

The normal test configuration warns if the optional Secret Service fixture tools
are unavailable on the build host; do not claim that coverage in that case. Fake
D-Bus tests on macOS do not verify a Linux keyring's ACLs, backup or desktop prompts.
Native signed upgrades and platform packaging remain separate acceptance checks.

## Conversation deletion and next-turn defaults

Repository removal also runs `faifocode_headless_daemon_tests` (preview versus
apply, clean/dirty/ignored/unpushed worktrees, active team/turn/job, partial
failure and retry, restart and restore by opening or creating a conversation,
a repository whose folder is gone or is a link to a missing disk,
a folder outside Git with a team and checkouts of its own, which stay, and one with a damaged
`.git`, which is refused,
a missing folder whose team moved to another repository,
a team's repository removed while the team is listed elsewhere, which keeps every member and
the worktrees they use, a team placed in a linked worktree, which goes with its main checkout,
a plan refused when another team took the place of the confirmed one,
and responsiveness while Git is blocked, including previewing and removing another
repository), `faifocode_team_storage_tests` (the existing worktree cleanup path and the
combined worktree checks), and
`faifocode_team_sidebar_window_tests` (menu, confirmation details, destructive
button, Cancel focus, removal and reopening; a removed repository, a deleted team and
deleted conversations leaving the sidebar before the engine answers and returning when it
refuses, each in a This Mac window and in a Linux machine's; a machine's team whose
placement folder is gone, listed where its daemon says; no removal, in either window, when
the daemon would delete another team than the one shown, or when it does not name its teams
and its plan deletes a conversation, team or worktree; a member's row staying under its team when the
repository of its own conversation is removed; a
removal confirmed while This Mac's engine is away, refused when the plan changed by then, and one
confirmed while a Linux machine is away, never sent even when its plan still holds; it also
checks that selecting a team member whose task runs in another repository's checkout adds no group for
that repository). `faifocode_sidebar_repository_order_tests` covers how repositories
of one name are told apart, how a missing folder is marked, and that a team whose
placement folder is gone is listed in the repository it works in;
`faifocode_daemon_worktree_context_tests` and `faifocode_team_remote_tests` cover the same
rule in session listings and for paired devices. The repository fixtures
use a temporary Git remote and a fake provider. The desktop-shell wiring runs
the desktop-shell tests.

`faifocode_provider_deletion_tests` uses fake providers and temporary journals to
check historical-provider cleanup, shared references, restart retry and unsupported
provider rejection. `faifocode_desktop_daemon_client_tests` covers deletion reaching
another attached Desktop client and that deletions arriving together rebuild the lists
once. The standalone Release cloud-privacy lane checks
heartbeat deletion receipts and retry; the FaifoCode deployment owns hosted service tombstone,
workspace/generation isolation and encrypted-history redaction tests.

The standalone `tests/daemon/cloud-privacy` and `tests/daemon/characterization`
projects take the daemon's sources from `apps/daemon/sources.cmake` (the journal's
`src/storage` sources for characterization), so a split of those sources reaches them
without a hand-kept list. New include paths, dependencies or platform libraries still
have to be added to each lane. They apply `faifocode_enable_warnings`, as do the
in-tree test targets, including `faifocode_atlas_tunnel_fixture`.
`r03_characterization` needs `R03_FIXTURES` to name a materialized v3 workload
directory. Without it, `initTestCase` fails.

`faifocode_agent_shell_tests` checks the Delete conversation card against the mock
(`deleteCardOffersArchiveInstead`): its title, the mock's copy, no worktree choices
when there is nothing to remove, and Archive instead, which archives and never
deletes. `FAIFOCODE_DIALOG_CAPTURE_DIR=<dir>` saves `<dialog>-{light,dark}.png` for
the Delete, Rename and worktree cards (#422), to compare with
`FaifoCodeMock --open=rename` and `--open=delete`.

`faifocode_context_harness_tests` checks active/attaching turns retain submitted
settings. Model-picker and iOS model-apply tests check that future defaults remain
writable. No provider-account or quota-consuming test is required for these fixes.

### Paired Claude usage

`faifocode_daemon_claude_adapter_tests::remoteAccountUsageIsReadOnlyAndSessionFenced`
checks the optional effective configuration report, unknown generation rejection, no key
mutation through a reporting payload, and no organization report in session history.
The separate analytics service tests cover report pagination, cents conversion, cached reads,
credential rotation and sanitized provider failures with fake networking. No inference calls.

### Usage retention backlog regression

`JournalUsageRetentionTest::rawBacklogUsesTurnLookup` creates 300,000 synthetic raw
rows in a later turn, then measures a 128-row idle pass over older replay turns.
It checks a covering ACK lookup on all three `events_turn` keys, preserves the
raw backlog, and covers both fresh and pre-existing journals missing the index.
The plan assertion is deterministic; a one-second timing ceiling has generous
runner headroom. No live journal or provider is used. Reproduce Release timings:

```sh
cmake --preset daemon-release -DFAIFOCODE_BUILD_TESTS=ON
cmake --build build/daemon-release --target faifocode_daemon_usage_retention_tests
benchmarks/run-usage-retention.sh > /tmp/usage-retention-results.txt
```

The script records hardware and three runs. Timings exclude fixture creation and
the one-time index build on journal open; they are not a multi-GB startup benchmark.

Command-output retention shares `faifocode_daemon_usage_retention_tests`. It runs
the eligibility matrix for both usage and command output, verifies UTF-8 head/tail
boundaries, explicit receipt notices after the 40-line cap, unchanged item metadata
and other replay rows, stale continuation fencing, idempotence, byte-budget resume
and atomic rollback of payload updates. Synthetic payloads are paged through the
real replay byte limit rather than assuming one page contains the entire journal.

`benchmarks/run-usage-retention.sh` also reports a warm command-retention pass on
230,000-byte outputs after a forced rollback, with fixture creation excluded.
This is a bounded-batch measurement, not a latency guarantee for arbitrary journals.

`faifocode_daemon_detail_compactor_tests` exercises the command/tool/reasoning
payload policy: aggregate UTF-8 text limits, media/resource/error/argument and
structured-field preservation, nonterminal/unknown/small shapes, reasoning summary
preservation, missing summaries and idempotence. The journal retention suite also
checks MCP/dynamic/reasoning against actual old/new, active and unacknowledged turns.

The retention benchmark script also prints elapsed time for eight bounded replay
passes on synthetic eligible MCP, dynamic-tool and reasoning fixtures (fixture setup
excluded). Qt transcript tests check the visible and accessible `Text trimmed` title
on ordinary MCP, browser and dynamic-tool rows. This does not replace native VoiceOver
or installed-device verification.

File-diff retention (ADR 0040) adds transformer cases for add/delete/update/rename,
unknown formats, full original statistics, UTF-8 excerpts, idempotence and invalid
stored counts. The journal guard matrix and Release benchmark include file changes.
Qt transcript tests assert the original counts, rename identity, and visible and
accessible `Diff trimmed` label in normal and compact single-file rows. For the shared
statistics header, build and run the consumer tests in addition to the
focused daemon and render cases. Native VoiceOver, Windows and live multi-GB journals
remain separate acceptance work.

Adjacent-start retention (ADR 0041) extends the journal guard matrix and adds
`faifocode_desktop_start_retention_tests`. The latter compares actual desktop
projection content/order, activity group identity, replay/page agreement and stale
continuation rejection for adjacent versus interleaved tool lifecycles. It uses
synthetic temporary journals and no provider processes.

`faifocode_daemon_retention_policy_tests` verifies strict policy parsing, defaults,
revision-fenced persistence/reopen/rollback, actual configured retention, malformed
policy fail-closed behavior and local-only API/cache boundaries. ADR 0085 adds
TEXT/BLOB stored JSON boundary cases for both policies (4095/4096 accepted,
4097/1 MiB rejected), preserving row bytes/revision/history across reopen and
repair/retry. Run this target plus `faifocode_daemon_size_policy_tests`,
`faifocode_daemon_usage_retention_tests` and `faifocode_daemon_journal_space_tests`
in Release for stored-policy reader changes. The agent-token
IPC test also rejects both retention operations. For changes to the shared journal or
host headers, build and run the consumer tests. No provider quota is consumed.

### Tool-argument retention (#128)

Run `faifocode_daemon_detail_compactor_tests`, `faifocode_daemon_usage_retention_tests`
and `faifocode_agent_tests` after changing argument excerpts. Fixtures cover UTF-8
object/array/string prefixes, previous text-marker upgrades, unknown-marker and
active-item preservation, latest-turn/ACK/question guards, idempotence, and visible
normal/browser labels with accessible names. `benchmarks/run-usage-retention.sh`
includes fresh and prior-marker argument passes alongside the raw-backlog lookup.
No live provider or installed journal is used.

### Structured tool-result retention (#128)

Run `faifocode_daemon_detail_compactor_tests`, `faifocode_daemon_usage_retention_tests`
and `faifocode_agent_tests`. Fixtures cover explicit/sanitized UTF-8 object/array
excerpts, shared text budget, error/resource/depth preservation, idempotence, both
known-marker upgrades, the existing turn-guard matrix and rendered trim notices.
Use `structuredRetentionUsesTurnGuards` in the Release journal test for timing.
No installed journal or live provider is used.

### Opt-in multi-GB vacuum acceptance (#128)

After a Release build of `faifocode_daemon_journal_space_tests`, run
`benchmarks/run-journal-scale.sh <build-directory>`. This explicitly allocates an
isolated 9 GiB random-payload SQLite fixture under the build directory, deletes
5.5 GiB of payloads without vacuuming, then exercises the production migration.
It requires at least 24 GiB free at start and preserves 8 GiB while seeding.
The temporary directory is removed on exit and explicitly checked after success.

The gate requires a source file above 9 GB and a migrated file below 4 GB, identical
SHA-256 over every retained row ID and payload byte, all 3,584 rows, an `ok`
integrity check, incremental-vacuum mode, no free pages or leftover copy, and an
idempotent second migration. Logs record bytes and elapsed migration time. The
normal suite skips this disk-intensive case. It never opens an installed journal.
This verifies large-file free-page migration, not retention policy/size-pressure
acceptance or the result on a real user's 9 GB journal.

### Journal file and low-disk measurements (#128)

The journal-space suite compares actual file/sidecar lengths and verifies unchanged
files, a timestamp, path-free output and non-file-journal rejection. Retention API
tests cover additive metrics with existing save/cache/privacy behavior. Storage-page
tests cover the below/equal/above 5 GB boundary, missing/malformed metrics, accessible
warning text, recovery after reload and narrow layouts. Build and run the consumer tests
for the shared journal header change; no real journal or provider is used.

### Size-pressure backend (#128)

`faifocode_daemon_size_policy_tests` covers strict policy/CAS/reopen/failure handling,
local API privacy/cache boundaries and pressure ordering. Its isolated 1.02 GB
zero-payload database lives under the test binary directory, requires 4 GiB free
and is removed by QTemporaryDir; insufficient space skips that one case. It checks
Forever/off, running/unacknowledged/question/latest-twenty guards, complete expired
sweeps before recent detail, and existing free-page priority. Agent-token denial
and disconnected-request tests include both storage API families. For shared headers,
build and run the consumer tests. No installed journal or live provider is used.

### Storage options, Compact now, breakdown and export (#128, ADR 0108)

`faifocode_daemon_storage_jobs_tests` covers the revisioned storage options (kept apart
from the detail and size policies, local-owner only), the warning and its option,
Compact now clearing an over-limit journal, Compact now waiting for a running turn,
the breakdown measured off the event loop, and export writing one owner-only file per
conversation. Run it with `faifocode_daemon_usage_retention_tests` (generated-image
option), `faifocode_daemon_size_policy_tests`, `faifocode_daemon_lifecycle_tests`
(archive period), `faifocode_settings_storage_page_tests`, `faifocode_workspace_tests`
(sidebar banner) and `faifocode_desktop_daemon_client_tests`. No provider is started.

The real-size check is opt-in. Copy the installed journal with SQLite's backup API (never
copy the live WAL files, and never start the full daemon on the copy, because its cloud
client would connect as the same device), then run:

```sh
python3 -c 'import sqlite3,sys; s=sqlite3.connect(f"file:{sys.argv[1]}?mode=ro",uri=True); d=sqlite3.connect(sys.argv[2]); s.backup(d)' \
  "<journal.sqlite3>" "$HOME/FaifoCode-journal-size-check/journal.sqlite3"
FAIFOCODE_JOURNAL_SIZE_CHECK="$HOME/FaifoCode-journal-size-check/journal.sqlite3" \
  QTEST_FUNCTION_TIMEOUT=3600000 QT_QPA_PLATFORM=offscreen ./faifocode_daemon_storage_jobs_tests journalCopyShrinksOnFirstCompaction
```

It migrates the copy to incremental vacuum, runs Compact now twice and requires the file
under 4 GB and under its limit. Delete the copy afterwards; it holds real transcripts.

The usage-retention suite also exercises bounded large-tool manifests: real
fragment storage, the shared byte budget, latest-twenty and ACK/session guards,
corrupt/oversize chunks, identity/digest mismatches, unknown manifests, shared
references, stale snapshot fencing and rollback at blob deletion/projection
revision. These synthetic fixtures do not validate image preview conversion or
retention of payloads above 1 MiB (ADR 0047).

The large-payload GC regression also reopens a journal missing the transfer
expression index with 300,000 retained same-item updates. It verifies index
creation, correlated production-predicate query-plan selection with bound parameters,
25 exact GC lookups and retained-row preservation;
timings separate startup index construction from the idle pass.

The ADR 0058 `DaemonProtocolTest::appendRequiresEveryDurableWrite` fixture injects
ignored mandatory row writes and deferred-constraint commit failures for ordinary
and chunked appends. It verifies unchanged delivery/replay/projection state,
transaction release, repair/retry and reopen. Run the protocol target plus affected
activity, retention, compaction, lifecycle, worktree/fork and cloud privacy targets.
It does not exercise a live journal or spend provider quota.

ADR 0059 `DaemonProtocolTest::appendPreservesUnsupportedCounters` covers integer
storage/type guards, overflow refusal for normal/chunked appends, positive boundary
controls, unchanged history/counters after refusal, transaction release and
repair/retry/reopen. Use temporary journals and the affected backend matrix.

ADR 0060 `SessionForkTest` injects ignored copies/timestamp and commit failures,
verifies rollback of source/destination/context/catalog state, then retry/reopen
and exact copied values. Empty history and existing/self/deleted destinations have
separate controls. A gated fake Codex fork response exercises a destination claimed
by another start command while the provider call is pending. Run the fork target
and affected protocol/activity/transcript/lifecycle/worktree/retention targets.

ADR 0061 `SessionForkTest::journalForkPreservesUnsupportedSourceCounters` covers
negative, fractional, TEXT and BLOB cursor/turn values. It checks exact source
preservation, no destination, released transaction, fixture repair, retry and
reopen. Run the combined fork suite and its affected backend matrix.

## Atlas result receipts

The Agent Workspace target covers explicit Markdown link extraction (including
code/raw-HTML exclusions), completed-only receipts, long-message chunk placement,
actual QML actions and conversation/worktree/deletion fences. `AtlasTest` checks
manifest limits, metadata and canonical-root/symlink isolation. `AtlasWorkspaceTest`
checks real manifest metadata and the existing builder action without invoking a
provider. Browser launch remains the managed viewer's existing integration path;
these tests do not start a browser or validate the Atlas screens themselves.

### Failed journal reuse (ADR 0086)

`DaemonProtocolTest::startupCommitFailurePreservesErrorAndReleasesTransaction`
covers policy-read, policy-write and session-write attempts after turn/replay/
activity commit failures, plus the original no-operation controls. The failed
object stays closed, a separate writer can repair, and a fresh journal reopens
without retained-row changes. `failedAgentSchemaCannotBeUsedUntilReopened`
covers the final agent-schema stage and conversation-number ownership recovery.
Run the protocol, activity-groups, agent-messaging, retention-policy, journal-space
and headless-daemon targets in Release. This does not establish full startup
atomicity, disk-full/crash or multi-GB/platform acceptance. Synthetic journals only.

The ADR 0091 catalog regressions also cover deletion inserted behind the cursor,
revision rollback, retention/update invalidation, reopen with an old token,
malformed revision admission, three-retry exhaustion, discovery paging and
`faifoctl sessions` emitting a complete 30k-tombstone JSON object. The latter
uses a fixture daemon, not an installed service or provider. A legacy catalog
above 960 KiB verifies the actual serialized IPC envelope still fits 1 MiB.

### Compacted image previews (#128, ADR 0101)

Run `faifocode_daemon_detail_compactor_tests` and `faifocode_daemon_usage_retention_tests`.
`generatedImageKeepsAPreview` covers bare base64 and `data:` URL pixels, the
`image-preview-v1` marker and idempotence. `generatedImageWithoutAPreviewKeepsItsCaption`
covers the caption-only fallback and that malformed base64 never reaches the encoder.
`toolResultImagesKeepUpToFourPreviews` covers four previews per call, later images and
input images as placeholders, the `previews` count and idempotence.
`toolResultImagesKeepAPreview` runs a real `SessionHost` over tool results with a
translucent 900×1200 PNG (one decoding item per pass, 512 px references after the sweep).
`generatedImagesKeepAPreview` runs a real `SessionHost` on a journal seeded with a
1024×768 PNG. It expects one preview after the first pass (one decode per pass) and a
512 px JPEG media reference on each eligible turn after the sweep. No
installed journal or live provider is used.

## Desktop update QA isolation

A desktop QA launch must isolate native settings before any application code reads
or writes them. On macOS, changing `HOME` and `CFFIXED_USER_HOME` alone is insufficient:
QSettings NativeFormat can still use the logged-in user's preferences via cfprefsd.
For a QA session that does not exercise Sparkle itself, launch a disposable app
bundle directly with `FAIFOCODE_QA_SETTINGS_DIR` pointing to an absolute scratch
directory:

```sh
qa_home="$(mktemp -d)"
HOME="$qa_home" CFFIXED_USER_HOME="$qa_home" \
  FAIFOCODE_QA_SETTINGS_DIR="$qa_home/settings" FAIFOCODE_DISABLE_DAEMON_AUTOSTART=1 \
  "$qa_bundle/Contents/MacOS/FaifoCode"
```

Desktop routes default QSettings to INI files under the directory's `user` and
`system` subdirectories, including organization-level fallbacks. It exits with a
startup error on stderr if the requested location is unusable. The QA directory
takes precedence over `FAIFOCODE_PROFILE_DIR`. The updater is disabled for the
production bundle identifier and when the identifier is missing. To test Sparkle,
give the disposable bundles a unique QA bundle identifier shared by both versions
and keep `FAIFOCODE_QA_SETTINGS_DIR` set. Sparkle then uses the disposable bundle's
preferences. Use a dedicated daemon if the scenario needs one. Record only key
namespaces and counts in public evidence. Keep any comparison evidence outside
the repository.

The regression for audit finding M5 is `faifocode_qa_settings_isolation_tests`.
It checks that the default settings use INI before writing, verifies isolation
from ordinary INI fallbacks, and exercises startup rejection and the disabled
updater. On macOS, it intercepts Qt's native key lookup and verifies that the
isolated settings perform no native lookups. The test writes settings only to
scratch INI files. Run it with a Sparkle-enabled build to cover the macOS
updater selection:

```sh
cmake --build build/dev --target faifocode_qa_settings_isolation_tests
ctest --preset dev -R '^faifocode_qa_settings_isolation_tests$' --output-on-failure
```

Use a throwaway EdDSA key, loopback-only feed and fake providers. Verify the complete
bundle's destination before install/relaunch; it must be disposable and outside the
normal installed app. Check the QA settings file for expected key names after each
session, and stop if evidence indicates writes outside isolation. A running real app
can change its own preferences, so timestamps alone cannot attribute a write to QA.
Do not open real workspaces or consume provider quota for update tests.

The compiled-feed delegate harness in `tests/updates` uses a unique test bundle
identifier, starts no updater/network operation and restores only its own test domain.
It verifies that restored staging and HTTP defaults cannot override the compiled feed.
Set `SPARKLE_SDK_DIR` to the unpacked pinned SDK and `QT_ROOT` to the Qt prefix,
then build and run the harness.

```sh
cmake -S tests/updates -B build/updater-policy -G Ninja \
  -DCMAKE_PREFIX_PATH="$QT_ROOT" -DFAIFOCODE_SPARKLE_DIR="$SPARKLE_SDK_DIR"
cmake --build build/updater-policy --target faifocode_updater_feed_policy_tests
ctest --test-dir build/updater-policy -R '^faifocode_updater_(feed_policy|architecture)_tests$' --output-on-failure
```

The compiled-feed test sets `QT_QPA_PLATFORM=offscreen`. The architecture
test uses a disposable bundle and real Sparkle information checks over
loopback. It expects an offer for the matching architecture and no offer for
mismatched or missing metadata, with a diagnostic for each refusal. Production
bundle installation and owner-run manual UI acceptance remain separate checks.

The opt-in `tests/updates/sparkle_loopback_qa.py` runner exercises the real updater in
a staged Desktop bundle. Build the test-only trigger against the pinned SDK.

```sh
clang++ -std=c++20 -fobjc-arc -dynamiclib -F "$SPARKLE_SDK_DIR" \
  -framework Sparkle -framework Foundation -Wl,-rpath,@executable_path/../Frameworks \
  tests/updates/SparkleQaTrigger.mm -o "$qa_scratch/SparkleQaTrigger.dylib"
```

The trigger accepts only a disposable bundle with a `dev.faifocode.audit.*`
identifier and a loopback HTTP `SUFeedURL`. It requests a background check and
records Sparkle's cycle and error codes. Sparkle may install a downloaded
update when the app exits, so both the launch and candidate bundles must be
disposable. The trigger leaves relaunch to the operator.

Stage the full Runtime bundle with a loopback-only daemon control URL. Set the
QA bundle identifier and feed in a fresh scratch copy, then ad-hoc sign it.
Supply a ZIP and its signature, signed with a throwaway EdDSA key. For an
appcast that must be signed, pass the pinned `sign_update` tool and the scratch
private key using `--sign-update` and `--signing-key`. Use `--interrupt` to close
archive responses after 64 KiB. Add `--retry` to let the next request complete
and record whether it requested a byte range. Pass `--ctl` and `--fake-codex`
(the `hang` case from `tests/daemon/FakeCodex.h`) to verify that a separate daemon
reports an active fake turn before and after the update cycle. The runner
verifies the bundle's signature before and after each case. It waits for the
installer and progress jobs scoped to the QA bundle identifier, captures the
observed helpers' Sparkle logs, and deletes that identifier's preference domain
after the jobs stop.

By default the loopback runner tags the feed item with the thin host bundle's
architecture. For F1, supply the signed wrong-architecture archive and set
`--item-architecture` to that archive's actual slice. Use
`--item-architecture missing` for the untagged appcast case.

For a destination-volume case, mount the disk image inside the case root and
pass the mounted app to `--bundle`. For a read-only fixture, use a UDRO image
and attach it with `hdiutil attach -readonly -nobrowse`. For a full writable
fixture, copy N to an APFS image, then write filler on that volume until a
write returns `ENOSPC`. Keep the feed and daemon state outside the image. Detach
the image after the updater and daemon have stopped. Use `--inspect-volume` to
save the difference in paths on the destination before detaching, including the
test user's Cocoa replacement staging directory. If the runner reports live
helpers after cancellation, leave the image mounted until cleanup succeeds.

`faifocode_machine_toast_tests` renders the production Machine composer in temporary
INI settings, in light/dark. It checks the exact recipe gap after growth and window
resize, composer/view hide and restore, and preservation of another composer's
reservation during hide and destruction. It uses no backend or provider.

`faifocode_scheme_manager_tests` covers one-time legacy migration, independent
system preferences, built-in parity against live kit tokens, complete async
publication, exact notification counts, preview cancellation/commit, stale-result
suppression and external revision cancellation. `faifocode_git_diff_view_tests`
also verifies model/selection identity and alpha-composited canonical diff colors.
These offscreen checks do not replace native DELL or Pro chat acceptance.

## Consented SSH daemon installation (ADR 0124)

`faifocode_daemon_release_tests` verifies Ed25519 manifests and fail-closed build
configuration. `faifocode_ssh_install_transaction_tests` exercises the actual
Python transaction with disposable fixture runtimes: interrupted transfer,
checksum/archive/runtime failures, decline/EOF rollback, ownership guards,
busy stop refusal and its reason for open terminals, downgrade refusal, upgrade rollback and data retention.
`faifocode_daemon_upgrade_tests` covers the authenticated idle-only upgrade and
`daemon.stop_if_idle` gates, including an active provider fixture.

The Connections target is part of normal desktop test builds/ctest and reuses
`FaifoQt::Widgets` from the desktop. Its consent/decline routing tests always run;
the full host proof additionally needs the explicit QA inputs below.
For the Linux Connections proof without the full editor's WebView/compat SDK,
configure `FAIFOCODE_BUILD_DESKTOP=OFF`, `FAIFOCODE_BUILD_SSH_INSTALL_UI_TESTS=ON` and
`FAIFOCODE_CONTROL_URL=http://127.0.0.1:9`. This optional test target compiles the
actual Connections/controller/installer sources with Két Widgets. It needs Qt
Widgets/Svg/Test, OpenSSL, Python 3.9+ and a non-root loopback sshd. Run ctest with
`QT_QPA_PLATFORM=offscreen`; never run a real provider for this proof.

The QA runtime must come from the task's complete `cmake --install` stage and
have a clean exact build revision. Archive its top-level children directly
(no `.` member/CPack wrapper; ADR 0124 layout v1). In a task-owned directory,
generate an Ed25519 QA keypair, restrict the private file to 0600, and set:

- `FAIFOCODE_T51_QA_KEY`: the QA private PEM file (outside the repository).
- `FAIFOCODE_T51_QA_ARCHIVE`: the full staged runtime TGZ.
- `FAIFOCODE_T51_QA_INFO`: JSON from that staged daemon's `--build-info`.
- `FAIFOCODE_T51_QA_EVIDENCE`: an optional task-owned capture directory.
- `TMPDIR`: a task-owned private temporary directory.

Then run `ctest -R '^faifocode_ssh_install_ui_tests$' --output-on-failure` in the
own build tree. Without the QA inputs this opt-in host proof reports a skip;
a skip is not completion evidence. The test signs a local manifest, serves it
on loopback, uses a fresh same-UID HOME/XDG profile through a loopback sshd,
clicks the actual Connections controls, checks missing-key/signature failures and
cancellation at runtime-ready, declines once, installs and verifies an authenticated
`daemon.hello`, restarts without downloading again, then uninstalls through the idle gate and
checks that user data survives. It creates no OS user or real hosted service registration.

## Color-scheme rendering and native comparison

`faifocode_scheme_rendering_tests` covers same-mode fenced-code color/font updates,
Mermaid configuration cache invalidation and Markdown document/selection/scroll
preservation. `faifocode_scheme_chat_tests` checks canonical syntax on an existing
Quick text document and retains the Quick root, transcript model and selection.
The related Pro streaming, shell and Mermaid targets exercise live updates with
fake/local fixtures; they do not invoke providers.

Native evidence is opt-in and refuses to show a window unless a DELL screen is
found. Ordinary offscreen runs skip these two manual cases:

```sh
QT_QPA_PLATFORM=cocoa FAIFOCODE_NATIVE_SCHEME_CAPTURE_DIR=/tmp/faifocode-native-colors \
  build/lite-dev/core/faifocode_scheme_consumer_tests nativeBuiltinComparisonOnDell
QT_QPA_PLATFORM=cocoa QSG_RHI_BACKEND=metal FAIFOCODE_DISABLE_DAEMON_AUTOSTART=1 \
  FAIFOCODE_NATIVE_SCHEME_CAPTURE_DIR=/tmp/faifocode-native-colors \
  build/dev/faifocode_scheme_chat_tests nativeBuiltinComparisonOnDell
```

Review the widget pair captures and the legacy/canonical chat captures in both
modes. The targeted macOS/Qt 6.11 check used DELL P2219H; both chat pairs had zero
changed pixels. The captures contain synthetic test messages only.

If Qt 6.11 stalls while loading a cached QML dynamic plugin, a diagnostic re-run
can use `QML_DISABLE_DISK_CACHE=1`; this changes test-run cache behavior, not the
application's scheme persistence or publication. See Qt's [disk-cache
configuration](https://doc.qt.io/qt-6/qmldiskcache.html#configuration).

## Team GitHub Event Streams

Run `faifocode_team_pull_request_match_tests` and
`faifocode_team_planning_pull_request_tests` for which pull request is linked to a
task or plan (forks, other bases, several, commits that are not on the branch, no
answer, incomplete answers, no `gh` or origin, answers for an earlier origin) and
for the check before a merge is offered or permitted (another repository or branch,
closed, replaced, unreadable, a restart while a permission waits). They use a temporary Git
repository, a fake `gh` and a fake remote, no network.

Run `faifocode_team_done_tests` for the fake GitHub CLI, reconnect, check rollup,
workflow attempts and existing accepted-head completion regressions, and
`faifocode_team_pull_request_origins_tests` for the origins the checks compare with: one read of
each repository per check, and an event loop that a hanging git never holds. Run the
team store, tasks, reviews and protocol targets as well. For shared daemon header
and CMake wiring changes, build and run the consumer tests.
Run the managed job IPC, host, origin host, ledger, and agent background-tool
suites for changes to the typed wait. The IPC fixture covers fake GitHub CLI
reads, pinned rerun attempts, a PR with multiple checks and preview fallback,
start retry, Stop and deadline during and between reads, and failed reads.
The draft PR fixtures exercise delayed app-specific check runs, app-authored
commit statuses with and without a same-name check run, ruleset-required workflows
with absent PR association, and background resume and notify delivery. Use fake
CLI and provider fixtures without live provider opt-ins.
Run `faifocode_team_github_failures_tests` for the failed jobs such a wait names: the
failed step and IDs, hostile names, the limit, links to another repository, an older
attempt, a jobs read that fails, and no read while nothing failed or a required check
is missing.

## Evidence-gated team routing (ADR 0129)

`faifocode_team_risk_policy_tests` exercises the daemon coordinator with a temporary
journal and fake trusted receipts: low-risk acceptance, advisory calls without a
task/worktree, mandatory/unknown domains, actor and revision fences, AC/findings,
failed/missing checks, approval/rollback gaps and legacy serialization. No real
provider, account or worktree is used. Run it with the team store/task/review and
protocol targets after policy changes; shared-header/CMake changes also build and run the consumer tests. The synthetic v1 JSON fixture is checked by the
policy target; no live receipt adapter is enabled by these fixtures.

### Enrollment storage and callback regression matrix

Changes to enrollment storage or callback fences run the native trust-lifecycle,
sender-key-cache, cloud-privacy, remote-control-client/projection, credential-store and Atlas
access/runtime/tunnel suites. For shared daemon/remote headers, also build and run
the consumer tests. Do not enable live/provider opt-ins for this matrix.

The trust-lifecycle fixture injects read failures after earlier enrollment fields succeed,
write failures at each enrollment field and delayed challenge/credential POST responses across
same-identity and different-identity enrollment. It checks complete old-record retention and
restart, cancellation of old credential waiters, Atlas retirement, stale heartbeat batches and
sign-in completion semantics. The remote fixture restores a valid session then fails the host-pin
read, requiring an explicit error and byte-for-byte retention of both previous host pins.
These are native C++ tests with synthetic credentials and HTTP replies; they do not certify OS
ACLs, backup recovery, signed upgrades or deployment.

## Windows daemon tests

`cmake --preset daemon-dev`, `cmake --build --preset daemon-dev` and `ctest --preset daemon-dev`
run on Windows (MSVC) with the toolchain from `tools/windows` (see
[development](development.md)). Windows-specific coverage: `faifocode_windows_platform_tests`
(owner-only access list on a directory and its children; killing a provider ends its helper
processes through the Job Object), `faifocode_windows_script_launch_tests` (`cmd.exe` with
`nativeArguments`, npm shim to `node`), `faifocode_cursor_invocation_tests` (Cursor launch and model
id checks), a pipe-server user check in `faifocode_windows_platform_tests`, and `HeadlessDaemonTest::windowsPipe...` (daemon and
`faifoctl` over the named pipe, a wrong credential refused, clean exit on `CTRL_BREAK`).

`faifocode_native_job_windows_tests` covers managed `process` jobs with the built executor and a
fixture program (workloads, an Engine that dies abruptly, a supervisor with a test-controlled lease
clock): argv, `cmd.exe` and `.cmd` commands, exit codes, output, timeout and stop with a detached
grandchild, nothing run before the handshake commit, handle inheritance, the access lists of the
job directory and control pipe, breakaway refused to ordinary children while the supervisor leaves
the Engine's job, a breakaway permission that cannot be withdrawn, a thread named for another
process, a program that cannot be found, re-adoption after the Engine died, a killed supervisor,
and a lease that follows its own clock rather than real time. It never puts the machine to sleep. The `background-output`
ledger, output, spec and managed task runtime suites run on Windows as well;
`faifocode_native_job_executor_tests` remains POSIX.

Provider fixtures are Python scripts written as `<name>.py`. On macOS and Linux the script
itself is the executable (`#!/usr/bin/env python3`). On Windows `tests/daemon/ScriptFixture.h`
copies `faifocode_script_launcher` (`ScriptLauncher.cpp`) to `<name>.exe`; the launcher starts the
configured `python.exe` on `<name>.exe.py` with the same arguments and stdio, sets
`PYTHONUTF8=1`, and ends the interpreter when the launcher is killed (Job Object). A fixture name
therefore goes through `fixtureName()`, and a test that needs an absolute path that does not exist
uses `absoluteTestPath()` (`"/repo"` is not absolute on Windows). Fixture logs written by Python
carry `\r\n` on Windows; a test that matches a whole line normalises it first. Where CMake finds no
Python 3 interpreter, these tests and `faifocode_managed_background_e2e_tests` are registered as
disabled.

The tests that use these fixtures carry the label `windows-script-fixture`, so
`ctest --preset daemon-dev -L windows-script-fixture` runs them. They were disabled on Windows
before; they now run. Last full Windows run (`ctest --preset daemon-dev -j4 --timeout 240`):
163 tests, 156 pass, 7 do not (see below); the 40 fixture tests plus `faifocode_claude_sidecar_tests`
were all disabled before. macOS and Linux are unchanged.

Not passing in that run:

- `faifocode_daemon_journal_migration_recovery_tests` migrates and reads back the same journal 13
  times. In a Debug build on Windows it takes about 230 s, because the SQLite driver of Qt's debug
  libraries is unoptimised (every step is about 3.4x slower than on a Linux machine with release
  Qt); a Release build takes about 38 s and the migration itself 1.8 s, so NTFS and Defender are not
  the cause. The test sets its own CTest limit (900 s) and QtTest function limit on Windows.
- `faifocode_peer_session_runner_tests` and the four `faifocode_snapshot_*` tests do not build on
  Windows yet (runner snapshot code).
- `faifocode_claude_sidecar_posix_tests` is disabled: it holds the Claude sidecar JavaScript tests
  that hang or fail under `node --test` on Windows (transcript, permissions, agent-tools, usage,
  compact-window, steer, fork, background-tasks, managed-background, model-catalog, review-guard
  and review-profile). The other sidecar files run in `faifocode_claude_sidecar_tests`.

Skipped inside a test on Windows with `FAIFOCODE_SKIP_ON_WINDOWS(reason)`; the reason prints in the
test output.

- The fixture is a POSIX shell script (a fake `git` or `gh`) that Windows cannot run:
  `TeamReplyTest` (three tests), `TeamTaskGitTest` (two) and `TeamDoneTest` (two).
- By design: `ComputerProviderIntegrationTest::frontFollowsSettingsForEachProvider` (macOS app
  bundle path), `ProviderCompatibilityTest::prefersHomebrewUpdateForHomebrewInstalls`
  (Homebrew), `SessionForkTest::forkRequiresMediaOwnershipBeforeJournalCommit` row
  `source-unreadable` (POSIX mode) and `JournalStartupTest::startupBacklogCharacterization`
  (a 250 ms startup budget; SQLite commits are several times slower on NTFS).
- `CodexSessionIsolationTest::twoSessionsKeepHistoryWhileOnlyOneProcessRefreshes` and
  `AcpSessionIsolationTest::twoSessionsKeepHistoryAndIndependentProcesses`: the fixture records its
  exit from a SIGTERM handler, which Windows' forced process termination never runs.
- Windows cannot rename or remove the directory a running process uses as its working directory:
  the `source unavailable` row of `TeamReviewTest::aCodexReviewerIsCheckedAroundEachReview` and
  the `source removed` row of `TurnReviewTest::aCodexReviewIsCheckedAroundTheTurn`.
- `TeamStorageTest::theMainCheckoutIsRefused` links the worktree to the main checkout with
  `QFile::link`, which makes a `.lnk` shortcut on Windows, not a symbolic link.

What the daemon tests learned about Windows, for the next fixture:

- A test that edits the Python source of a fixture edits `scriptSourcePath()`, not the launcher.
- A blocking `QLocalSocket` client reads what the socket already holds before it calls
  `waitForReadyRead()`. When Windows reports the reply before the write,
  `waitForBytesWritten()` takes the reply off the pipe, and `waitForReadyRead()` then waits for
  bytes that never come. The MCP server sat out its 30 s limit this way and sent the request
  again. `AgentMcpPipeTest` (Windows only) forces that order.
- A test that connects again after the daemon refused a client uses a new `QLocalSocket`, not the
  aborted one: on Windows, an aborted `QLocalSocket` that reconnects at once connects but never gets
  a reply, while a new object against the same server does (3 of 3 runs hang when reused, 0 of 4
  with a new object). The server is not the cause. `DaemonClient` does reuse its socket after
  `abort()` (`connectToDaemon()`); it reconnects after a timer delay, and whether that delay is
  always enough on Windows is not measured.
- Git for Windows converts line endings on checkout, so on Windows only, the evidence Git run in
  the daemon sets `core.autocrlf=input` to read such a checkout as clean (a worktree file that only
  swaps LF for CRLF still reads as modified there, as on the other platforms: a test checks it); the review snapshot copies the index
  to a plain file, because git could not replace the index of a `QTemporaryFile`.
- A fixture that holds a daemon, a host and adapters tears down the adapters first.

Skipped inside tests on Windows, each with its reason in the test source: fixtures that need POSIX
symbolic links (`QFile::link` makes a `.lnk` shortcut), file-mode assertions (access is an ACL, see
`faifocode_windows_platform_tests`), permission-denial fixtures, FIFOs and resource limits, the
Linux/macOS user-unit socket probe, the uncheckpointed-WAL fixture (the only `python3` on `PATH` is
the Microsoft Store alias), and producer-flood timing (QProcess drains the pipe in a thread).
`faifocode_daemon_usage_retention_tests` passes but takes several minutes in a Debug build on
Windows; its cause has not been measured. Fixtures that write exact byte counts switch stdout to
binary mode (`BinaryStdio.h`), because the C runtime would otherwise add `\r`.

## Repository prefix and private memory accounting

The `faifocode_repository_facts_tests` host fixture captures Codex input on the ordinary production
dispatch path using synthetic evidence. It exercises missing bounds, a deferred approved send,
a retained-window turn and refusal after a dirty source edit. Use the Team context, Refresh,
provider switch, handoff and worktree tests for the existing transition behavior.

With `daemon-dev`, build and run `faifocode_optional_context_budget_tests` and
`faifocode_optional_context_journal_tests`. The disabled baseline remains in
`faifocode_repository_prefix_fixture_tests`. These tests use scripted usage and
local state only.

- At 20,000 occupied in a 32,000-token window with 4,000 reserved for replies
  and ordinary tools, 8,000 is free. Existing optional charges of 1,300 leave
  300 of the 1,600 window allowance. Reserving the 180-token recall leaves
  120 for a 160-token prefix. Acceptance moves its 180 from reservation to
  uncovered accepted input, then the next covering observation includes it.
  Occupancy is 20,180 and charges are 1,480 at each post-reservation boundary.
- At 28,500 occupied, exactly one of two simultaneous 300-token exchanges
  fits. Its restart charge is 300 before an acknowledgement and stays 300
  on acceptance. With 28,200 occupied initially, a later covering sample of
  28,500 leaves room for a second 300. Its definite rejection restores 300
  and a new attempt spends it again. The repeated acknowledgement adds zero.
- Parking an unresolved 490-token attempt in A preserves the hold after
  restart. B's independent 490-token hold changes A by zero. Unknown and
  then accepted both leave A at 490. Compact leaves 490 and rejects the old
  observation. Verified absence allows a new 490-token send for 980 total.
  A verified fresh, empty window starts at zero. A separately verified fresh
  window with carried history starts at 1,500 and admits exactly 100 more.
- The catalog's 272,000 tokens supply no pre-turn occupancy. The effective
  258,400 reading arrives after ordinary dispatch. The latest step occupies
  12,755 tokens and the cumulative input delta is 25,364 on the new counters.
  On reuse, 25,315 minus 12,624 gives 12,691. Duplicate events add zero.
  Missing cache counters leave the cache metric unknown.

## Team prompt prefix

Run `faifocode_team_agent_tools_tests`, `faifocode_team_language_tests`,
`faifocode_agent_messaging_tests`, `faifocode_agent_urgent_delivery_tests` and the
Claude, Cursor and Copilot adapter suites for changes to team prompt assembly.
The team agent tools fixture starts two leaders per provider for Claude, Codex
and Cursor (ACP). It compares the policy and MCP server declarations captured by
the fake providers, excluding launch environment values. It also compares the
ordered MCP tool list through the real session-bound agent command handler.
Provider-generated context, deferred-tool ordering, and cache read and creation
counts require real provider usage records.

### Offline reset briefing measurement

The offline baseline comes from 17 existing local Claude JSONL transcripts.
Each user record containing the FaifoCode reset marker starts a segment that
ends at the next marker or end of file. Of 21 segments, 20 had a recorded
assistant response with usage. Count one request per distinct Claude
message ID in transcript order, retaining its last usage record.

| Baseline metric | Reset segments with data | Median | Range |
| --- | ---: | ---: | ---: |
| Discovery requests among the first 20 observed requests | 20 | 1 | 0–4 |
| Input context tokens at request #10 | 13 | 75,201 | 47,230–364,331 |
| Input context tokens at request #20 | 7 | 78,636 | 63,420–427,815 |

The 20 segments recorded 24 qualifying discovery requests. This conservative
count includes only requests whose tool calls all read or search files, list
paths, or inspect team/task state. Shell commands must begin with `rg`, `cat`,
`sed -n`, `head`, `tail`, or `ls` and contain no shell chaining, pipelines,
output redirection, or command substitution. Segments with fewer than 20
requests contribute only their observed requests. Context tokens sum
`input_tokens`, `cache_creation_input_tokens`, and `cache_read_input_tokens`.
Each context sample includes only segments that reached the stated
request number. The two milestones therefore use different samples.

On Linux with Qt 6.11.1, calling the production briefing renderer for a
synthetic developer task produced **502 UTF-8 bytes** and **four file hints**.
The fixture used one description with two inline paths and one criterion with
a repeated path and one new path. The four hints include `AGENTS.md`.
This measures the generated briefing for one reset. The renderer caps the
briefing at 4,096 bytes, and the context reset suite covers multibyte
truncation. Live request counts and context measurements require a separate
provider usage sample.

### Post-reset measurement after the richer briefing

Measured on 2026-11-25 with the method above, on local Claude JSONL
transcripts written after the richer briefing merged (2026-11-23 20:21 UTC).
The measurement reads existing transcripts only and consumes no provider quota.

**Main result: the Team Improve v2 sample.** At measurement time only one
reset segment existed among its members; the others had not reset yet. The
sample is therefore too small to support a conclusion.

| Metric | Segments | Value |
| --- | ---: | ---: |
| Requests observed | 1 | 13 |
| Discovery requests among the first 20 | 1 | 1 |
| Input context tokens at request #10 | 1 | 55,770 |
| Input context tokens at request #20 | 0 | not reached |

Remeasure once the team has accumulated at least five reset segments that
reached request #20, and replace this table.

**Reference only: all other post-merge resets on the same machine.** These
187 segments come from many teams and projects and are not Team Improve's
sample. Whether each ran a build that included the richer briefing could not
be verified, so do not read them as an effect of the briefing.

| Metric | Segments | Median | Range |
| --- | ---: | ---: | ---: |
| Discovery requests among the first 20 | 187 | 1 | 0–7 |
| Input context tokens at request #10 | 159 | 65,972 | 35,398–133,667 |
| Input context tokens at request #20 | 126 | 81,337 | 55,935–164,230 |

The reference set recorded 231 qualifying discovery requests. Discovery
medians match the offline baseline (1); the baseline's extreme context
values above 300,000 tokens do not appear. Without a matched before and after
sample this is not evidence of improvement.

## Team turn and token measurement

`benchmarks/team-usage-report.py` reads a daemon journal and prints what the
team turns in it cost. It opens the journal read-only, calls no provider, and
prints counts, token sums and estimated cost only: no message text, team name
or conversation id. Run it on the journal of the machine whose teams are being
judged, with one `--split` per change to compare (UTC, the time the daemon with
the change started):

```sh
python3 -I benchmarks/team-usage-report.py <daemon data directory>/journal.sqlite3 \
  --split 2026-11-23T09:31 --split 2026-11-26T03:07
```

Each split starts a period (A, B, C, ...). Per period it reports:

- turns per provider and role, the automatic share, context size at the end of
  a turn, and per turn cost (Claude: estimated cost, cache read and write;
  Codex: input, uncached input and requests);
- what started the leader's automatic turns (`digest`, `reply`, `wait`, ...),
  leader turns per developer turn and automatic turns per day;
- digest turns that started within 10 seconds of another automatic leader turn
  (the double wake a turn that reads its due digest avoids);
- Claude turns that wrote at least half of a context of 50,000 tokens or more
  (a cold cache);
- automatic turns under 400 output tokens, by what started them: turns that
  cost a full context read and did little;
- context resets by reason, and review passes per reviewed task against the
  team's Max review passes, over the whole journal.

Periods are only comparable when the teams did similar work: read ratios (per
turn, per developer turn, shares) before totals, and state the number of turns
behind each figure. Usage counters in the journal are cumulative per provider
process; the script takes the difference per turn and treats a falling counter
as a restart.

## Pro tests on Windows

`cmake --preset dev` builds the Pro tests under `tests/` on Windows (MSVC). Run the GUI ones with
`QT_QPA_PLATFORM=offscreen`; `ctest` sets it. A test executable run by hand also lacks the
environment `ctest` sets (`FAIFOCODE_BROWSER_TOOLS_CONFIG` and the like), so judge a result by
`ctest -R <name> --output-on-failure`.

Fixtures follow the daemon rules above: Python provider scripts go through `fixtureName()` and
`finalizeScriptFixture()` (`tests/daemon/ScriptFixture.h`), and a fake executable is named `*.exe`.
A Python fixture's log lines end in `\r\n`. `QSettings()` needs an organization name on Windows, so
tests that read settings back call `isolateTestSettings()` (`tests/daemon/TestSettings.h`) or set one.
`faifocode_agent_tests` needs more than 10 minutes on Windows (for macOS times, see
[Split the agent workspace test](#split-the-agent-workspace-test)).

Last full Windows run (`ctest --test-dir build/dev -j2 --timeout 1200`, 262 tests): 257 pass
(before the Pro test fixes about 30 of 190 enabled tests failed). Not passing: `faifocode_team_storage_tests`
and `faifocode_daemon_worktree_context_tests` time out at 1200 s, `faifocode_team_agent_tools_tests`
hangs (all daemon tests, see the daemon section), `faifocode_ssh_install_transaction_tests` is skipped
and `faifocode_claude_sidecar_posix_tests` is disabled.

Fixed for Windows: a path containment check compared a canonical path with `QDir::separator()`
(a backslash) instead of `/`; `~CodexAppServer` called pending replies back into an
`AgentSessionManager` that was already destroyed (covered by
`WorkingLineTest::serverOutlivingTheManagerDropsPendingReplies`); a drive path (`C:/dir/a.png`) was
read by `QUrl` as scheme `c`, so inline images, screenshot thumbnails and Atlas manifest links now
turn it into a local path first.

Skipped on Windows (the `QSKIP` or comment in the test gives the reason; the assertion-level
ones are not visible in the test output): computer use (macOS app bundle only), symbolic-link
fixtures (`QFile::link` makes a `.lnk`; also the escape.txt checks of
`AgentWorkspaceInteractionTest`), the nvm install layout, file-mode assertions, the Unix-shell CLI
fixtures of the Atlas tests, `AgentWorkspaceMissingWorktreeTest::missingWorktreeKeepsHistoryAndCanStop`
(a running provider's working directory cannot be removed), `AgentWorkspaceViewTest::
streamingResponseStaysAnchoredAboveRunStatus` (the scrollable distance depends on text metrics, not
diagnosed),
the `"/C:/…"` file-link expectation in `linksFileReferencesInInlineCode`, the accessible-name
check of `SettingsStoragePageTest`, and layout checks that depend on text metrics
(`SettingsStoragePageTest` narrow width, `SidebarTeamsTest` list width at 180 px,
`TeamPageTest::longContentStaysInsideThePage`, two `TeamDialogsTest` tests,
`RemoteControlViewTest` intro and sign-in font checks, `MachineEndToEndTest` picker label). These
layout checks need a look on a real Windows desktop.
`DesktopSessionDiscoveryTest::discoversAnotherClientThroughRealDaemon` was also listed here: the
daemon journaled `session.renamed` just before it handled the read marker, which then stayed one
event short. The daemon now covers that order (`faifocode_read_marker_tests`, which also passes on
Windows); the test itself still skips there and has not been run on Windows with the fix.
`faifocode_team_translation_catalog_tests` is registered wherever a Python 3 interpreter is found.

## English chrome and multilingual team content (T30)

See [the inventory](team-content-language.md). Run `faifocode_team_page_language_tests`,
`faifocode_team_language_tests`, `faifocode_team_protocol_tests`, `faifocode_team_remote_tests`,
`faifocode_team_remote_cloud_tests`, `faifocode_team_dialogs_tests`, and
`faifocode_sidebar_filter_tests` with `QT_QPA_PLATFORM=offscreen`. The page fixture sets a
Vietnamese default locale; `FAIFOCODE_T56_CAPTURE` writes actual Qt page/task captures.
`faifocode_team_translation_catalog_tests` validates preserved catalog completeness, rather
than requiring Vietnamese translations of newly added English chrome.

Use the existing dialog geometry fixtures for desktop/narrow/short screens and English/
Vietnamese content. Inspect a native Qt capture of New Team/settings/team/task/decision
surfaces; retain original logs and render measurements. These tests exercise fake transports
and generated instructions, not model language compliance or an installed application.
For shared desktop/header changes, also build and run the consumer tests. Record first
failures, bounded failed-only reruns and platform skips without changing thresholds.

For the desktop decision card, run `faifocode_team_page_tests` and `faifocode_team_commands_tests`:
an answer takes its card away before the daemon replied, a refusal brings it back with the answer
chosen, and an older event or a second answer meanwhile changes neither.
For the automatic-turn budget, with and without a limit, run `faifocode_team_budget_tests`,
`faifocode_team_remote_tests`, `faifocode_team_dialogs_tests` and `faifocode_settings_teams_page_tests`.
They cover radio selection, keyboard access, the written answer, skipping a draft, submission
and refusal. The page fixture changes Light, Dark and System modes across every interface
zoom step. Set `FAIFOCODE_TEAM_PAGE_GRABS` to save Qt captures from
`longContentStaysInsideThePage` with synthetic Vietnamese content.
