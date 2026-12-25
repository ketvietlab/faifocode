# FaifoEngine downloads agent tools after installation

Status: proposed. Not implemented.

Amends [0003](0003-desktop-bundle-and-daemon-upgrade.md) and
[0015](0015-provider-cli-versioning.md).

## Problem

A release carries Claude Code's native executable (317 to 350 MB unpacked) inside the Claude
sidecar, and leaves Codex, Cursor, Copilot and Antigravity for the user to find and install.
A new user meets an install command per agent, and the version they get is not one FaifoCode
was tested with.

All five agents are offered from the first release that downloads tools. The user asks for a
download once; the app fetches the exact tested version from the vendor's official host,
verifies it and runs it. Claude always runs the downloaded copy. For the other four a suitable
installation the user already has is used as it is. The list of tested versions ships with
each release, and a new list replaces the downloaded copies while keeping the previous one.

## Who downloads

FaifoEngine on the machine that runs the agent. It already finds and starts every provider,
and it exists without a Desktop on a Linux host. Desktop only asks for consent and shows
progress. Nothing is ever downloaded on one machine to run on another.

The editor, terminal, Git and Atlas work with no agent present. No part of startup waits for a
download.

## The download list

A resource built into FaifoEngine, beside `provider-compatibility.json`. It is never fetched
at run time, so it changes only with a release: on the Microsoft Store that means a Store
update.

```json
{
  "manifest_version": 1,
  "agents": {
    "claude": {
      "version": "2.1.354",
      "enabled_on": [],
      "platforms": {
        "macos-arm64": {
          "url": "https://registry.npmjs.org/@anthropic-ai/claude-agent-sdk-darwin-arm64/-/claude-agent-sdk-darwin-arm64-0.3.354.tgz",
          "format": "tar.gz",
          "size": 161000000,
          "unpacked_size": 340000000,
          "sha512": "<recorded when the version is tested>",
          "executable": "package/claude",
          "signer": "Q6L2SF6YDW"
        }
      }
    }
  }
}
```

- One version per agent. Platforms are `macos-arm64`, `macos-x64`, `linux-x64`, `linux-arm64`,
  `windows-x64` and `windows-arm64` (Claude also has Linux musl builds).
- `sha512` is recorded by whoever tests the version and is required on every entry. Where the
  vendor publishes a digest, the two must agree when the entry is written. The app never takes
  a digest from the network.
- `signer` is the macOS Team ID or Windows publisher to require, where the binary is signed.
- A test requires each version to be `tested` in the compatibility manifest, and Claude's to
  equal the `claudeCodeVersion` of the bundled Agent SDK.

### Switches

`enabled_on` names the operating systems (`macos`, `linux`, `windows`) on which this agent may
be downloaded. It is empty in a public build until that agent passed its tests on that system.
Enabling an agent on macOS enables nothing on Windows. A public build has no run-time override.
A development build (the same configure-time rule as
[dev agent updates](2026-12-15-dev-build-agent-updates.md)) accepts
`FAIFOCODE_AGENT_DOWNLOADS=claude,codex` for testing.

Where an agent is not enabled, FaifoCode behaves as before this decision: no download button or
prompt, detection of an installed CLI, and the setup instructions. Claude stays inside the
package on those systems. Where no agent is enabled, the agent tools page says this build does
not download agent tools on this system.

## Sources

Sizes are megabytes of the file downloaded, in the order macOS arm64, macOS x64, Linux x64,
Linux arm64, Windows x64, Windows arm64. "Run" means the file was downloaded, verified and
printed its version on macOS arm64 on 2026-12-25. Every other platform comes from registry
metadata, HTTP headers or vendor documentation and was not run.

| Agent | Source and pinning | Vendor digest | Size | Stops self-update | Checked |
|---|---|---|---|---|---|
| Claude 2.1.354 | npm `@anthropic-ai/claude-agent-sdk-<platform>@0.3.354` | npm SHA-512; the same binary is in Anthropic's signed release manifest | 161, 160, 166, 170, 169, 170 | `DISABLE_AUTOUPDATER`, `DISABLE_UPDATES` ([documented](https://code.claude.com/docs/en/setup)) | run |
| Codex 0.154.0 | npm `@openai/codex@0.154.0-<platform>` | npm SHA-512 | 117, 124, 130, 123, 142, 133 | config `check_for_update_on_startup=false` (in the configuration source; it only prompts) | run |
| Copilot 1.0.110 | npm `@github/copilot-<platform>@1.0.110` | npm SHA-512 | 139, 151, 147, 151, 134, 136 | `COPILOT_AUTO_UPDATE=false`, `--no-auto-update` ([documented](https://docs.github.com/en/copilot/reference/copilot-cli-reference/cli-command-reference)) | run |
| Cursor CLI | `downloads.cursor.com/lab/<version>/<os>/<arch>/agent-cli-package` | `.sha256`, missing before 2026.11.10 | 173, 181, 174, 172, 73, 72 | no documented way; a hidden `--disable-auto-update`. The `acp` command does not update (read from its code) | run: 2026.09.18, 2026.12.15, 2026.12.23 |
| Antigravity 1.6.4 | `storage.googleapis.com/antigravity-public/antigravity-cli/<version>-<build>/` | SHA-512 in the official manifest, latest version only | 114, 122, 133, 122, 335, 311 | `AGY_CLI_DISABLE_AUTO_UPDATE=true` ([documented](https://antigravity.google/docs/cli/troubleshooting)) | run: 1.6.4, 1.1.7 |

Older Cursor and Antigravity files were still served on 2026-12-25 (94 and 98 versions asked
for, all answered). Neither vendor states how long it keeps them. If a pinned file is gone,
the download fails with that reason and a later release names another tested version. The app
never substitutes the newest one.

## The download rule

Fetch the named file over HTTPS, verify it, extract it. FaifoCode never downloads a script and
runs it (`curl … | bash`, `irm … | iex`), never runs a package manager for these tools, and
runs no install hook from a package.

The install commands `ProviderReadiness.cpp` suggests stay as text the user may run themselves
where download is not enabled. Where it is enabled, the setup steps offer the download instead
of the command. The app does not run either command.

## Storage

`agent-tools/` inside the directory that holds the daemon's journal, readable by the owner
only, outside the replaceable application:

```
agent-tools/
  state.json                      consent, current and previous version per agent
  <agent>/<version>-<platform>/   one extracted copy and its file record
  staging/                        partial downloads and extractions
```

- On Windows this is under local application data, not roaming. The Store package turns off
  write virtualization ([Windows Store](2026-12-08-windows-store-msix.md)), so the files are
  the user's real files and outlive an uninstall. Settings offers to remove them.
- A headless daemon uses its own state directory. Two daemons with different state directories
  hold separate copies.

## Installing a version

1. Require consent for this agent on this machine (below).
2. Take the per-agent lock in `agent-tools/`.
3. Check free space for the archive, the unpacked tree and a margin.
4. Download to `staging/`, resuming a partial file with a range request. Follow redirects only
   to HTTPS.
5. Compare size and SHA-512. A mismatch deletes the file.
6. Extract into an empty staging directory. Reject absolute paths, `..`, links that leave the
   directory, and more bytes than `unpacked_size` allows.
7. Verify the code signature where `signer` is set.
8. Run `--version` with the self-update settings and require the listed version.
9. Record each file's SHA-256, size and time, rename the directory into place, then replace
   `state.json` atomically.

The switch takes effect at the next start of that provider's process. A running turn keeps its
directory. An idle long-running process (the Claude sidecar, Codex app-server) is reloaded when
no turn or background task of that provider runs, as the dev updater does today.

The previous version is kept. Cleanup removes other versions that no process runs from, and
all of `staging/` older than a day. "Use previous version" is offered for Codex, Cursor, Copilot
and Antigravity while that version is still supported. Claude has no such action: its
executable must match the Agent SDK in the app, so going back means going back to the earlier
app, which finds its version still there.

## Consent and unattended work

The first download of an agent on a machine needs an explicit action that names the vendor,
the host it comes from and the size: in a Desktop window connected to that engine, or
`faifoctl tools install <agent>`. It is stored per agent per machine.

After that, a release that names another version installs it on that machine without asking.

A turn started by a schedule, a team, another agent's message or the phone never starts a first
download. It fails with a "tool not installed on this machine" error that names the machine.

A remote machine without network access reports that and is not supported yet.

## Which copy runs

Claude: the downloaded copy where download is enabled, otherwise the bundled one. An explicit
`--claude` path remains the user's choice.

Codex, Cursor, Copilot, Antigravity, decided at every start:

1. an explicit executable path;
2. an installed CLI whose version is not `outdated` (newer than tested runs, with the existing
   warning);
3. the downloaded copy;
4. otherwise offer the download, or show the setup instructions where it is not enabled.

FaifoCode never updates, moves or configures the user's installation. It may update itself;
the version check at each start handles that. Copilot and Antigravity need `minimum` and
`tested` entries in the compatibility manifest first. An `agent` whose `--version` begins with
`grok ` is Grok Build, not Cursor CLI: it is skipped.

A downloaded copy runs with its self-update setting from the table. Before each start the
daemon compares the executable with the file record; a changed copy (self-update or damage) is
removed from use and installed again. These settings apply only to the downloaded copy, though
commands the agent runs inherit its environment.

A downloaded copy uses the user's usual sign-in and configuration folders. Sign-in commands
shown to the user name its full path, because it is not on `PATH`.

The Cursor switch stays off on a system until a test shows the downloaded CLI leaves the
user's own installation alone. It shares the user's Cursor configuration folder, and its
startup can rewrite links in `~/.local/bin` according to records found there (read from its
code, not observed). If so, it needs its own configuration folder, and sign-in must be tested
with it.

## The Claude sidecar

The sidecar JavaScript and its production packages, including
`@anthropic-ai/claude-agent-sdk`, stay in the app. On a system where Claude download is
enabled, the platform package holding the executable is left out and the daemon passes the
downloaded path as the SDK's `pathToClaudeCodeExecutable`.

After an app update the new SDK needs the new executable. Until it is downloaded, Claude turns
do not start and say why; an update taken offline leaves Claude unavailable until the network
returns. An older executable is not used: the SDK gates features on the executable's version,
and that combination is untested.

## Relation to dev agent updates

[Dev agent updates](2026-12-15-dev-build-agent-updates.md) remain a development-only way to run
ahead of the list. Its rule for releases holds: they never run an Agent SDK other than the one
built with them, and never change a user's installed CLIs. What changes is that a release now
installs its own copies of the agent executables, and that the signed sidecar may no longer
contain Claude's.

`AgentUpdater` never touches `agent-tools/`, and in a development build it skips an agent for
which downloads are enabled, so one agent never has two update mechanisms. The downloader
reuses its rule for waiting on idle providers.

## Failures

| Situation | Behaviour |
|---|---|
| Network lost during download | Keep the partial file, offer retry, resume |
| Digest or size mismatch | Delete, report, do not retry by itself |
| Disk full | Check before download; on failure remove staging; current version untouched |
| Two processes installing | Per-agent lock; the second waits or reports "in progress" |
| Quit during download or switch | Staging is ignored and cleaned; `state.json` names the old or the new version, never a partial one |
| Update while a turn runs | Install beside it; switch when the provider is idle |
| Proxy | Use system proxy settings and `HTTPS_PROXY`; report the proxy in the error. The daemon has no proxy handling today |
| TLS unavailable in the daemon | Report it; `--check-runtime` already shows it |
| Remote machine offline | Report on that machine; not supported yet |
| File changed after installation | Detected by the file record before start; reinstall |
| Bad new version | A copy that fails step 8 is not switched to; later, "use previous version", except Claude |
| Gatekeeper | The daemon's downloads are expected to carry no quarantine mark, so the signature check in step 7 is FaifoCode's own (not tested in a signed release) |
| Antivirus blocks or removes the file | Report that security software may have blocked it; retry on request (not tested) |

The file record detects damage and self-update. It does not stop a hostile process running as
the same user, which can rewrite both.

## Fallback: a user-installed Claude Code (assessed only)

The SDK would still come from the app and be given the user's `claude` through
`pathToClaudeCodeExecutable`. The SDK documentation says its version tracks the CLI's: with an
older CLI, newer options are ignored and newer message fields are missing, which could include
behaviour the sidecar depends on for permissions and review restrictions. Detection is
`claude --version` against the sidecar's `claudeCodeVersion`. It needs discovery on three
systems, a compatibility entry with a minimum, feature gating and sidecar tests against more
than one CLI version: one task of medium size. None of this was run.

## Work

1. **Downloader and Claude.** The list and its test, the store, verification, consent state,
   daemon protocol (`tools.status`, `tools.install`, `tools.rollback`, `tools.remove`, progress
   events, behind a minor protocol version), `faifoctl tools`, proxy support, the SDK
   executable path. Packaging unchanged.
2. **Interface.** Consent, progress, the agent tools page, setup steps, the no-agent state,
   remote machines.
3. **Remove Claude from the package**, per enabled system. Touches sidecar staging, the macOS
   bundle and signature checks, the Linux daemon archive and the signed SSH runtime
   ([0124](0124-consented-ssh-daemon-installation.md)), and Windows MSIX packaging. Their
   packaging tests change and run on Linux and Windows.
4. **Codex, Cursor, Copilot, Antigravity.** Compatibility entries, copy selection, self-update
   settings, Cursor isolation and Grok detection. Discovery and launch are tested on all three
   systems, including npm command shims on Windows.

Each agent's switch is turned on per system in a later change, with its test evidence.

## Not covered

Grok Build as a provider, offline installation, downloads started from the phone, and agent
tools shared between users of one machine.
