# Codex and Copilot versions: what was checked (2026-12-25)

Versions that FaifoEngine's install and update commands name
([ADR 0015](decisions/0015-provider-cli-versioning.md)).

| Agent | Minimum | Tested | Named by the commands | Why this release |
|---|---|---|---|---|
| Codex | 0.142.1 (unchanged) | 0.154.0, 0.180.0 | 0.180.0 | In daily use: 40 of the last 60 session files on one macOS arm64 machine, the other 20 on 0.179.0 |
| Copilot | 1.0.100 | 1.0.112 | 1.0.112 | The only release with a real turn through the production adapter ([0127](decisions/0127-provider-origin-refresh-evidence.md)) |

## Checked without an account or a model turn

- Codex 0.180.0 (macOS arm64): protocol surface snapshot and `faifocode_codex_contract_tests`;
  `initialize`, an empty `thread/start` and MCP discovery through
  `tests/providers/codex/refresh-offline.py` with an empty `CODEX_HOME`. Its two empty-thread
  `thread/resume` steps answer `no rollout found`, so they prove nothing about resume.
- Copilot 1.0.100 and 1.0.112 (macOS arm64): `faifocode_copilot_contract_tests` records.
- Both, all six platform packages: each npm file's SHA-512 compared with npm's integrity. All native files of the macOS packages are validly signed by `2DC432GLL2` (Codex)
  or `VEKTX9H2N7` (Copilot).
- Windows signatures (Windows 10 x64, both architectures' files): everything is signed by
  "OpenAI OpCo, LLC" or "GitHub, Inc." except Codex's `rg.exe` (unsigned) and
  `vcruntime140.dll` (Microsoft). `--version` ran for the x64 files.
- Linux files carry no signature.

## Turning self-update off

| Agent | Setting | Source | Checked |
|---|---|---|---|
| Codex | `-c check_for_update_on_startup=false` | [configuration reference](https://learn.chatgpt.com/docs/config-file/config-reference) | 0.180.0 accepts it under `--strict-config`, which rejects an unknown key |
| Copilot | `--no-auto-update`, `COPILOT_AUTO_UPDATE=false` | [command reference](https://docs.github.com/en/copilot/reference/copilot-cli-reference/cli-command-reference) | see below |

Copilot's executable unpacks its program into a per-user cache (`COPILOT_CACHE_HOME`, on macOS
`~/Library/Caches/copilot`) and, without either setting, runs a newer release it finds there:
1.0.100 reported 1.0.112 after 1.0.112 had filled the cache. With either setting it reported
1.0.100. FaifoEngine therefore sets `COPILOT_AUTO_UPDATE=false` on every start of the CLI, the
version check and the model list included. It does not change the user's own settings, so the
CLI run from a terminal still updates itself. FaifoEngine does not turn Codex's update check off:
it only tells the user, and never replaces the program.

## Installs that a package manager owns

Homebrew and WinGet choose the release themselves. FaifoEngine gives such an install the
package manager's own upgrade command instead of an npm one, which would add a second copy, and
no command when it is already newer than the tested release.

## Only a real run can tell

- Sign-in, the model list, and a turn: streaming, tool calls, approvals, interrupt, steer.
- Resuming a conversation that has history, after a change of version included.
- Codex 0.180.0 methods the daemon reads fields from, with real content in them.
- Copilot `session/load` with history at 1.0.100; on 1.0.112 it was run on macOS only.
- Either agent on Linux and Windows, and macOS x64.

# Antigravity versions: what was checked (2026-12-25)

| Agent | Minimum | Tested | Installed by the vendor's commands |
|---|---|---|---|
| Antigravity CLI | 1.5.30 | 1.6.4 | The latest release; 1.6.4 on 2026-12-25 |

The minimum comes from the vendor's release notes, not from a run of the older behaviour:
`agy acp` is public from 1.5.0, 1.5.13 fixed shell commands running outside the session's
folder, and 1.5.30 fixed `agy acp` ignoring saved `deny` rules.

## Checked without an account or a model turn

- Antigravity 1.6.4 and 1.5.30 (macOS arm64): `faifocode_antigravity_contract_tests` records.
  The CLI ran with an empty home and configuration, under `sandbox-exec` with no network beyond
  loopback and no Keychain. Each answered ACP `initialize` with protocol 1, `session/load` and
  images, refused `session/new` without a sign-in (-32000) and sent nothing to the proxy.
- All six platform files of 1.6.4: downloaded from the vendor's host and compared with the
  SHA-512 of its update manifest. The macOS binaries are signed by `EQHXZ8M8AV`, the Windows
  ones by "Google LLC" (checked on Windows 10, not run). Linux files carry no signature.

## The vendor's install commands

Run on 2026-12-25 into throwaway folders, without a sign-in or a model turn. Neither script has
a way to choose a release; each installs what the update manifest lists. `agy install`, which
they end with, edits the shell profile or PATH, so `HOME` (`LOCALAPPDATA`, `APPDATA` and
`USERPROFILE` on Windows) pointed at temporary folders.

| System | Command | Result |
|---|---|---|
| macOS arm64 | `curl -fsSL https://antigravity.google/cli/install.sh \| bash` | 1.6.4 in `~/.local/bin/agy` |
| Linux x86_64 | the same | 1.6.4 in `~/.local/bin/agy` |
| Windows 10 x64, PowerShell 5.1 | `install.ps1` with `--skip-path --skip-aliases` | 1.6.4 in `%LOCALAPPDATA%\agy\bin`, signed by "Google LLC", user PATH unchanged |

A second run of the same command left the installed `agy` as it was, so it does not update an old
one; `agy update` does. The Windows run passed the two switches to the downloaded script instead
of piping it to `iex`. `agy update` itself was not run, and arm64 Linux and Windows and x64 macOS
were not tried.

## Turning self-update off

FaifoEngine starts `agy` with `AGY_CLI_DISABLE_AUTO_UPDATE=true`
([troubleshooting](https://antigravity.google/docs/cli/troubleshooting)). The name is in the
1.6.4 executable. Its effect was not observed: the offline run cannot reach the updater.

## Only a real run can tell

- Sign-in, the model list, and a turn: streaming, tool calls, approvals, interrupt, steer.
- Whether the CLI lists the tools of the MCP server passed at `session/new`, which needs a
  session and so a sign-in.
- `session/load` of a conversation with history, after a change of version included.
- `usage --json` and `models` output.
