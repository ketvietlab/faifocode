# Claude runs from a pair the user installs

Status: proposed. Not implemented; waiting for the project owner to choose among the three ways.

Replaces the Claude part of [agent tool downloads](2026-12-25-agent-tool-downloads.md). Amends
[0003](0003-desktop-bundle-and-daemon-upgrade.md) and
[0015](0015-provider-cli-versioning.md).

## Problem

A package without Claude must still run Claude. FaifoCode does not download or update agent
tools, so the user puts Claude on the machine, with a command they can read, and FaifoCode
runs what it finds only when it is something FaifoCode was tested with.

Claude here is two things that must match: the Claude Agent SDK, which the sidecar imports, and
the Claude Code executable the SDK starts.

## Decision (proposed): way A

The user runs one npm command that installs the tested SDK, and with it the executable of the
same version, into a folder FaifoCode names. The sidecar loads both from there. FaifoCode only
reads that folder.

```sh
npm install --prefix '<home>/.faifocode/claude/0.3.354' --save-exact --ignore-scripts \
  --omit=peer --legacy-peer-deps @anthropic-ai/claude-agent-sdk@0.3.354
```

- **Folder:** `.faifocode/claude/<SDK version>/` in the home of the account that runs
  FaifoEngine, on all three systems, and on a machine reached over SSH on that machine. One
  folder per version, so no install ever writes over a version that another FaifoCode, or a
  running turn, is using.
- **Two packages:** `--omit=peer --legacy-peer-deps` leaves out the SDK's peer dependencies,
  whose versions npm would otherwise choose at install time. The sidecar does not import them,
  and the real-pair test passes without them.
- **The command FaifoCode shows** carries the absolute folder, never a shell variable. On
  Windows it starts with `npm.cmd`: Windows PowerShell with the default `Restricted` execution
  policy refuses `npm`, which resolves to `npm.ps1`. The path is quoted for the system's shell
  (single quotes for POSIX shells, double quotes on Windows).
- **Node:** the sidecar needs Node 22 or later (`engines.node` of its `package.json`). Desktop
  packages run it with the bundled browser runtime's Node; a Linux daemon uses
  `FAIFOCODE_CLAUDE_NODE` or `node` on `PATH`. npm is the user's, on every system.
- **The list of tested pairs** is built into FaifoEngine: for each SDK version, the Claude Code
  version, the SHA-256 of the executable per platform and one SHA-256 over the SDK package's
  files. A release keeps the earlier pairs that still pass the real-pair test.
- **What runs:** the newest listed pair whose folder is complete and matches its digests. Both
  digests are checked before the sidecar starts (cached by path, size and modification time).
  A matching version number is not enough: a part-written install reports the right version.
  A pair that is not listed does not run.
- **A package that still carries Claude** runs its own pair, as today, and ignores the folder.

FaifoEngine tells the UI one state: `ready` (the current pair), `ready_older` (an earlier
listed pair; the command for the current one is offered), `missing`, `incomplete`, `outdated`
(only pairs older than the list), `mismatch` (a listed folder whose files differ) or
`node_missing`, each with the folder and the command.

To repair a folder the command is
`npm ci --prefix '<folder>' --ignore-scripts --omit=peer --legacy-peer-deps`. Running
`npm install` again does not restore a changed or deleted file.

## Checking the files, not only the version

npm verifies each package against the registry's digest when it downloads it. That says nothing
about the folder afterwards: a part-written install reports the right version with a broken
executable, a changed or deleted file is not restored by another `npm install`, and security
software can alter a file. A version comparison would call all of these ready, so FaifoEngine
compares digests. FaifoCode still only reads the folder and downloads nothing.

- **Where the list is:** in FaifoEngine, so inside the signed package. The values for the
  current pair were already recorded for the in-app download design.
- **When:** before the sidecar starts, when the path, size or modification time differs from
  the last successful check in this FaifoEngine run, and always on the first start after
  FaifoEngine starts. It runs off FaifoEngine's main thread. Settings uses the same result.
- **Cost:** SHA-256 of the executable, 326 to 340 MB, on files already in the system's cache:

  | System | Method | Time, three runs |
  |---|---|---|
  | macOS arm64 | Qt 6.12 `QCryptographicHash` | 382, 143, 149 ms |
  | Windows 10 x64 | Node (OpenSSL) | 177, 164, 169 ms |
  | Linux x64 | Node (OpenSSL) | 997, 962, 1205 ms |

  A read from disk after a restart adds the disk's time and was not measured. The SDK
  package is a few megabytes.
- **On a difference:** state `mismatch` (or `incomplete` when the file is missing or short),
  the turn does not start, and the message names the file and gives the repair command.
- **What it does not do:** it catches damage and unintended change. It is no defence against
  a program that can already write in the user's home.
- **Upkeep:** each release that moves Claude adds one executable digest per shipped platform
  and one SDK digest. The recorded platforms are macOS arm64, Linux x64 and Windows x64; on
  any other platform no pair would be ready until its digest is added.

## Measured (2026-12-25)

SDK 0.3.354 (Claude Code 2.1.354) and the earlier 0.3.322 (2.1.322), with an empty npm cache,
no account and no quota: the real-pair test talks to a stand-in API on the same machine. It
passed 9 of 9 on each system, with and without the peer packages.

| System | Node, npm used to install | Time | Size on disk |
|---|---|---|---|
| macOS arm64 | 26.13.1, 11.20.0 | 3 s (5 s with peers) | 345 MB (387 MB) |
| Linux x64 | 24.19.0, 11.16.0 | 7 s (12 s) | 332 MB (374 MB) |
| Windows 10 x64 | 16.17.1, 8.15.0 and 22.22.0, 10.9.4 | 6 s | 334 MB |

npm 12.2.3 installs the same two packages (macOS). The times are on fast connections; the
download is about 160 to 170 MB.

**Windows package (MSIX).** On hosted Windows Server 2022 and 2025 (Node 22.24.0, npm
10.9.9), two packages were packed, signed with a throwaway certificate, installed and started
through their execution alias: one from the repository's manifest, and a control with the two
virtualization opt-outs removed. The packaged program was a stand-in, not FaifoCode itself; it
wrote files and started a child shell that ran npm.

| Seen from outside the package | Repository manifest | Control |
|---|---|---|
| A new `%LOCALAPPDATA%` folder written inside the package | yes | no, it went to the package's own `LocalCache` |
| Installs made inside, in the profile folder and in an existing `%LOCALAPPDATA%` folder | yes | yes |

In both packages the child shell ran the `claude.exe` installed from outside. So the folder the
user's command writes is the one the app reads, from either side. The profile folder
(`.faifocode`) is outside `AppData`, where the control shows that redirection applies; the
manifest opt-out covers `AppData` too. A client edition of Windows has not been tried with an
installed package.

**Damage and reinstall**, on macOS and Windows:

| Done to an installed folder | Result |
|---|---|
| `npm install` again after a file was changed or deleted | exit 0, file not restored |
| Platform package skipped (`--omit=optional`) | exit 0, SDK present, no executable |
| npm killed part way | SDK reports 0.3.354, executable has a wrong digest |
| `npm ci` on a changed or incomplete folder | restored |
| `npm ci` while Claude Code runs from it, Windows | `EPERM`; the SDK is left deleted |
| `npm install` of another version over a running one, Windows | exit 0, old files left in a hidden folder |

## Failures and what the user sees

| Situation | What the user sees | What the user does |
|---|---|---|
| No npm | The command, with "npm was not found" and what to install | Install Node.js, run the command |
| No Node 22 for the sidecar (Linux daemon) | `node_missing`, naming the version needed and the one found | Install Node 22 or set `FAIFOCODE_CLAUDE_NODE` |
| PowerShell refuses `npm` | Does not happen with the shown `npm.cmd` | Nothing |
| Offline, proxy, registry error | npm's own error in the user's terminal; state stays `missing` | Fix npm's configuration, run again |
| Nothing installed | `missing`: Claude is not installed, with the command | Run the command |
| Install part way: no executable, or a wrong digest | `incomplete`, with the `npm ci` command | Run it |
| Wrong version in a listed folder | `mismatch`, naming found and expected | Run the repair command |
| Executable or SDK file changed | `mismatch`; the turn does not start | Run the repair command |
| Security software removes or blocks the executable | `incomplete`, or the system's error at start | Allow the file, repair |
| Home on a `noexec` mount | The start fails naming the path | Move the home or use a package that carries Claude |
| App upgrade lists a newer pair, old one still listed | `ready_older`: works, with the new command | Install when convenient |
| App upgrade no longer lists the installed pair | `outdated`, with the new command | Run it; conversations continue |
| App downgrade, only a newer pair installed | `missing`, naming the version this FaifoCode needs | Run the command; the newer folder stays |
| Development and public builds on one machine | Each uses the folder of its own version | Nothing |
| Turn running while its folder is rewritten | Nothing on macOS and Linux. On Windows npm fails with `EPERM` | Wait for the turn to end, run again |
| Upgrade from a package that carried Claude | Old conversations open from FaifoCode's journal; sending shows `missing` and the command | Run the command, send again |
| Command run as another user or in WSL | `missing`: that install is in another home | Run it in a terminal of the account and system running FaifoEngine |
| Old folders piling up (about 340 MB each) | Settings names the folders no listed pair uses | Delete them |

The rows about an upgrade are requirements for the implementation and have not been run.

## The other two ways

### B: the user's own Claude Code, the package keeps the Agent SDK

The user installs Claude Code with the vendor's installer, Homebrew, WinGet, a Linux package or
npm. The SDK takes `pathToClaudeCodeExecutable`, which its documentation names for "a
separately installed `claude` binary".

To change: find the executable per system and install method (on Windows an npm global install
is reached through a `.cmd` shim, and the SDK needs the program behind it); read its version and
give `provider-compatibility.json` a `minimum` and `tested` range for Claude, as for Codex;
pass the path in the sidecar; package the SDK without its platform package.

Version drift is the main risk. The native installer updates itself in the background, so the
version moves without a FaifoCode release. It also goes the other way: one development machine
had 2.1.307 while the SDK was 0.3.354. The SDK documentation says features that need a Claude
Code version need the SDK with the same patch number or later. In the real-pair test the two
listed versions, swapped both ways, passed 9 of 9. That covers permission callbacks, the review
guard, the background block, resume, fork and compaction, and nothing else. Not known: whether
every option the sidecar relies on to block a tool is honoured by older executables (one that
ignores an option would allow what should be refused), and what a future Claude Code changes.

It is the least work for someone who already has Claude Code.

### C: the user's Claude Code, no Agent SDK

The documented command line covers `-p`, `stream-json` input and output, `--resume`,
`--fork-session`, permission modes, `--permission-prompt-tool` and MCP configuration. The
sidecar depends on more than that: the permission callback, `PreToolUse` hooks, interrupt,
changing permission mode and MCP servers in a running session, the model list, context usage,
background task control, and forking and deleting sessions. The SDK does these with a control
protocol over the same pipes and with its own code over the session files. That protocol is not
documented.

To change: replace the SDK boundary of the sidecar (about 1,000 lines in `index.mjs`, and the
tests that stand in for the SDK), or rewrite it in FaifoEngine, which would remove the Node
requirement. Drift is the same as in B, with no SDK release to follow: a change in the protocol
breaks FaifoCode without a test having run. The size of this work is the least certain of the
three.

### Why A

It is the only way in which what runs is exactly what was tested, and the sidecar's code stays
as it is apart from where it loads the SDK. Its costs are a second copy of Claude Code for
someone who already has one, about 340 MB per version kept, a need for npm, and a new command
after some releases.

## Work

1. FaifoEngine: the list, finding and checking the folder, the state and command over the
   daemon protocol.
2. Sidecar: load the SDK and executable from the folder FaifoEngine names.
3. UI: the states and their commands.
4. Tests for each row above, the real-pair test on the three systems, and
   [headless daemon](../linux-headless-daemon.md) and [testing](../testing.md).
