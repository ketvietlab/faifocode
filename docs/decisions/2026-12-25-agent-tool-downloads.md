# FaifoEngine downloads agent tools after installation

Status: not followed (2026-12-25). Nothing of it is in FaifoCode. For Claude see
[Claude runs from a pair the user installs](2026-12-25-claude-user-installed-pair.md); the
other agents stay installed by the user.

The app no longer downloads or updates agent tools:

- **Machinery FaifoEngine would have to own.** Fetching, verifying, extracting, switching
  versions atomically, locking between processes, holding a copy while a turn runs, rolling
  back and cleaning up, on three systems. Building it for Claude alone took several thousand
  lines, and review found faults in the life of the copy in use.
- **Unseen changes on the user's machine.** A new list in a release would have fetched
  hundreds of megabytes on its own, through whatever network and security software the
  machine has, with failures the user could only retry. A command run in the user's terminal
  shows what is installed, where, and why it failed, and uses their own proxy and registry
  settings.
- **A package manager already does it.** npm fetches, checks integrity and lays out the two
  Claude packages in seconds. The app only has to check what it is about to run.

The text below is kept as a record of the design.

Amends [0003](0003-desktop-bundle-and-daemon-upgrade.md),
[0015](0015-provider-cli-versioning.md), [Windows Store](2026-12-08-windows-store-msix.md) and
[dev agent updates](2026-12-15-dev-build-agent-updates.md).

## Problem

A release carries Claude Code's native executable (317 to 350 MB unpacked) inside the Claude
sidecar, and leaves Codex, Cursor, Copilot and Antigravity for the user to find and install.
A new user meets an install command per agent, and the version they get is not one FaifoCode
was tested with.

This design covers all five agents. Each one is switched on by itself, per operating system.
The user asks for a download once; the app fetches the exact tested version from the vendor's
official host, verifies it and runs it. Claude Code and the Claude Agent SDK are downloaded
together, as one pair, and Claude always runs a downloaded pair. For the other four a suitable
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
      "sdk": {
        "version": "0.3.354",
        "url": "https://registry.npmjs.org/@anthropic-ai/claude-agent-sdk/-/claude-agent-sdk-0.3.354.tgz",
        "format": "tar.gz",
        "size": 1716473,
        "unpacked_size": 6000000,
        "sha512": "<recorded when the pair is tested>",
        "tree_sha256": "<of the unpacked package>"
      },
      "platforms": {
        "macos-arm64": {
          "url": "https://registry.npmjs.org/@anthropic-ai/claude-agent-sdk-darwin-arm64/-/claude-agent-sdk-darwin-arm64-0.3.354.tgz",
          "format": "tar.gz",
          "size": 160515755,
          "unpacked_size": 340000000,
          "sha512": "<recorded when the pair is tested>",
          "tree_sha256": "<of the unpacked package>",
          "executable": "claude",
          "executable_sha256": "<of the extracted executable>",
          "signers": ["Q6L2SF6YDW"],
          "pinned_files": []
        }
      },
      "also_supported": []
    }
  }
}
```

- One version per agent is downloaded. Claude's `also_supported` holds older pairs, each with
  the same fields, that may still run ([below](#the-claude-pair)). Platforms are
  `macos-arm64`, `macos-x64`, `linux-x64`, `linux-arm64`, `windows-x64` and `windows-arm64`
  (Claude also has Linux musl builds).
- `sha512` is recorded by whoever tests the version and is required on every entry. The app
  never takes a digest from the network.
- `executable_sha256` is the digest of the extracted executable, recorded with `sha512` and
  checked before every start (below).
- `tree_sha256`, on both Claude packages, is one SHA-256 over the path, size and SHA-256 of
  every file in the unpacked package, in path order. A changed, missing or added file changes
  it, and a package with a link is rejected. The SDK's JavaScript is not code-signed, so this
  is its check after installation.
- `signers` lists the macOS Team IDs or Windows publishers the vendor signs its native code
  with (install step 7).
- A test requires each version to be `tested` in the compatibility manifest, and the current
  Claude pair's SDK version to be the one the sidecar's `package.json` pins.

### Pinned files

`pinned_files` is a field of each entry under `platforms`. It names the files that are checked
by digest besides the executable: unsigned native files (install step 7) and Cursor's Node and
entry script. Each item is a path relative to the extracted directory and the SHA-256 of that
file; the list is empty when there is nothing to name:

```json
"pinned_files": [
  { "path": "<relative path of the file>", "sha256": "<of that file>" }
]
```

### Recording a tested version

Whoever adds or changes an entry downloads the file from the listed URL, checks it against
every vendor source in this table, checks the signature of its native code, and only then
records the SHA-512 of those bytes. A failed check means no entry.

| Agent | Checked when the entry is written | macOS signer |
|---|---|---|
| Claude | npm integrity of both packages; the SDK's `claudeCodeVersion` equals the executable's version; the executable's SHA-256 in Anthropic's release `manifest.json`, after `manifest.json.sig` verifies against the [documented key](https://code.claude.com/docs/en/setup) (fingerprint `31DD DE24 DDFA B679 F42D 7BD2 BAA9 29FF 1A7E CACE`) | `Q6L2SF6YDW` (Anthropic) |
| Codex | npm integrity | `2DC432GLL2` (OpenAI) |
| Copilot | npm integrity | `VEKTX9H2N7` (GitHub) |
| Cursor CLI | the `.sha256` beside the file | `DCNK4UB866` (Anysphere); the bundled Node is `HX7739G8FX` (Node.js Foundation) |
| Antigravity | SHA-512 in the official manifest, which lists only the latest version | `EQHXZ8M8AV` (Google) |

These identities and the Claude manifest signature (2.1.354) were checked on macOS arm64. On
Windows 10, `claude.exe` was found signed by "Anthropic, PBC", and in Codex 0.180.0
`codex.exe` and four other executables by "OpenAI OpCo, LLC" while `rg.exe` is unsigned; the
listed Codex 0.154.0 and the other agents were not measured. On Linux the SHA-512 is the only
check the app makes on a download.

### Switches

`enabled_on` names the operating systems (`macos`, `linux`, `windows`) on which this agent may
be downloaded. It is empty in a public build until that agent passed its tests on that system.
Enabling an agent on macOS enables nothing on Windows. A switch is turned on for a system only
after that agent was downloaded, verified, started and signed in on a real machine of that
system. Evidence is per architecture: one that has not been run has no entry in `platforms` in
a public build, even when its operating system is on. Only macOS arm64 downloads have been run
so far, so macOS x64, Linux and Windows are all untried. A public build has no run-time
override.
A development build (the same configure-time rule as
[dev agent updates](2026-12-15-dev-build-agent-updates.md)) accepts
`FAIFOCODE_AGENT_DOWNLOADS=claude,codex` for testing.

Before Linux is switched on, that is shown separately for the desktop app, for a systemd user
service and for a machine installed over SSH.

Where an agent is not enabled, FaifoCode behaves as before this decision: no download button
or prompt, detection of an installed CLI, and the setup instructions. The Agent SDK and Claude
Code stay inside the package on those systems. Where no agent is enabled, the agent tools page
says this build does not download agent tools on this system.

The entry is chosen by the architecture of the running FaifoCode build, not of the machine: an
x64 build running under emulation on ARM64 takes the x64 entry. Where the system is on but
that architecture has no entry, the agent behaves as not enabled and the page says FaifoCode
does not download it for this computer, naming the platform. A package for such a platform
keeps the Agent SDK and Claude Code inside.

## Sources

Sizes are megabytes of the file downloaded, in the order macOS arm64, macOS x64, Linux x64,
Linux arm64, Windows x64, Windows arm64. "Run" means the file was downloaded, verified and
printed its version on macOS arm64 on 2026-12-25. Every other platform comes from registry
metadata, HTTP headers or vendor documentation and was not run.

| Agent | Source and pinning | Vendor digest | Size | Stops self-update | Checked |
|---|---|---|---|---|---|
| Claude 2.1.354 | npm `@anthropic-ai/claude-agent-sdk@0.3.354` (1.7 MB) and `@anthropic-ai/claude-agent-sdk-<platform>@0.3.354` | npm SHA-512; SHA-256 of the same binary in Anthropic's signed release manifest | 161, 160, 166, 170, 169, 170 | `DISABLE_AUTOUPDATER`, `DISABLE_UPDATES` ([documented](https://code.claude.com/docs/en/setup)) | run |
| Codex 0.154.0 | npm `@openai/codex@0.154.0-<platform>` | npm SHA-512 | 117, 124, 130, 123, 142, 133 | config `check_for_update_on_startup=false` (in the configuration source; it only prompts) | run |
| Copilot 1.0.110 | npm `@github/copilot-<platform>@1.0.110` | npm SHA-512 | 139, 151, 147, 151, 134, 136 | `COPILOT_AUTO_UPDATE=false`, `--no-auto-update` ([documented](https://docs.github.com/en/copilot/reference/copilot-cli-reference/cli-command-reference)) | run |
| Cursor CLI | `downloads.cursor.com/lab/<version>/<os>/<arch>/agent-cli-package` | `.sha256`, missing before 2026.11.10 | 173, 181, 174, 172, 73, 72 | no documented way; a hidden `--disable-auto-update`. The `acp` command does not update (read from its code) | run: 2026.09.18, 2026.12.15, 2026.12.23 |
| Antigravity 1.6.4 | `storage.googleapis.com/antigravity-public/antigravity-cli/<version>-<build>/` | SHA-512 in the official manifest, latest version only | 114, 122, 133, 122, 335, 311 | `AGY_CLI_DISABLE_AUTO_UPDATE=true` ([documented](https://antigravity.google/docs/cli/troubleshooting)) | run: 1.6.4, 1.1.7 |

Older Cursor and Antigravity files were still served on 2026-12-25 (94 and 98 versions asked
for, all answered). Neither vendor states how long it keeps them. If a pinned file is gone,
the download fails with that reason and a later release names another tested version. The app
never substitutes the newest one.

### Node for Claude

The sidecar needs Node 22 or later. The one source for that minimum is `engines.node` in the
sidecar's `package.json`. The desktop packages have the browser runtime's Node; the Linux
daemon package carries none, and `ClaudeAdapter::findNode()` then looks at
`FAIFOCODE_CLAUDE_NODE` and at `node` on `PATH`. Before it offers or starts a Claude
download, the engine finds Node and checks its version. Without one it downloads nothing and
says which Node version is needed, in Desktop, in `faifoctl tools status` and in the turn
error. Over SSH the `PATH` is that of a non-interactive session, so a Node that `nvm` sets up
in `.bashrc` is usually not seen. FaifoCode does not download Node in this design.

## The download rule

Fetch the named file over HTTPS, verify it, extract it. FaifoCode never downloads a script and
runs it (`curl … | bash`, `irm … | iex`), never runs a package manager for these tools, and
runs no install hook from a package.

Today the app shows install commands for the user to run themselves, on Windows in the
`irm … | iex` form for Claude and Cursor, and Windows support in progress adds the same form for
Antigravity. They stay as text where download is not enabled, and the
app does not run them. Enabling download for an agent on a system replaces every place that
shows that agent's install command there with the download action, not only the readiness
value: `ProviderReadiness.cpp`, `ModelPicker.qml`, `ProviderSetupGuide.cpp` (and
`CopilotSetupGuide.cpp`), and the install hints inside provider error messages
(`CursorAdapter.cpp`, `AntigravityAdapter.cpp`, `CodexAppServerProcess.cpp`).

## Storage

`agent-tools/` inside the directory that holds the daemon's journal, readable by the owner
only, outside the replaceable application. Mode 0700 gives that on macOS and Linux. It has no
effect on Windows, where the engine sets a protected DACL for the current user and checks it
(`privateToCurrentUser` in `NativeJobWindows.cpp` checks that shape; not run for this folder):

```
agent-tools/
  state.json                      consent, current and previous version per agent
  <agent>/<version>-<platform>/   one extracted copy and its file record
  claude/<sdk version>-<platform>/node_modules/@anthropic-ai/
                                  one pair: claude-agent-sdk and claude-agent-sdk-<platform>
  staging/                        partial downloads and extractions
```

By default that is:

| Installation | `agent-tools/` |
|---|---|
| macOS | `~/Library/Application Support/Ketsuite/FaifoCode/daemon/agent-tools/` |
| Windows, MSIX | `%LOCALAPPDATA%\Ketsuite\FaifoCode\daemon\agent-tools\` |
| Linux, deb | `~/.local/share/Ketsuite/FaifoCode/daemon/agent-tools/` |
| Linux, AppImage | `~/.local/share/Ketsuite/FaifoCode/daemon/agent-tools/` |
| Linux, headless daemon | `~/.local/share/Ketsuite/FaifoCode/daemon/agent-tools/` of the account that runs it |
| Machine reached over SSH | `~/.local/share/Ketsuite/FaifoCode/daemon/agent-tools/` of the SSH account, on that machine |

On Linux the directory follows the journal: `FAIFOCODE_DAEMON_STATE` if set, else
`FAIFOCODE_DAEMON_DATA_DIR`, else `XDG_DATA_HOME`, else `~/.local/share`. The shipped
`faifoengine.service` sets `FAIFOCODE_DAEMON_DATA_DIR`, so under systemd `XDG_DATA_HOME` has no
effect; the directory is changed in `~/.config/faifocode/daemon.env`. The SSH installer refuses
a data directory outside the home directory or on another filesystem than
`~/.local/opt/faifocode`. The copies belong to one user. Removing a deb package or deleting an
AppImage leaves them.

FaifoCode's Linux builds link glibc, so the list carries only the glibc builds of each agent;
musl systems are not supported. On a filesystem mounted `noexec`, step 9 below fails: the error
names the folder and says programs cannot run from it. Moving the data directory to another
filesystem moves the conversations with it, not only the tools. Not tested.

- On Windows this is under local application data, not roaming. The Store package turns off
  write virtualization ([Windows Store](2026-12-08-windows-store-msix.md)), so the files are
  the user's real files and outlive an uninstall. Settings offers to remove them.
- A headless daemon uses its own state directory. Two daemons with different state directories
  hold separate copies.

### Disk space

Unpacked on macOS arm64, one version of each: Claude 340 MB, Codex 290 MB, Copilot 200 MB,
Cursor 590 MB, Antigravity 320 MB, together about 1.7 GB, and about 3.5 GB with a previous
version of each. An install also needs the archive beside the unpacked tree for a while, up to
about 0.8 GB free. Other platforms have not been measured.

Settings shows the space `agent-tools/` uses and has a button that deletes the previous
versions, Claude's included.

## Installing a version

1. Require consent for this agent on this machine (below).
2. Take the per-agent lock in `agent-tools/`.
3. Check free space for the archive, the unpacked tree and a margin.
4. Download to `staging/`, resuming a partial file with a range request. Follow redirects only
   to HTTPS.
5. Compare size and SHA-512. A mismatch deletes the file.
6. Extract into an empty staging directory. Reject absolute paths, `..`, links that leave the
   directory, and more bytes than `unpacked_size` allows.
7. Where `signers` is set, require the main executable to be validly signed by one of them
   when the vendor signs it. Every other native executable or library must be signed by one of
   them or be named with its SHA-256 in `pinned_files`; an unsigned file that is not listed is
   refused. If the certificate's revocation status cannot be looked up, as on a machine that
   cannot reach the issuer, accept the signature, because the bytes already match the list; a
   certificate known to be revoked is refused. The revocation rule has not been run.
8. Before anything from the archive runs, require the executable to match `executable_sha256`,
   each file in `pinned_files` to match its SHA-256 and each package with a `tree_sha256` to
   match it.
9. Run `--version` with the self-update and isolation settings and require the listed version.
10. Record each file's SHA-256, size and time, rename the directory into place, then replace
    `state.json` atomically. Security software may still hold a file just after it ran, so the
    rename is retried for a limited time before an error is reported (not run on Windows).

For Claude, steps 3 to 8 cover both packages before step 9, and `state.json` changes once, so a
pair is installed, switched and removed as a whole.

`state.json` names the directory in use. Installing a version again while that copy is running
uses a new directory with a suffix, because Windows is expected to refuse to delete or rename a
running executable (not run). The old directory is removed when no process uses it. The rule is
the same on every system.

The switch takes effect at the next start of that provider's process. A running turn keeps its
directory. An idle long-running process (the Claude sidecar, Codex app-server) is reloaded when
no turn or background task of that provider runs, as the dev updater does today.

### Check before each start

The executable of the current version is hashed and compared with `executable_sha256` in the
app's list, which cannot be edited together with the file as the record beside it can. Claude's
two packages are compared with their `tree_sha256` there, for the current pair and for an older
one in `also_supported`. The previous version of another agent, whose digest the new list no
longer names, is compared with its record. So are the other files: by size and time, and by
digest when either differs. A mismatch takes the copy out of use and installs it again.

The executables are 150 to 340 MB. Hashing runs off the main thread (about 0.25 s for 340 MB
on Apple Silicon with the file cached; a cold read and antivirus scanning were not measured).
Within one engine run the result is reused while the path, size, modification time and inode
(file ID on Windows) are unchanged.

Cursor's executable is a shell script that starts a bundled Node on JavaScript files. Its entry
also pins that Node and the entry script, in `pinned_files` (path and SHA-256); the remaining
files are covered by the record only.

### Previous version

The previous version is kept. Cleanup removes other versions that no process runs from, and
all of `staging/` older than a day. "Use previous version" is offered for every agent while
that version is still supported, and for Claude that means its pair is in the app's list. The
choice holds until a list names a different version of that agent.

### While the app updates

On Windows the engine can be held for a Store update by `daemon.stop_for_update`. While it is
held it starts no download, runs no `--version` and switches no directory. A download in
progress does not count as running work and does not block the update: it stops, keeps the
partial file and resumes afterwards. A turn waiting for a download does count. None of this has
been run.

## Consent and unattended work

The first download of an agent on a machine needs an explicit action that names the vendor,
the host it comes from and the size, with a link to the vendor's terms of use: in a Desktop
window connected to that engine, or `faifoctl tools install <agent>`. It is stored per agent
per machine.

After that, a release that names another version installs it on that machine without asking.
The consent says so before the user agrees: from now on, when a new FaifoCode version changes
the tested version, this machine downloads it without asking again. `faifoctl tools install`
prints the same before it downloads.

A turn started by a schedule, a team, another agent's message or the phone never starts a first
download. It fails at once with a "tool not installed on this machine" error that names the
machine.

For an agent already consented to on that machine, a turn that finds no usable copy while the
new version is downloading waits, and shows that it is waiting for the download and how far it
is. If no download is running, the turn starts one attempt. It fails when the attempt fails or
after ten minutes of waiting; the download itself goes on. After a digest mismatch turns fail
at once.

### Upgrading from a release that carried Claude

Someone who upgrades to the first package without Claude has never been asked, so Claude is
gone until they agree. That is never silent:

- Desktop asks when it opens, before a turn needs it.
- A headless engine writes a log line at start naming the missing tool and
  `faifoctl tools install claude`; `faifoctl tools status` and the error of every Claude turn
  say the same. Turns from schedules and teams fail until someone agrees.
- The SSH upgrade review ([0124](0124-consented-ssh-daemon-installation.md)) offers it as a
  separate choice, naming vendor, host, size and terms. After the new daemon runs, Desktop
  asks that engine to install, which records the consent there. It is not part of the signed
  daemon artifact, and a failed tool download does not roll the daemon back.

A remote machine without network access reports that and is not supported yet.

## Which copy runs

Claude: a downloaded pair where download is enabled, otherwise the bundled one. No option
names a Claude executable today (`--claude` is the path of the sidecar).

Codex, Cursor, Copilot, Antigravity, decided at every start:

1. an explicit executable path;
2. an installed CLI whose version is not `outdated` (newer than tested runs, with the existing
   warning);
3. the downloaded copy;
4. otherwise offer the download, or show the setup instructions where it is not enabled.

Settings shows, for each agent, whether the user's installation or the downloaded copy is in
use, with its version.

FaifoCode never updates, moves or configures the user's installation. It may update itself;
the version check at each start handles that. Copilot and Antigravity need `minimum` and
`tested` entries in the compatibility manifest first.

A downloaded copy runs with its self-update setting from the table. Before each start the
daemon compares the executable with the file record; a changed copy (self-update or damage) is
removed from use and installed again. These settings apply only to the downloaded copy, though
commands the agent runs inherit its environment.

A downloaded copy uses the user's usual sign-in and configuration folders, except Cursor
(below). Sign-in commands shown to the user name its full path, because it is not on `PATH`.

## Cursor

Everything specific to Cursor is in this section, the Cursor rows of the tables and its list
entry, so it can change without touching the rest of the design.

This design offers Cursor CLI and runs only its `acp` command. The list pins a version
by its URL, as above.

Another tool can own the name `agent`: Grok Build takes it, while `cursor-agent` can still be
Cursor CLI. After running Grok Build's installer over Cursor CLI in a throwaway home directory
(macOS arm64), `agent` led to Grok Build and `cursor-agent` still to Cursor CLI, and
`cursor-agent update --channel cursor` reported success without giving `agent` back, so
FaifoCode does not suggest that command as a repair. A switch made by Cursor CLI itself was not
run. Telling the two apart in a user's installation is a separate fix, not part of this work.

**The downloaded copy must not create, change or remove anything in `~/.local/bin` or in the
user's Cursor CLI version folder.** Its startup can rewrite those links according to switch
records in its configuration folder (read from its code, not observed). Every start of it,
including the `--version` of install step 9, therefore runs with `CURSOR_CONFIG_DIR` set to a
folder under `agent-tools/`, where none of the user's records are.

The cost: the downloaded copy does not see the user's Cursor CLI settings, and an existing
sign-in may not carry over, so the user may have to sign in once more for FaifoCode. Whether
the sign-in carries over has not been tested on any system. A user whose own installation is
suitable is unaffected, because that copy is the one used.

On Windows a user's Cursor CLI lives in `%LOCALAPPDATA%\cursor-agent` and starts through
`agent.cmd` or `agent.ps1`, and its installer edits the user's `PATH`.

The switch stays off on a system until this passes there: in a throwaway home directory that
holds a user's Cursor CLI installation and a switch record, run the downloaded copy's
`--version` and an `acp` session with the isolation setting, and compare `~/.local/bin` and the
version folder, names, link targets and file digests, before and after; on Windows compare
`%LOCALAPPDATA%\cursor-agent` and the user `PATH` in the registry. Any difference fails.

## The Claude pair

The Agent SDK and the Claude Code executable always have matching versions, change and go back
together, and both leave the package. On a system where Claude download is enabled, the app
keeps FaifoCode's own sidecar files (`index.mjs` and the modules beside it) and no
`node_modules`.

Of the 110 packages in the sidecar's lock, two are downloaded: the SDK and the platform package
for the running build. The SDK declares three peer dependencies (`@anthropic-ai/sdk`,
`@modelcontextprotocol/sdk` and `zod`), which with their own dependencies are the rest of the
lock apart from the other platforms. They are neither shipped nor downloaded: the SDK's main
entry, the only one the sidecar imports, imports Node built-ins only. Its `./core` entry does
import two of them and is not used. The real-pair test below runs with only the two packages
present, so an SDK release that needs another package fails it.

A bare `import "@anthropic-ai/claude-agent-sdk"` looks upward from the sidecar's own folder and
does not find a package outside it. The daemon therefore passes the pair's folder to the
sidecar, which resolves the SDK from there (`createRequire`) and imports the resolved file, and
passes the executable as `pathToClaudeCodeExecutable`. Both are new work; where download is not
enabled the sidecar keeps the bare import. `ProviderCompatibility.cpp`, which reads the SDK and
Claude Code versions beside the sidecar, reads them from the pair in use.

This was run on macOS arm64 with the packages of 0.3.354 in a temporary folder, a script in
another folder, Node 24.14.1 (not the Node the app ships), network and Keychain denied and an
empty home directory. The bare import failed; the resolved import loaded; the CLI started and
completed the SDK's initialization both with `pathToClaudeCodeExecutable` and with the SDK
finding it beside itself. No sign-in was used and no turn was run.

`ClaudeAdapter::sidecarLooksRunnable()` is true today when the sidecar has only its
`runtime.json` or an SDK folder. The downloader work has to change that: where download is
enabled, Claude is reported ready only with Node and both packages of one pair present and
verified.

### After an app update

The list names the current pair and, in `also_supported`, older pairs that this build's sidecar
still works with. When the current pair is not installed yet but one of those is, turns run on
it while the new one downloads, and the interface says a newer version is downloading. Offline,
they keep running on it. The same entries make "Use previous version" possible.

An older pair is listed only after the sidecar's contract test passes with its real packages.
That test does not exist: the sidecar tests today put a stand-in in place of the SDK. It has
to load a real pair from an outside folder and cover the permission callback, review
restrictions, background tasks, compaction, resume and fork, including a conversation created
with the current pair and continued with the older one (the older one may not read it),
against a local stand-in for the API so that it needs no account and uses no quota; whether
Claude Code works against one has not been tried. The current pair has to pass it too. Until
a pair has, it is not listed.

With no listed pair installed, as on the first download or after skipping several releases,
Claude turns wait as above and then fail with the reason, and an update taken offline leaves
Claude unavailable until the network returns. A pair the list does not name is never run.

While no usable pair is present, the interface says that Claude is downloading, with its
progress, or that it is waiting for the network to download it. Both are states of their own,
worded and styled apart from a failure; an error is shown only when an attempt fails for
another reason or a turn gives up. While the state is waiting for the network, the engine
tries the download again by itself at intervals, so it starts once the network is back.

## Relation to dev agent updates

[Dev agent updates](2026-12-15-dev-build-agent-updates.md) remain a development-only way to run
ahead of the list. One of its rules for releases is replaced: a release no longer runs only
the Agent SDK built with it. Where download is enabled it runs a downloaded SDK and Claude Code
pair that its own list names, and no other. The rule that releases never change a user's
installed CLIs stands.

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
| App updated, a listed older Claude pair is installed | Turns run on it while the new pair downloads, or while offline |
| App updated, no usable copy, still downloading | Turns of a consented agent wait, up to ten minutes, showing why |
| App updated, no usable copy, no network | Shown as waiting for the network to download the tool, not as an error; turns fail as above |
| Upgrade from a release that carried Claude | No consent yet: Desktop asks; the engine log, `faifoctl` and turn errors name the command; the SSH upgrade review can offer it |
| Folder mounted `noexec` | Report the folder; only moving the whole data directory, conversations included, helps (not tested) |
| No Node, or one older than 22 | No Claude download is offered or started; Desktop, `faifoctl tools status` and the turn error name the version needed |
| Update while a turn runs | Install beside it; switch when the provider is idle |
| Proxy | Use system proxy settings and `HTTPS_PROXY`; report the proxy in the error. The daemon has no proxy handling today. Known limit: a systemd daemon does not see `HTTPS_PROXY` from a shell profile, only from `daemon.env`, and the SSH installer refuses to manage an installation that has that file |
| TLS unavailable in the daemon | Report it; `--check-runtime` already shows it |
| Remote machine offline | Report on that machine; not supported yet |
| File changed after installation | Detected before start, by the list's digests or the file record; reinstall |
| Bad new version | A copy that fails step 8 or 9 is not switched to; later, "use previous version" |
| Gatekeeper | The daemon's downloads are expected to carry no quarantine mark, so the signature check in step 7 is FaifoCode's own (not tested in a signed release) |
| The system or security software blocks the start | The file is present and unchanged but does not run: report that it was blocked and do not download it again by itself. Smart App Control exists only on Windows 11 and has not been tried |
| Security software removes the file | The file is gone: say that it disappeared and may have been removed by security software; reinstall on request (not tested) |

These checks detect damage, self-update and a replaced file. They do not stop a hostile
process running as the same user: it can change a file between check and start, keep the size
and time of a file that is checked only against its record, or rewrite the previous version of
an agent other than Claude together with its record.

## Fallback: a user-installed Claude Code (assessed only)

The SDK would be downloaded alone, or come from the package where download is not enabled, and
be given the user's `claude` through `pathToClaudeCodeExecutable`. That gives up the matching
pair. The SDK documentation says its version tracks the CLI's: with an older CLI, newer options
are ignored and newer message fields are missing, which could include behaviour the sidecar
depends on for permissions and review restrictions. Detection is `claude --version` against the
SDK's `claudeCodeVersion`. It needs discovery on three systems, a compatibility entry with a
minimum, feature gating and contract tests against more than one CLI version: one task of medium
size. None of this was run.

## Work

1. **Downloader and Claude.** The list and its test, the store, verification, consent state,
   daemon protocol (`tools.status`, `tools.install`, `tools.rollback`, `tools.remove`,
   progress events, behind a minor protocol version), `faifoctl tools`, proxy support, the
   sidecar loading the SDK from the pair's folder, the Node check, readiness that requires a
   verified pair, the executable path, versions read from the pair, the real-pair contract
   test, waiting turns, the hold during a Store update, and bringing the Node version in [the
   Linux daemon document](../linux-headless-daemon.md) in line with the sidecar's `engines`.
   Packaging unchanged. 2. **Interface.** Consent (including that later tested versions
   download without asking), progress, downloading and waiting-for-network states distinct
   from errors, the agent tools page, setup steps, every install command of an enabled agent
   replaced by the download action, the no-agent state, the upgrade question, disk space,
   which copy is in use, remote machines, a newer Claude downloading behind the older pair,
   the missing-Node message, blocked and disappeared copies. 3. **Remove Claude from the
   package**, per enabled system: the Agent SDK, its executable and the rest of the sidecar's
   `node_modules`. Touches sidecar staging, the macOS bundle and signature checks, the Linux
   daemon archive and the signed SSH runtime
   ([0124](0124-consented-ssh-daemon-installation.md)), Windows MSIX packaging,
   `ProviderCompatibility.cpp` and `packaging/components.json`. The SBOM and third-party
   notices change with what the packages hold. Each package gets a check that it holds
   neither the SDK nor the executable where download is enabled for that system. Their
   packaging tests change and run on Linux and Windows. 4. **Codex, Cursor, Copilot,
   Antigravity.** Compatibility entries, copy selection, self-update settings, Cursor
   isolation with its throwaway-home test. Discovery and launch are tested on all three
   systems, including npm command shims on Windows.

Each agent's switch is turned on per system in a later change, with its test evidence.

## Not covered

Grok Build, which would be a separate provider and is outside this design; offline
installation, downloads started from the phone, and agent tools shared between users of one
machine.
