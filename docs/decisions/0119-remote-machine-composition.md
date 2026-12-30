# 0119: Remote machine composition and the machine-neutral backend

Status: accepted; the machine picker is replaced by
[One window and one sidebar hold every machine](2026-12-30-one-window-for-every-machine.md)
Date: 2026-11-12

Issue #419 scope item 1. Amends
[ADR 0022](0022-linux-headless-remote-host.md) (a Linux host is reached only
through Control v2) and `docs/linux-headless-daemon.md`.

The team task named this ADR 0102; that number was already taken by
`0102-activity-files-backfill.md`, and 0118 by
`0118-team-tasks-done-by-pull-request.md`, so it is 0119.

## Context

Desktop can sign in, pair a Linux daemon through the hosted service
(`LinuxMachinesSection`, Control v2) and list its machine ids in the
machine picker. Choosing a Linux machine only opens Connections: conversations,
worktrees, the transcript and approvals still come from This Mac's daemon only,
because every consumer calls `remote::DaemonClient` (the local Unix socket)
directly.

Issue #419 wants Desktop to work on a connected Linux machine like on This Mac,
over the user's own SSH access (free) or through the hosted service (Pro). Without one
seam, each consumer would grow a branch per transport.

## Decision

### One machine-neutral backend

`modules/remote/src/MachineBackend.h` is the interface Desktop uses for one
machine. It carries the operations Desktop needs and nothing transport-specific:

| Operation | Local protocol request |
| --- | --- |
| `listRepositories` | `workspace.list`, mapped to the neutral repository shape |
| `listWorktrees` | `session.worktrees` (query, offset, limit, repository_path) |
| `listConversations` | `session.list` |
| `transcriptWindow`, `transcriptPage` | `session.transcript_window`, `session.transcript_page` |
| `transcriptLargeEvent` | `session.transcript_large_event` |
| `createSession` | `session.start_turn` with `worktree_path` (the local worktree id) and no session |
| `startTurn`, `steerTurn`, `stopTurn` | `session.start_turn`, `session.steer`, `session.interrupt` |
| `pendingApprovals` | `session.pending_approvals` |
| `resolveApproval`, `answerQuestion` | `approval.resolve`, `question.answer` |
| `connectionStateChanged`, `eventReceived` | readiness of the route; session events |

Requests and results are the daemon's local protocol objects on every route, so
a consumer parses one shape, with two exceptions where the routes differ:

- **Repositories** use a neutral shape no route has to fake:
  `{"repositories": [{"id", "label", "path", "available", "worktrees"}]}`,
  one row per repository with its checkouts under `worktrees`
  (`[{"id", "label", "path", "available"}]`). The local and SSH routes group
  `workspace.list` (`workspaces[{path, available, repository_path}]`) by
  `repository_path`, so a repository with linked worktrees is one row, the same
  grain as the hosted service's repository id: `id` = `repository_path`, `label` = its
  last path component. The daemon reads `repository_path` from a linked
  worktree's `.git` file and the gitdir's `commondir` without running Git; a
  checkout it cannot read, or a daemon that does not send the field, is its own
  repository. The hosted service sends the
  salted repository id and label it already uses and no `path`, so a consumer
  shows a path only where one is present and keys everything else by `id`.
  `workspace.list` joins `DaemonClient`'s read set that is replayed after a
  disconnect.
- **Large transcript events.** A local or SSH page may carry `large_event`
  references; the consumer reads each fragment with `transcriptLargeEvent`.
  The hosted service reassembles large events on the host before it encrypts a page,
  so its pages carry no references and its `transcriptLargeEvent` fails.

Each backend has a `machineId` (see "Machine identity") and a `Route`:
`Local`, `Relay` (the route through the hosted service) or `Ssh`.

Three implementations:

- **Local** — `DaemonMachineBackend` over `DaemonClient`'s Unix socket. It only
  maps operations to request types and `readyChanged` / `disconnected` to
  connection states; queueing before the hello, replay after a disconnect and
  reconnect backoff stay in `DaemonClient`. This Mac behaves exactly as before.
- **SSH** — `SshMachineBackend` (`faifocode_remote_ssh_backend`): the same
  `DaemonMachineBackend` operations with the host's machine id and
  `Route::Ssh`, over a remote-mode `DaemonClient` that adopts `SshTunnel`'s
  connection, which `ssh -W` bridges to the Linux user's own daemon socket
  (`$XDG_RUNTIME_DIR/faifoengine-v0`).
  The remote-mode client never starts, replaces or reconnects a daemon;
  `SshTunnel` owns reconnects. The wire protocol is the local one;
  only the transport differs (see "SSH trust"). Connection reasons are
  route-neutral ("FaifoEngine is not running."), and only the local
  route turns a missing local daemon install into Offline; the SSH route
  reports its own reasons (host unreachable, key changed, not installed on the
  host).
- **Hosted service route** (`Relay` in the code) — `RelayMachineBackend` over `ControlV2Client`, which turns each
  operation into an encrypted Control v2 command and each authenticated,
  decrypted event page into `eventReceived` (scope item 2 of #419, see "hosted service
  backend"). Each event is re-shaped into the local daemon's `session.event`
  envelope (`session_id`, `session_generation`, `cursor`, `turn_sequence`,
  `sent_at`, `payload {event_type, data}`), so consumers read one shape on
  every route.

Existing consumers (`CodexAppServer`, `SessionCatalogReader`, the Connections
sections) still hold a `DaemonClient` today. They move to a `MachineBackend` one
at a time, each with its own tests; the local adapter lands first so that move
changes no behaviour. Operations a consumer needs later are added to the
interface with their local mapping when that consumer moves, not speculatively.

### Parity of conversation operations

`MachineBackend::supports(Feature)` says whether the machine can run a
conversation operation now, and `unsupportedReason(Feature)` says why not
("Available once this machine is connected." while it is not Connected, "Not
available on Linux machines yet." or "Not available through the hosted service yet."
otherwise). Desktop offers every operation on every route: one that is not
supported is disabled with that reason as its tooltip, never hidden, and an
operation that fails shows its error.

| Operation | `MachineBackend` | Local and SSH | Hosted service |
|---|---|---|---|
| Rename | `renameConversation` | `session.rename {title}` | Control v2 `session.rename` |
| Fork | `forkConversation` | `session.fork {fork_session_id}`, daemon feature `session.fork` | Control v2 `session.fork`, the host's remote operation; the new session arrives in the command's completion |
| Archive | `setConversationArchived` | `session.set_archived {archived}`, daemon feature `session.archive/1` | not offered: `session.set_archived` is not a host remote operation |
| Attachments | `attachmentCommand` (begin/chunk/commit/cancel) | Existing `attachment.stage.*`, gated on daemon hello | Existing encrypted Control v2 `attachment.stage.*`, durable outbox; queued commands finish on `commandCompleted` |
| Older transcript pages | `transcriptPage` | `session.transcript_page {before_cursor, limit}` | window before a cursor, with a snapshot fence |
| Large events | `transcriptLargeEvent` (`remote::resolveLargeEvents`) | fragments, checked by `LargeEventReassembler` | reassembled on the host |

Over SSH the daemon features come from the remote daemon's `daemon.hello`, as on
This Mac, so an older Linux daemon shows Fork and Archive disabled. The client
names a fork (`fork_session_id`), so a retried request cannot fork twice; the
fork opens once the machine lists it (the hosted service route verifies it first), unless the
reader has moved on since asking. A queued
Hosted service rename or fork finishes when the host confirms the command.

**Rich renderer (faifocode#598).** A remote conversation renders through This
Mac's renderer, `AgentWorkspaceView`, in transcript-only mode
(`setTranscriptOnly`), hosted by `MachineRichTranscript`
(`apps/desktop/src/machine`). The rows are projected from the session's cached
journal events, in the shape `remote::windowEvent()` delivers, by the same
`agent_message::daemonWindowMessages()` This Mac uses, so Markdown, tool calls,
diffs and changed files read the same on SSH and on the hosted service route. An older page is
prepended and a live event appends or updates its row, so the renderer keeps
the reader's place; its own top edge asks `MachineConversationSession::loadOlder`
for the page before the oldest cached event (large events are reassembled
first, as before). The QML sidebar, header, scope notice, background tasks,
provider setup and composer are hidden: the machine view keeps its widget
composer, approval and question cards, which already go through
`MachineBackend`. Actions that need this Mac's files or panes (open, diff,
reveal, Source Control, work report, team task) are refused with a reason shown
under the composer, and remote paths are never checked against this disk.
Remote routes do not negotiate server-side activity groups, so no group
expansion is requested over a route that cannot serve it. Images that point at
files on the other machine do not load on this Mac yet (faifocode#637).

### Machine identity

`local` names This Mac. A Linux machine is named by its daemon's host key
fingerprint (the key pinned at pairing,
the device-pin rule in `daemon-architecture.md`), which is the same whichever
route reaches it:

- The hosted-service backend maps its machine id to the pinned fingerprint.
- The SSH backend reads the fingerprint from the daemon's `daemon.hello`
  reply: `host_key_fingerprint`, advertised by the `daemon.host_identity/1`
  feature at protocol minor 1. It is `CloudCrypto::keyFingerprint` of the
  daemon's key set, the same value a pairing QR code carries as `fp`. The
  daemon creates its keys on first use, so a host that never signed in to the
  cloud has one, and keeps them in its own credential store across restarts.
- A host reachable over both routes is therefore one machine: one picker row,
  one conversation list, and conversations bound to the fingerprint keep
  their binding when the route changes. Desktop prefers SSH while it is
  reachable and falls back to the hosted service.

### Host key rotation

An SSH machine has two keys, and they rotate independently:

- **The SSH host key** (OpenSSH's, checked against the FaifoCode known_hosts
  file, docs/ssh-transport.md). A changed key is `HostKeyMismatch`: the
  machine is Offline with the reason and Desktop never bypasses it. The user
  checks the new key on the host, removes the old entry and connects again,
  which is a first-use acceptance of the new key. The machine id does not
  change, because it is the daemon's key, not the SSH server's.
- **The daemon host key**, which is the machine id. It changes only when the
  daemon's credential store is lost or replaced (a reinstall or a new user
  account). Desktop stores, for each SSH target, the machine id it last
  trusted. When a hello names a different fingerprint, or none, the
  connection fails closed before any request is sent: `DaemonClient` drops
  the session, fails what it queued with the reason, stops reconnecting, and
  the machine is Offline with "This machine's identity changed". Connections
  then shows the trusted and the presented fingerprint. Only an explicit
  "Trust the new identity" replaces the stored id. When the user does that,
  every conversation binding recorded with the old id moves to the new id in
  one rewrite, so the user keeps their conversations on that host. Rejecting
  leaves the machine Offline, and removing the machine forgets both. A hosted service
  pairing is not moved: the hosted service pins the old key (#88), so that route needs
  a new pairing.

### Binding to the selected machine

The window has one selected machine (the machine picker in the activity bar,
`mockups/qt/qml/shell/Sidebar.qml`). Everything that shows machine state reads
the selected machine's backend, never a transport:

- **Sidebar** — repositories and conversations come from the selected backend's
  `listRepositories` and `listConversations`. Switching machines replaces the
  list; it never merges machines. This Mac stays the default.
- **Agent Workspace** — a conversation records the `machineId` it was opened on.
  Its transcript paging, turns, steer and stop go to that machine's backend even
  if the picker changes afterwards, so a running turn is never sent to the wrong
  host.
- **Worktree picker** — lists the worktrees of the selected machine. A path is
  always the host's path; Desktop never resolves a remote path on This Mac or
  opens it in a local editor.
- **Approvals and questions** — the card is answered through the backend of the
  conversation's machine; the approval id is the host's. An answer that fails
  (expired, offline) marks the card expired, as for This Mac today.

### Connection states

`MachineBackend::ConnectionState`, reported with a reason for the UI:

| State | Meaning | What the UI shows |
| --- | --- | --- |
| Connecting | No session yet: first attempt, or a failed first attempt | Picker row and Connections show "Connecting…"; the sidebar shows a loading placeholder, no stale list |
| Connected | Hello completed; requests flow | Normal UI; Connections shows "Connected" with the route (SSH or hosted service) |
| Reconnecting | A Connected session dropped; the route retries on its own | Last lists stay visible but read-only; composer and approval buttons are disabled with "Reconnecting…" and the reason |
| Offline | The route cannot reach the host or will not retry (host key changed, not installed, signed out, revoked) | Connections shows "Offline" and the reason with Connect; the picker row is dimmed; opening the machine shows the reason instead of a list |

A request made before Connected is the route's to hold or fail. The local and
SSH routes both speak through `DaemonClient`, which queues it until the hello,
as it always has. A request made while a route is Offline (it will not retry
on its own) fails at once with the state's reason rather than leaving the UI
waiting unseen; the hosted-service route does the same. While Connecting or
Reconnecting the hosted-service route holds a request until Connected, bounded by the
hosted service's 15-minute command lifetime. Writes are never replayed after a drop
(the existing `DaemonClient` rule); the hosted-service route's outbox is the exception
described below.

### SSH trust

SSH carries the daemon's **local** protocol, unchanged, to the Linux user's own
daemon socket. Desktop runs the system `ssh` with the user's configuration and
bridges the socket with `ssh -W <remote socket> <host>` in batch mode
(docs/ssh-transport.md). Current OpenSSH connects `-W` to a Unix socket path as
well as to a TCP host and port. The forward travels on ssh's stdin and stdout,
so ssh binds no listener on either side. On the Mac, a one-connection
`QLocalServer` in a directory only the Mac user can open bridges that stdio to
the one `QLocalSocket` that `SshTunnel::device()` returns, and it is removed
when the connection ends. A `DaemonClient` in its remote mode adopts that
socket and sends `daemon.hello` on it at once, within the daemon's 10-second
hello deadline. Desktop never opens an inbound port on the host and never talks
to another user's socket.

- **Confidentiality and integrity** come from SSH. The local protocol adds no
  encryption of its own on this route, and none is needed: the stream ends at a
  socket only the Linux user can open (the daemon's runtime directory is the
  user's).
- **Host authentication** comes from SSH. The host key is verified against the
  user's `known_hosts`. For a host not yet known, Connections displays the
  host key's SHA256 fingerprint and the user explicitly accepts it on first use;
  Desktop then adds it to its own FaifoCode `known_hosts` file, never the user's. A changed host key is refused and the
  machine is Offline with the reason; Desktop never offers to bypass it.
- **Client authentication** comes from the user's SSH keys or SSH agent. FaifoCode
  never stores, prompts for or forwards an SSH password, and runs `ssh` in batch
  mode so a password or keyboard-interactive prompt fails instead of appearing.
- **Daemon authentication**: the hello still needs the daemon's local token.
  Desktop reads it from the user's own token file over the verified SSH route
  (the locate step, `SshTunnel::daemonCredential()`), keeps it in memory while
  that connection is up and never writes it to This Mac. A token readable by
  other users is refused (`DaemonTokenInsecure`).
- The SSH route is the user's own access to their own account, so it needs no
  FaifoCode account, pairing or hosted service. Approvals on that host are answered by
  whoever holds that SSH access, exactly as `faifoctl` on the host would.

### Hosted-service backend

The hosted-service backend implements the same machine interface as the SSH backend and keeps the same conversation semantics.

**Reads** come from the client's host-verified projection of the machine, filtered to the backend's machine id; transcript windows and pages come from its restore path. Repositories use the neutral shape with the salted id and no `path`. `createSession` takes `{"repository_id", "worktree_id", "prompt", "options"}` and is sent only for a worktree in the verified projection. It reuses the existing session-create command and the host's `session.create` path, sealed to the machine's pinned agreement key with its envelope bound into the associated data.

**Worktrees without a conversation.** A worktree list the service returns is a plain copy that carries no host signature, so an entry that no verified conversation covers is not shown on the service's word. For each such entry of a pinned machine the client lazily sends the existing `worktree.configuration.read` command in the background, up to a bound of new checks per listing (`verify_worktrees`, default 32, at most 100), at most four at a time, each abandoned after five seconds. No listing waits for a check; an entry being checked is reported in `pending`, and `MachineBackend::catalogChanged` announces each verdict. A verdict is cached per catalog scope, and a check that got no answer is tried again after 30 seconds. The host answers inside its signed, sealed result with the catalog scope it holds for that worktree. The entry is shown, marked `verified: "host_read"`, only when the echoed repository and worktree ids equal the listed entry's, under the names the host signed. Otherwise it is reported in `rejected` with `unsigned_index_entry`, `worktree_not_granted` or `verification_failed`; a `worktree_not_granted` verdict expires after 30 seconds, so a worktree granted later appears without a new sign-in. The listed names are neither compared nor shown and may be missing ([sealed worktree names](2026-12-24-sealed-worktree-names.md)).

**Durable command outbox.** Every write (`startTurn`, `steerTurn`, `stopTurn`, `resolveApproval`, `answerQuestion`, `createSession`) is prepared and encrypted once, written to a per-machine owner-only `CommandOutbox` file, and only then submitted. After a restart or reconnect only that stored ciphertext is submitted again, so the command's idempotency key answers with the command already accepted and the host's command journal runs it once. A result is verified (host signature, original scope) before a callback or `commandCompleted` sees it, and each command id is applied at most once, including after a restart. A result that cannot be recorded stays pending and is read back again while the link stays up, after 1 s doubling to 30 s with one warning, and on a later connection. `pendingApprovals` is a read carried as a command: it is polled for its signed result without touching the outbox, writes nothing to disk, is never replayed and does not count toward the outbox's 256-entry cap. A refusal without an error code fails that command and leaves the link `Connected`; a server error, timeout or rate limit without a code (HTTP 5xx, 408, 429) is a transport failure, so it keeps the command and retries. Events are polled only for conversations the UI has open: a transcript read or a write starts following a conversation, and `MachineBackend::conversationClosed` removes one that is closed or deselected. Plaintext never reaches the outbox file. An entry older than the 15-minute command lifetime is given up. On `disconnect` or a fatal answer, a command that never left this device is withdrawn and fails, and one the service may already hold is answered `{"status": "queued", "command_id"}` with its outcome arriving later through `commandCompleted`. The exception is an account that lost access to the route ("Entitlement"): its commands end instead of waiting.

**Connection states** follow the link: `Connecting` until the first successful read, `Connected`, `Reconnecting` with bounded backoff (1 s doubling to 30 s) after a transport failure, and `Offline` after a disconnect or a fatal answer (`invalid_access`, a revoked device or machine, sign-out, a changed account, an account without the entitlement). A refresh refused with 401 emits `credentialRevoked`; the backend fences every request in flight, so no response issued before the revocation reaches the UI, and it does not retry until the user signs in again.

The hosted route keeps end-to-end encryption between Desktop and the host and host keys pinned at pairing; the service sees only ciphertext. The two routes never mix: a hosted-service machine is never reached over SSH, and an SSH machine needs no service credential.

### Entitlement

SSH is free; the hosted route is FaifoCode Pro, and the account service decides who has it. Desktop reads one field of the signed-in user session: `entitlements`, an array of strings. The value that enables the hosted route lets the account pair Linux machines and work on them through it.

- A session without the field, with the field in another shape, or without that value is not entitled. Desktop fails closed: the hosted route is disabled with an upgrade hint, and SSH stays available.
- Desktop never gates the route on its build edition. The hosted service authorizes each request by account and entitlement and trusts nothing a client says about itself; the client-side gate only explains the refusal before the user meets it.

- The session names the entitlements as of its last rotation, while the service checks them on every request, so access can end in between. The service then answers HTTP 403 with the code `entitlement_required`. That answer is fatal for the machine's link: it goes `Offline` with the upgrade hint and does not retry. Every command in its outbox ends: it is recorded as completed, removed from the outbox and reported as failed, so granting access again never runs a request the user was told had failed; only the user sends it again. A command refused the first time it was sent never ran and says only the hint. One the service may already hold says that it may have run. A command still in flight, or waiting for a new access token, is not sent (again) either: the client asks its backend right before each send whether the command is still wanted. If the outbox file cannot be written, the ended ids are kept in the encrypted credential store, so neither a new backend nor the next start of the app sends them; the outbox records them on a later connection. While that store cannot be read, no stored command is resumed. Only when both stores refuse the write does the end last no longer than the running backend.
- On that refusal `ControlV2Client` rotates the session once, however many requests were refused together, and emits `entitlementsChanged` when the new session names other entitlements. Requests refused together are those sent with the same access token: a refusal of the new token, while the session still names the Relay, is a separate one and rotates again. The signal comes before the requests that waited for the rotation are sent, so Desktop ends the commands of every machine first and none of them goes out with the new token. A rotation that names none keeps the earlier ones, except the entitlement that was just refused; the same holds when the service refuses the rotation itself. The session is then without it until a rotation names it again. The gate then closes for every machine. While Connections is shown for an account without the entitlement, Desktop also reads the entitlements again: when the page opens (at most every 10 s) and every 5 minutes. When they name the route again, its links reconnect without a restart or a new sign-in.
- A rotation that is refused while the access token is still valid leaves the session as it was. A request that was overtaken by a rotation (`invalid_access` for the previous access token) is sent once more with the new one; a repeated command is the same ciphertext and idempotency key.
- One text, `relayAccessHint()` in `modules/remote/src/control/RelayAccess.h`, is shown for all of this in the pairing card, the machine rows and Details, and the conversation window. The code itself is never shown. The machine's SSH route is unaffected, and the text suggests it.

The code is `ControlV2Client::entitlements()`, `RelayMachineBackend::endRelayAccess()` and `apps/desktop/src/remote/AccountEntitlements.h`.

## Consequences

- The local adapter (`DaemonMachineBackend`) and its tests
  (`tests/daemon/MachineBackendTest.cpp`) land with this ADR.
- Desktop composition (T-14): `MachineSelection`, `MachineCatalog` and
  `MachineWorkspaceView` (`apps/desktop/src/machine`) bind the sidebar,
  worktree picker, transcript, composer and approvals of a selected remote
  machine to its backend (agent-workspace.md, "Remote machines"). This Mac keeps
  its existing composition, so its behaviour does not change.
- Remote parity (T-18): older pages and large events through `MachineBackend`
  (`MachineConversationSession::loadOlder`, `remote::resolveLargeEvents`),
  rename, fork and archive through `MachineConversationActions` with the
  reasons above (`tests/MachineTranscriptPagingTest.cpp`). The rich renderer for
  remote transcripts (faifocode#598) is covered by
  `tests/MachineRichTranscriptTest.cpp`.
- Scope item 2 (hosted-service backend) lands as `RelayMachineBackend`, `CommandOutbox`
  and the host's signed worktree scope in `worktree.configuration.read`, tested
  against the loopback hosted service (`tests/daemon/RemoteRelayBackendTest.cpp`).
- Ownership: the app has one set of remote machine backends (`LinuxMachines`,
  docs/ssh-transport.md "Connections"). It holds one SSH tunnel per saved
  machine and one the hosted-service machine backend, and so one outbox writer, per hosted service
  host. Every window's `MachineSelection`, picker and Connections read from that
  set, so a machine is the same backend in every window. Windows open and close
  without starting or dropping connections, and quitting closes them.
- Scope item 3 (SSH transport with the fingerprint flow) and
  item 4 (Connections: route, Connected/Offline, Details with the verified fingerprint,
  Connect/Disconnect, the two-route "Connect a Linux machine" dialog) build on
  this interface.
- The Qt mock's Connections screen says "there is no SSH"; it is updated to show
  both routes with scope item 4.
- `docs/linux-headless-daemon.md` no longer says the local socket is never
  reached remotely: it is reached only through the user's own SSH access, never
  over a network listener.

## Alternatives considered

- **A `DaemonClient` subclass per transport.** `DaemonClient` owns the local
  socket's framing, hello, queueing and replay; Control v2 shares none of it
  (encrypted commands, signed results, event pages). Subclassing would force
  the hosted service to fake a socket. The interface sits above both instead.
- **SSH carrying Control v2 instead of the local protocol.** It would give SSH
  a second end-to-end layer on top of SSH's own, and need pairing and a FaifoCode
  account for a user who already has shell access to their account. SSH
  already authenticates the host and the user and ends at the user's own
  socket, so a second layer adds keys to manage and no protection.
- **A TCP listener on the Linux daemon.** Rejected: it adds an inbound port and
  a new authentication surface (ADR 0022 keeps the host outbound-only).
- **Password authentication for SSH.** Rejected: FaifoCode would hold or hosted service a
  secret it cannot protect better than the user's SSH agent.

## Transcript images

`MachineBackend::readMedia` reads one image of a transcript as a bounded preview.
Every route sends the existing `session.media.read`; over the hosted service it is
a read, so it is not stored in the outbox. The transcript of another machine never
names a file of this computer: see "Images, links and diffs name the machine's
files" in [ADR 0144](0144-machine-windows.md).

## Remote attachment staging

The remote workspace stages files and clipboard images for an existing conversation
through `MachineAttachmentUpload`, a session/generation-bound coordinator. It sends
32-KiB chunks and waits for the verified result of every command, including a hosted-service
outbox command initially reported as queued, before advancing. A file is sendable only
after commit returns `ready`; a failed chunk cannot silently become turn input.
Removal waits for any pending operation before issuing cancel. The daemon remains
responsible for quotas, revisions, digests and expiry (ADRs 0007 and 0051). This adds
no command kind, envelope field or server protocol requirement.

The picker accepts the same per-file limits and error copy as the local workspace:
images up to 20 MiB and plain text up to 512 KiB. Staging also enforces the daemon's
five-file/40-MiB draft quota. Other readable raster formats are encoded as PNG before
staging; clipboard images are encoded in memory, without a temporary plaintext file.
The panel shows uploading, ready and failed states and retains ready IDs after a
failed send; it clears them only after actual turn submission completion. Draft panels
are scoped by machine, session and generation. First-turn attachments use the private
inactive preparation lifecycle in [ADR 0122](0122-first-turn-remote-attachments.md)
when the target advertises it. Older targets retain the existing-conversation-only
flow; the tooltip explains that boundary.

File-read and text-policy errors use the same path-bearing copy as local turn
submission. Conversion and clipboard failures are reported explicitly; a failed
paste is not consumed as a successful attachment. Empty inactive panels are
pruned, and removed failed uploads release their coordinators; drafts and pending
cancellations are retained deliberately until they settle.
