# Codex and Copilot versions: what was checked (2026-12-25)

Versions for [agent tool downloads](decisions/2026-12-25-agent-tool-downloads.md). The download
list entries measured for them are in `tests/providers/agent-tool-entries.json`; every switch in
them is off.

| Agent | Minimum | Tested | Downloaded | Why this download |
|---|---|---|---|---|
| Codex | 0.142.1 (unchanged) | 0.154.0, 0.180.0 | 0.180.0 | In daily use: 40 of the last 60 session files on one macOS arm64 machine, the other 20 on 0.179.0. Newer than the 0.154.0 the design first ran |
| Copilot | 1.0.100 | 1.0.112 | 1.0.112 | The only release with a real turn through the production adapter ([0127](decisions/0127-provider-origin-refresh-evidence.md)) |

## Checked without an account or a model turn

- Codex 0.180.0 (macOS arm64): protocol surface snapshot and `faifocode_codex_contract_tests`;
  `initialize`, an empty `thread/start` and MCP discovery through
  `tests/providers/codex/refresh-offline.py` with an empty `CODEX_HOME`. Its two empty-thread
  `thread/resume` steps answer `no rollout found`, so they prove nothing about resume.
- Copilot 1.0.100 and 1.0.112 (macOS arm64): `faifocode_copilot_contract_tests` records.
- Both, all six platforms: each npm file downloaded and its SHA-512 compared with npm's
  integrity. All native files of the macOS packages are validly signed by `2DC432GLL2` (Codex)
  or `VEKTX9H2N7` (Copilot).
- Windows signatures (Windows 10 x64, both architectures' files): everything is signed by
  "OpenAI OpCo, LLC" or "GitHub, Inc." except Codex's `rg.exe` (unsigned) and
  `vcruntime140.dll` (Microsoft). Both are pinned by digest. `--version` ran for the x64 files.
- Linux files carry no signature; the SHA-512 is the only check. They have not been run.

## Turning self-update off

| Agent | Setting | Source | Checked |
|---|---|---|---|
| Codex | `-c check_for_update_on_startup=false` | [configuration reference](https://learn.chatgpt.com/docs/config-file/config-reference) | 0.180.0 accepts it under `--strict-config`, which rejects an unknown key |
| Copilot | `--no-auto-update`, `COPILOT_AUTO_UPDATE=false` | [command reference](https://docs.github.com/en/copilot/reference/copilot-cli-reference/cli-command-reference) | see below |

Copilot's executable unpacks its program into a per-user cache (`COPILOT_CACHE_HOME`, on macOS
`~/Library/Caches/copilot`) and, without either setting, runs a newer release it finds there:
1.0.100 reported 1.0.112 after 1.0.112 had filled the cache. With either setting it reported
1.0.100. A downloaded copy therefore needs a setting on every start, the version check included.
The digest of the executable does not cover the unpacked program, which takes a further 190 to
250 MB per release.

## Licenses in the packages

- Codex: `package.json` says `Apache-2.0`; the archive holds notice files under
  `codex-resources/voice/`.
- Copilot: `LICENSE.md` (its own terms), `QuickJS.LICENSE.txt`, `rquickjs.LICENSE.txt`.

## Only a real run can tell

- Sign-in, the model list, and a turn: streaming, tool calls, approvals, interrupt, steer.
- Resuming a conversation that has history, after a change of version included.
- Codex 0.180.0 methods the daemon reads fields from, with real content in them.
- Copilot `session/load` with history at 1.0.100; on 1.0.112 it was run on macOS only.
- Either agent on Linux and Windows, and macOS x64.
