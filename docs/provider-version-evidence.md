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

# Cursor and Antigravity versions: what was checked (2026-12-25)

FaifoCode does not download or update either agent. The file measurements below are also in
`tests/providers/agent-tool-entries.json`, with every download switched off.

| Agent | Minimum | Tested | Newest tested | Why |
|---|---|---|---|---|
| Cursor CLI | 2026.06.25 (unchanged) | 2026.09.18, 2026.12.15, 2026.12.23 | 2026.12.23 | The release the vendor's installer serves, with a vendor `.sha256` |
| Antigravity CLI | 1.5.30 | 1.6.4 | 1.6.4 | The only version the official update manifest lists |

The Cursor minimum is older than the three-month window of ADR 0015; it was not moved here.

Antigravity's minimum comes from the vendor's release notes, not from a run of the older
behaviour: `agy acp` is public from 1.5.0, 1.5.13 fixed shell commands running outside the
session's folder, and 1.5.30 fixed `agy acp` ignoring saved `deny` rules.

## Checked without an account or a model turn

- Cursor 2026.12.23 and Antigravity 1.6.4 and 1.5.30 (macOS arm64):
  `faifocode_acp_contract_tests` records. The CLI ran with an empty home and configuration,
  under `sandbox-exec` with no network beyond loopback and no Keychain. Each answered ACP
  `initialize` with protocol 1, `session/load` and images, refused `session/new` without a
  sign-in (-32000) and sent nothing to the proxy. The user's `~/.local/bin` links and Cursor
  version folder were the same before and after.
- Both agents, all six platforms: each file downloaded from the vendor's host and checked
  against the vendor's digest (Cursor's `.sha256`, Antigravity's manifest SHA-512).
- macOS signatures. Antigravity is signed by `EQHXZ8M8AV`. In Cursor's packages the signed
  Mach-O files are `DCNK4UB866` and the bundled Node `HX7739G8FX`; 15 files (`.o` build
  leftovers and `cursor-agent-sea`) are unsigned and pinned by digest.
- Windows signatures (Windows 10, both architectures' files; nothing was run). Antigravity is
  signed by "Google LLC". In Cursor's packages only `node.exe` is signed, by "OpenJS
  Foundation"; every other executable and native module is unsigned and pinned by digest.
- Linux files carry no signature; the SHA-512 is the only check. They have not been run.

## Self-update

| Agent | Setting | Source | Checked |
|---|---|---|---|
| Antigravity | `AGY_CLI_DISABLE_AUTO_UPDATE=true` | [troubleshooting](https://antigravity.google/docs/cli/troubleshooting) | The name is in the 1.6.4 executable. Its effect was not observed: the offline run cannot reach the updater |
| Cursor CLI | none documented | - | The `acp` command does not update (read from its code, ADR table) |

## Only a real run can tell

- Sign-in, the model list, and a turn: streaming, tool calls, approvals, interrupt, steer.
- Whether the CLI lists the tools of the MCP server passed at `session/new`, which needs a
  session and so a sign-in.
- `session/load` of a conversation with history, after a change of version included.
- Antigravity's `usage --json` and `models` output; Cursor's `models` output at 2026.12.23.
- Either agent on Linux, Windows and macOS x64, and Cursor's isolation test from the ADR.
