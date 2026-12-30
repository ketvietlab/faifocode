# Linux headless daemon

FaifoCode 0.1.29 can build and install the private daemon independently of Desktop.
The Linux server owns provider processes, repositories, the durable SQLite journal,
session keys and approval decisions. iOS and a remote Desktop client communicate
through Control v2. Nothing connects to the local Unix socket over the network;
a Desktop on the user's own SSH access reaches it only through SSH (ADR 0119).
The daemon opens outbound HTTPS and WebSocket connections to the hosted service; this
topology needs no inbound TCP port or display server.

The Qt remote-client backend is implemented in `faifocode_remote_control`. Desktop
and daemon reuse the private `faifocode_control_crypto` target for keys and credentials;
the client target does not depend on provider/session-host runtime code. Desktop
UI/composition is deliberately deferred: the current Desktop still attaches to its
local daemon. Android remains the existing v1 preview; accepting `android` in the
v2 pairing protocol does not migrate that application.

## Build and stage

Use CMake 3.24+, Ninja, a C++20 compiler, OpenSSL 3 and Qt 6.11+ Core, Concurrent,
Gui, Network, DBus, Sql and WebSockets. Gui supplies image decoding; Widgets, QML,
WebView, `core/` and an X server are not needed for the headless
target. Tests additionally require Qt Test. Node stages the Claude sidecar, FaifoCode's own
files only, and the browser runtime. Staging the browser runtime needs a build-host Node 22+
and network (the pinned Node.js archive from nodejs.org and the npm packages); it is on by
default for a Release build and off otherwise. `-DFAIFOCODE_BUNDLE_BROWSER_RUNTIME=OFF`
leaves it out, and the build then needs no network. `-DFAIFOCODE_BUNDLE_CLAUDE=ON` adds the Claude Agent SDK and
Claude Code to a development build, which cannot be packaged.

At run time the Claude sidecar needs **Node 22 or later**: `FAIFOCODE_CLAUDE_NODE`, or `node`
on FaifoEngine's `PATH`. It runs the Claude Agent SDK and Claude Code that the user installs
under `~/.faifocode/claude/<SDK version>/` of the account running FaifoEngine, with the npm
command FaifoCode shows (npm of Node 18.14 or later); see
[Claude runs from a pair the user installs](decisions/2026-12-25-claude-user-installed-pair.md).

Set the intended service URL at configure time. Release builds cannot replace it
using an environment variable. A loopback URL is suitable only for isolated tests.

```sh
cmake -S . -B build/daemon -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DFAIFOCODE_EDITION=pro -DFAIFOCODE_BUILD_DESKTOP=OFF \
  -DFAIFOCODE_BUILD_TESTS=ON \
  -DFAIFOCODE_CONTROL_URL=https://CONTROL_ORIGIN/native/TENANT
cmake --build build/daemon --parallel 4
ctest --test-dir build/daemon --output-on-failure --parallel 2
cmake --install build/daemon --prefix "$PWD/build/daemon-stage"
env -u LD_LIBRARY_PATH build/daemon-stage/bin/faifoengine --check-runtime
build/daemon-stage/bin/faifoengine --build-info
cpack --config build/daemon/CPackConfig.cmake -B build/packages
```

`packaging/linux/Dockerfile.build` provides an Ubuntu 24.04 Qt 6.11.3
builder for x86_64 or ARM64 (`--platform` selects the architecture). Use a native
Linux runner for releases; emulated builds are slower and
do not establish native performance. The package contains both executables,
Qt libraries/plugins, the Claude sidecar, agent skills, the browser runtime, notices and a
systemd user unit. Test the installed tree in a clean runtime without the Qt SDK.
Qt 6.11's default QPA plugins are explicitly excluded; the acceptance helper
also rejects a staged `plugins/platforms` directory.
`--check-runtime` verifies the SQLite plugin; `faifoctl doctor` separately
checks provider availability. Node and provider CLIs are external runtime
dependencies.

The agents' browser tools (`faifocode_browser`) come with the package: the browser runtime in
`lib/faifocode/faifocode-browser` holds its own pinned Node.js, the server and its skill.
`cmake --install` fails when that runtime is missing or was staged from other sources.
No browser is bundled. Install Google Chrome on the machine from Google's official `.deb`
or `.rpm` package. Without it the runtime downloads Chrome for Testing on first need, which
Ubuntu's restriction on unprivileged user namespaces stops from starting its sandbox;
FaifoCode never runs a browser without one. A headless machine needs no display server.

On a clean Ubuntu 24.04 runtime, install the system libraries used by Qt image
decoding/networking, plus Git and trusted root certificates:

```sh
sudo apt-get install ca-certificates git libgl1 libopengl0 libegl1 libfontconfig1 \
  libfreetype6 libglib2.0-0 libdbus-1-3 libxkbcommon0
```

These are shared libraries, not a display server. Node 24+ and selected provider
CLIs must also be installed when those providers are enabled.

`packaging/linux/Dockerfile.runtime-test` supplies a clean Ubuntu acceptance
image with those libraries and test utilities, but no Qt SDK or provider login.
Mount only the installed tree read-only at `/runtime`; its entrypoint validates
library/plugin discovery, CLI authorization, persistent catalog restart,
owner-only local token, graceful signals and systemd unit syntax. It does not
install or start a systemd service.

## Run as a dedicated user

Extract the entire staged package into a versioned directory under
`~/.local/opt/faifocode/`, and point `current` at that directory. Verify the
extracted daemon's `--build-info` URL and version before starting it. Install the
user unit from `share/systemd/user/faifoengine.service` into
`~/.config/systemd/user/`, then reload the user's systemd manager and start
`faifoengine.service`. A system administrator can enable lingering for that
dedicated user when the server must run after SSH logout.

The supplied unit uses:

| Setting | Value |
| --- | --- |
| Executable | `%h/.local/opt/faifocode/current/bin/faifoengine` |
| Data | `%h/.local/share/Ketsuite/FaifoCode` |
| Socket | `%t/faifoengine-v0` |
| Optional environment | `%h/.config/faifocode/daemon.env` |
| Secrets/files | owner-only, `UMask=0077` |
| Restart | on failure, after five seconds |

The CLI and daemon share `FAIFOCODE_DAEMON_DATA_DIR`, `FAIFOCODE_DAEMON_SOCKET`,
`FAIFOCODE_DAEMON_STATE` and `FAIFOCODE_DAEMON_TOKEN_FILE`. Export the same settings
in an administrative shell, especially the unit's socket path
`$XDG_RUNTIME_DIR/faifoengine-v0`. Defaults are derived from the user data
directory and runtime directory, with a shared data-directory fallback.
Linux credentials use an unlocked default Secret Service collection on this user's
local Unix session bus. Provision the service and unlock the collection using the
OS administration tools before enrollment; FaifoCode does not request an interactive
unlock and never falls back to a plaintext file. An absent/locked store reports an
error. The service unit must reach the same user session bus. Existing owner-only
credential files are migration sources, removed after a verified store commit;
conflicting backups require explicit recovery. Protect the OS account, collection
unlock credentials and backups. See [ADR 0130](decisions/0130-os-credential-storage.md).

Install Git and the providers that the server will run. Authenticate each provider
under the service user using that provider's supported login method. The service
PATH includes `~/.local/bin`; custom paths can be supplied in `daemon.env`.
Provider login is distinct from FaifoCode account login.

## Enroll, register and pair

```sh
export FAIFOCODE_DAEMON_SOCKET="$XDG_RUNTIME_DIR/faifoengine-v0"
~/.local/opt/faifocode/current/bin/faifoctl doctor
~/.local/opt/faifocode/current/bin/faifoctl login
~/.local/opt/faifocode/current/bin/faifoctl workspace add /srv/repositories/project
~/.local/opt/faifocode/current/bin/faifoctl workspace list
~/.local/opt/faifocode/current/bin/faifoctl pairing create
```

`login` prints an approval URL and an eight-character confirmation code. Open the
URL on your own computer/phone, sign in through the tenant gateway, compare the
code, then approve. The daemon polls with a private device code plus a PKCE S256
verifier for at most ten minutes. No browser or loopback listener runs on the
server. The page never receives the polling secret. Replays, wrong installation,
wrong verifier, expired grants and revoked users cannot issue credentials.
To cancel a pending login, use `faifoctl call remote.sign_in.cancel`.

Workspace registration accepts an existing absolute Git worktree root, and is
local-administration only. It persists even when there are no conversations, so
iOS can create the first conversation remotely. A retained session prevents
unregistration. Paths are encrypted in remote metadata; the hosted service does not expose
the filesystem path as a routing identifier.

To pair an iPhone, run `faifoctl pairing create --qr` in your SSH terminal.
If you run the command directly through SSH, use `ssh -t` to allocate a terminal.
In the FaifoCode iPhone app, open the pairing scanner and point it at the QR on
your screen. Use a UTF-8 terminal with ANSI colors and enough height to show the
whole code. If the command reports that the terminal is too narrow, widen the
window or reduce its font size before retrying.

The QR contains the pairing secret and expires with its ticket. Scan it promptly
in a private terminal, avoid sharing captures or recording the session, and clear
the terminal scrollback afterward. If the ticket expires, create a new QR.

For Desktop (Connections → Connect a Linux machine → FaifoCode Relay), use
`faifoctl pairing create` to get the `ketplus://pair` link in the JSON output and
paste it into the dialog. The daemon approves the claim by itself as soon as it arrives (ADR
[Pairing without a second approval](decisions/2026-12-15-pairing-without-a-second-approval.md)):
it recomputes the claim digest from the claimed keys and approves only a claim
that matches, then pins the device on this machine. An unverified claim is never
approved. `faifoctl pairing status TICKET_ID` shows the ticket, and
`faifoctl pairing approve TICKET_ID CLAIM_DIGEST` still approves a claim by hand.
Enrollment is account authentication; pairing separately grants the device
access to host-wrapped session keys. Revoke a ticket or device with
`faifoctl pairing revoke TICKET_ID` / `faifoctl device revoke DEVICE_ID`.

`faifoctl sessions` lists local sessions. `faifoctl call OPERATION -` reads
an authenticated local command payload from stdin. This CLI never starts a
daemon automatically and must run as the daemon's OS user.

## Upgrade and verification limits

SIGTERM/SIGINT wake the Qt event loop and shut the daemon down normally; the next
start reconciles interrupted turns from the journal. Restarting the service still
interrupts provider work and ends the terminals open on the machine (`faifoctl call
pty.list` lists them). Check active turns/approvals and wait for idle before
switching `current` to a complete new version and restarting. Never replace a
single executable in an existing deployment.

Local deterministic tests use fake providers and isolated data directories. They
do not log in to a real provider, consume model quota, install to a user's service,
or prove a physical phone/network deployment. Production acceptance still needs
the intended service deployment, a native server, provider authentication, a real
pairing round and restart/offline recovery on that server. The CI Linux job builds,
tests, stages and archives the headless target independently of Desktop.

The scoped results and remaining deployment checks for 0.1.29 are recorded in
[`linux-headless-verification.md`](linux-headless-verification.md).

## Desktop on a Linux machine (SSH and hosted service)

Desktop works on a Linux machine over SSH or over the hosted service (#419). ADR 0119
defines how Desktop composes a remote machine: one machine-neutral
`MachineBackend` (`modules/remote/src/MachineBackend.h`) implemented by the
local socket (`DaemonMachineBackend`), a hosted service backend over `ControlV2Client`
(the hosted-service machine backend) and an SSH route that carries the local protocol to the user's own socket; how
the sidebar, Agent Workspace, worktree picker and approvals bind to the selected
machine; the Connecting / Connected / Reconnecting / Offline states; and the SSH
trust decision (host key from `known_hosts` or an accepted SHA256 fingerprint,
SSH keys or agent only, no stored passwords). Connections adds and connects the
machine on either route, the sidebar lists it under its own heading, and opening
one of its rows makes the Agent Workspace, worktree picker, composer and approval
cards follow that machine's `MachineBackend` until a row of another machine opens
(`docs/agent-workspace.md`, "Remote machines"). The SSH route reaches the
user's own daemon socket through `SshTunnel` (`docs/ssh-transport.md`); the
Hosted service route is the hosted-service machine backend below.

Remaining follow-ups:

- **Hosted service entitlement.** The hosted service is gated on the signed-in session's
  hosted-route entitlement and fails closed while the hosted service names none
  (D-4). Granting it is work in the private auth service; until then the hosted service
  route is available only where that service grants it, and SSH needs no
  account.
- **Release key for the install over SSH.** Connections can install, upgrade,
  start and uninstall the daemon over the SSH route (#666, ADR 0124), but only in
  a build configured with the pinned release public key; production builds have
  none yet. Until then, install it on the host as described above.

`modules/remote/src/control/ControlV2Client` provides origin-scoped credentials,
refresh recovery, key-bound pairing/cancellation, session/worktree indexes,
authenticated event decryption, encrypted command preparation/submission and
host-signed command-result decryption. Persist the prepared envelope and retry
exactly that ciphertext. It never resolves server paths or starts a local daemon.
Revoked credentials fence in-flight responses. Sign-out also reports a local
credential-store removal failure instead of claiming a durable successful logout.
It revokes the server session only with a live access token: an expired one is
rotated once first, and anything but a 200 reports that remote revocation
failed. A rotated credential that cannot be stored stays in memory and is
written again on the next access.

Pairing pins the host (#88). The pairing link must carry `machine`, `kv` and
`fp` (the host key fingerprint); a link without them is refused. The
claimed ticket must name that machine, and accepting the pairing stores the
pin (`machine/version` -> fingerprint) in the client's own `host-pins`
credential account. Nothing the hosted service returns at sign-in or refresh can add a
pin. Signing in to another account or signing out empties the pin set before
the credential changes, so a credential that survives a failed write or removal
never adopts host keys, even after a restart. Host keys the
hosted service serves are used only when they match a pin, so a new host key version
needs a new pairing. A client paired before pins adopts the first host keys it
reads once. The claim digest is base64url, as the hosted service computes it.

Desktop now uses a loopback PKCE browser handoff to obtain a UserSession for the
backend's installation ID, and Connections can claim and approve a Linux pairing
link after an explicit identity comparison. The sidebar lists the local machine
and any remote machine IDs visible in the worktree index.

`ControlV2Client::projection` opens the sealed session metadata and returns
`{repositories, conversations, rejected}`. Everything it shows comes from the
host-signed copy: a conversation's title, state, updated time
(`lastTurnStartedAt`), branch and repository/worktree scope (the host now also
seals `title`, `state`, `repositoryId`, `repositoryLabel`, `worktreeId` and
`worktreeLabel`; the host sends no readable copy of a title or folder name). Repositories and worktrees are built from verified
conversations; the unsigned worktree index only adds revisions to a worktree
verified that way. Anything else is never shown and is listed in `rejected`
with a stable reason: `unpinned_host` (no stored pin names the machine, so a
client paired before pins adopts its host through an event read first),
`metadata_absent`, `session_key_pending` (shown on a later projection once the
host grants the key), `host_key_not_pinned`, `host_key_changed`,
`unauthenticated_session_metadata`, `invalid_session_metadata`,
`host_upgrade_required` (a host that does not seal title and state),
`invalid_index_entry`, `unsigned_index_entry` (a worktree with no verified
conversation) or `verification_failed` (with the error in `detail`).
Every read verifies the hosted service-served keys against the pins again. A projected
row also carries `adapter`, `lastEventCursor`, `currentTurnSequence` and
`workspaceRevision` from the hosted service index. These are unsigned hosted service routing
values, not host-signed: they choose what to fetch, and every event or page
fetched with them is verified on its own. Sealing them is a future extension.

`ControlV2Client::transcriptWindow` pages a transcript over Control v2 with a
sealed `transcript.restore_window` request and returns the local
`session.transcript_window` page shape: the newest turns first
(`before_cursor` 0), then older pages by the previous page's `before_cursor`
at the same `snapshot_cursor`, bounded by `event_limit` (128), `turn_limit`
(3) and `byte_cap` (4 KiB to 512 KiB). Each response fragment is decrypted
with the host's pinned signing key and the page digest is checked before use.
A large event in the page is fetched through a continuation chain (each
request bound to the previous response digest) and reassembled with
`LargeEventReassembler` before the page is delivered. A root request gets a
540-second deadline, a minute under the hosted service's 600-second limit so clock skew
never makes the hosted service reject it, and its continuations share it. When the host
refuses a page (for example, sealed fragments over the byte cap), the hosted service
answers the poll with 410 `restore_window_unavailable` (or a page with status
`failed`); the client then asks again at the same snapshot with half the
`event_limit`, down to one event. An abandoned request is cancelled at the
hosted service.

A phone sends `transcript.restore_window` over its WebRTC link instead, and has
no mailbox path for it. The host answers on that link with one sealed command
result, `{ok, restore_response_version: 2, snapshot_cursor, response_digest,
page}`, where `page` is the same page the fragments would carry and
`response_digest` is its SHA-256. Over the link `byte_cap` may be up to 5 MiB
(`CloudControlClient::peerRestoreByteCap`): the sealed result travels as one
frame-codec transfer of at most 8 MiB. Nothing is uploaded to or cached for
the hosted service, and a page over the cap is refused with
`transcript_unavailable`.

Any host-signed content naming a signing key version other than the pinned
one that opened its session key fails closed (events, metadata and restore
responses) and needs a new pairing; historical-key selection is a future
extension.

the hosted-service machine backend implements ADR 0119's `MachineBackend` for one paired
machine. Its writes, including session creation in a verified worktree
(`session.create` through `session-creates`, the host's existing path), go
through a durable `CommandOutbox`: the encrypted envelope is written to an
owner-only file before it is sent, only that ciphertext is retried after a
restart or reconnect, and a host-signed result is verified and applied once.
Index worktrees with no conversation are shown only after the host signs their
catalog scope in a `worktree.configuration.read` result (ADR 0119, decision C).
That result also says which agent a new conversation starts on: Codex when the
host lists a Codex model, otherwise the first agent that lists one. A server with
only Claude therefore offers Claude's models and permissions, not an empty Codex.
A conversation whose first message names no agent follows the same rule by what is
installed: Codex when its CLI is found, otherwise Claude, then Cursor.
Desktop composes it through ADR 0119's `MachineBackend` like the other routes;
`tests/MachineEndToEndTest.cpp` drives that composition end to end against the
loopback hosted service of `tests/daemon/SyntheticRelay.h`, and over SSH through a
loopback sshd to a real `faifoengine` with a fake provider.
