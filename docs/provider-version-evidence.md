# Cursor and Antigravity versions: what was checked (2026-12-25)

Versions for [agent tool downloads](decisions/2026-12-25-agent-tool-downloads.md). The download
list entries measured for them are in `tests/providers/agent-tool-entries.json`; every switch in
them is off.

| Agent | Minimum | Tested | To download | Why |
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

## What the downloader does not handle yet

- Cursor for Windows is a `zip` and Antigravity for Windows a bare `.exe`; the list accepts
  `tar.gz` only.
- Antigravity's archives hold one file at the root; extraction drops one leading folder, as
  npm packages need.

## Only a real run can tell

- Sign-in, the model list, and a turn: streaming, tool calls, approvals, interrupt, steer.
- Whether the CLI lists the tools of the MCP server passed at `session/new`, which needs a
  session and so a sign-in.
- `session/load` of a conversation with history, after a change of version included.
- Antigravity's `usage --json` and `models` output; Cursor's `models` output at 2026.12.23.
- Either agent on Linux, Windows and macOS x64, and Cursor's isolation test from the ADR.
