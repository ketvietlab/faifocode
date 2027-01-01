# FaifoCode Daemon architecture

Status: local ownership and outbound Control API v2 transport are implemented;
staging deployment and production operations remain pending.

The independent Linux headless build, device authorization, local workspace
administration and remote-client scope are recorded in
[`linux-headless-daemon.md`](linux-headless-daemon.md) and ADR 0022. Desktop
remote UI is deferred; the local socket is not exposed over TCP.

## Role

FaifoCode Daemon is the closed-source local control plane for managed remote
sessions. It lives in `apps/daemon` in this repository and runs independently
from the desktop UI. The initial implementation uses C++20 with non-GUI Qt
Core/Network/Sql facilities so it can reuse the private toolchain without
depending on Widgets or QML.

The target daemon owns:

- worktree/session association and resumable session metadata;
- local capability enforcement for filesystem, terminal, and process actions;
- device identity and secure credential storage integration;
- authenticated local IPC with FaifoCode Desktop;
- an outbound authenticated connection to the hosted service;
- bounded buffering, reconnect, heartbeats, and session cleanup.

Desktop terminals and their PTYs stay with the app. A paired phone will watch one through frames
that the app encodes and the daemon only forwards
([decision](decisions/2026-12-22-terminal-phone-watch.md); not implemented). The terminals of a
Linux machine run in its daemon instead ("Terminals of a Linux machine" below).

It does not own editor UI, AI presentation, organization membership, billing,
model routing, or cloud authorization policy. KétRouter remains a cloud service;
the daemon may carry authorized session traffic but must not embed Router billing
or provider secrets intended for the service.

## Implemented local slice

Desktop Retry pins the session scope, current policy and original checkout
identity at admission. Provider setup and prompt dispatch may finish later, but
Retry never adopts the usual missing-worktree fallback. A missing or replaced
checkout fails the admitted turn with a “Message not sent” error. The journal
keeps its text and image references without implying provider delivery, and
the client does not substitute or consume a newer composer draft.

The explicit economic context harness (ADR 0021) accepts
`payload.options.compactWindow` on `session.start_turn`, including existing
sessions that resume a native thread. It is an integer request from 100,000 to
1,000,000 tokens; omission inherits the journaled request, and `null` removes
FaifoCode's override. Idle `session.configuration.apply` also accepts it with the
usual revision fences. Invalid values fail before turn creation; Cursor rejects
non-null windows. Minor-1 negotiation advertises `session.compact_window/1`.

The journal persists the request through restart and fork. Session configuration,
list and configuration-change events expose `effective.compactWindow`, which is
the requested policy, not a resolved native threshold. Codex receives compact
config on native start/resume/fork without overriding physical capacity; Claude
receives SDK `extraArgs.autocompact` without replacing its environment. Changes
wait for foreground and background tools to be idle. Claude usage preserves
`autoCompactThreshold` when reported; physical `modelContextWindow` stays separate.
The default inherits provider configuration. Desktop's model picker and the
iOS client expose Auto, 272k, 500k, 1M and a validated custom value.
Drafts are applied explicitly, with a captured configuration revision; conflicts
retain the draft and refresh the fence for Retry. Desktop negotiates the minor-1
capability; mobile recognizes the compact field in the configuration result.
Older daemons keep ordinary model selection and omit the compact field.
`session.configuration_changed` events also list `changed`: the settings that
differ (`model`, `effort`, `execution_policy`, `mode`, `compact_window`). The
transcript uses it to name a permission or mode change instead of calling it a
model change. Events from older daemons omit it and read as a neutral
"Settings changed".
Automatic cache/payer selection remains planned, and native auto-compaction
timing remains provider-owned; see [ADR 0021](decisions/0021-economic-compact-window.md).

Idle compaction ([ADR 0139](decisions/0139-idle-compaction.md)): a resting Claude
conversation whose last request wrote a 1-hour cache compacts 54 minutes after its last turn
ended, and a Codex one after 27 minutes (an estimate), when its context is at least 200,000
tokens and it is still idle. Team developers and reviewers are never compacted. The
compaction is a turn with `agent_origin.compaction = "idle"`: Claude runs `/compact`, Codex
`thread/compact/start`. Its events carry `compaction: "idle"` and raise no push signal.
Claude's `turn.completed` reports `cache_ttl`. Local IPC `agent.options.read`/`apply` reads
and sets the daemon's on-by-default choice with a revision fence; control v2 refuses them.
Scheduled compactions are not journaled, so a restarted daemon schedules again at each
conversation's next turn end.

Local IPC `session.compact` ([2026-12-21](decisions/2026-12-21-manual-compaction.md), feature
`session.compact/1`) runs the same turn for the user, with `compaction: "manual"` and a boolean
`compacted` on its `turn.completed`: whether the provider's native marker arrived. It is refused
with a reason when the conversation is busy, has no history, has something waiting or its
provider does not offer the command. Copilot and Antigravity offer it per ACP session through
`available_commands_update`; `session.list` rows then carry `compact_supported`, and the
unjournaled notice `session.compact_support` reports a change. Control v2 refuses the operation.

Local IPC `session.handover` ([2026-12-30](decisions/2026-12-30-session-handover.md), feature
`session.handover/1`, empty payload) runs a turn that writes a note, then leaves the native
thread; `session.context_reset` carries the reason `handover`. `agent.options.*` reads and takes
`handover_tokens`, the optional automatic limit. Control v2 refuses the operation.

An opt-in local worktree-context protocol keeps conversation identity stable when
switching between idle Codex turns. Context history and switch events are durable;
legacy remote resource access stays gated after switching until its provenance
migration is complete. See [ADR 0015](decisions/0015-conversation-execution-contexts.md).

`apps/daemon` now builds the headless `faifoengine` executable and a reusable
core target. The local slice includes:

- a user-restricted `QLocalServer` endpoint authenticated by an owner-only local
  token; the daemon refuses to start when it cannot restrict the journal and
  token directories to their owner. On macOS it also removes access-control
  entries, such as an inherited `everyone allow read`, which mode bits do not show:
  from those directories before creating anything (so new files inherit none),
  from the journal and its WAL/SHM, and from the media root and every file under it.
  A linked directory is handled at its target. An ACL that cannot be read counts
  as present. A token that carried such an entry is replaced rather than trusted,
  and only after the journal lock is held, so a daemon refused as the second
  instance never replaces the running one's credential. Linux ACLs and Windows
  are not handled;
- the length-prefixed JSON v0 contract accepted in ADR 0002;
- provider-neutral session operations and normalized events backed by SQLite
  WAL cursor replay and durable command deduplication;
- durable conversation-title mutation through `session.rename`, including
  Codex `thread/name/set` synchronization and normalized title-update replay;
- durable sidebar read markers through `session.mark_seen` (`last_seen_cursor` in
  the journal; `session.list` exposes both `last_event_cursor` and
  `last_seen_cursor` so Desktop can restore unread completed conversations).
  The marker never moves back and never passes something the user has not seen.
  It does run on over the daemon's own bookkeeping (`storage/ReadMarker.h`: a
  rename, usage rows, a work report, background job state): events of these types
  that directly follow the cursor a client marks, and those recorded while the
  conversation is read. Every other type, including one added later, leaves the
  conversation unread. Marking seeks the `events` primary key from the marker and
  reads at most 512 rows;
- the "Waiting for you" flag (`awaiting_reply` in the journal, `session.list`
  and `turn.completed`, cleared by a new message, a new turn or
  `session.mark_done`; set by the `request_user_decision` MCP tool or a final
  answer ending with a question; feature `session.awaiting_reply/1`, ADR 0112);
- archiving through `session.set_archived` (`archived_at` in the journal and in
  `session.list`, feature `session.archive/1`). Each heartbeat snapshot carries
  `archivedAt` (null when the conversation is not archived), so the hosted
  service lists the conversations archived here as archived on phones; a phone's
  own archive or restore stands until the host's state changes. The idle pass deletes one
  conversation archived for longer than the Storage option (30 days, 90 by default,
  1 year or Never) per pass, through `session.delete` and its guards
  ([ADR 0100](decisions/0100-archived-conversation-retention.md),
  [ADR 0108](decisions/0108-storage-page-controls.md));
- conversation tags through `session.tags.set` (`tags` in the journal and in
  `session.list`, feature `session.tags/1`): at most 8 labels of up to 64 bytes,
  one per case-insensitive name
  ([ADR 0107](decisions/0107-conversation-tags-in-the-daemon.md)); the tag catalog
  through `tags.catalog` and `tags.catalog.set` (journal table `tag_catalog`, feature
  `tags.catalog/1`), with the `tags.changed` push to every desktop window
  ([ADR 0113](decisions/0113-tag-catalog.md));
- idle conversation forks through `session.fork` (ADR 0016): the provider forks
  its native thread (Codex `thread/fork`, Claude SDK `forkSession`), then the
  journal copies the source generation's transcript from one read snapshot in
  bounded event-loop passes at the same cursors, stores the fork in one final
  transaction and the fork appends `session.forked`
  ([ADR 0094](decisions/0094-staged-session-fork-copy.md));
- daemon-owned Codex app-server lifecycle;
- approval and provider-neutral structured user-input requests with stable
  request/question revisions, generation fencing, strict single/multiple/custom
  answer validation, defer, first-responder arbitration, and expiry. Malformed or
  oversized provider question sets fail as one JSON-RPC request; the daemon never
  truncates, answers, or exposes a valid subset. Defer is idempotent per request
  revision, so retries cannot append duplicate lifecycle events;
- bounded inbound frames, event payloads, replay pages, and outbound socket
  queues. A burst of requests waits instead of overrunning the two-MiB queue ("A client
  that reads slowly" below); the queue limit still disconnects a client that stops
  reading while events are broadcast to it;
- daemon-owned model discovery and rate-limit queries used by Desktop settings.

**A client that reads slowly.** The daemon counts what a connection has not taken yet:
bytes in its queue, and large answers kept back ("Large answers" in docs/git.md).

- **Above one MiB in total**, requests are still read, but wait. They are answered in the
  order they came once the total is one MiB or less. The time they waited counts: from
  their arrival, or for Git commands and changes to files from when they left the window
  if it says so ("Time on its way" in docs/git.md). If the connection closes first, they
  are dropped and never run.
- **Open terminals are the exception.** Every `pty.*` request except `pty.open` is answered
  at once, so that Ctrl-C works. These requests keep their order among themselves, but pass
  the requests that wait: a command typed in a terminal can run before a stage requested
  just earlier in Source Control. No other request passes one that waits.
- **Reading stops altogether**, for terminals too, while more than one MiB is in the queue
  itself or more than one MiB of requests waits. The last request read can exceed that
  limit by its own size, at most a frame. Ctrl-C then waits as well. In the first case that
  lasts until the client has read the excess, less than one MiB. In the second it lasts
  until enough of the waiting requests are answered, for which the client may first have to
  read all but one MiB of the answers kept back. If the client reads nothing more, neither
  ends; closing the connection detaches its terminals and leaves their programs running.

Desktop uses this endpoint through `modules/remote`. It discovers existing
sessions, attaches and replays ordered journal events, and starts a detached daemon
if no endpoint exists. The daemon caches a mutating command's result by `message_id`,
but writes that entry after the mutation, outside its transaction, and ignores a failed
write, so a repeated write can run again. After a disconnect Desktop therefore sends
again only in-flight reads. In-flight writes (start turn, steer, interrupt, rename,
mark seen, approval and question answers, fork, delete, pairing, remote account and
storage operations) fail with "check the result before retrying"; requests that were
still waiting are sent after the reconnect. It keeps at most sixteen requests in flight and sends the rest
as answers arrive; identical reads (`session.list`, `session.pending_approvals`,
provider and remote status queries) waiting to be sent are merged into one.
Desktop expires transcript window and large-event requests after ten seconds,
including time spent queued or reconnecting. An expired request releases its slot
and any late response is ignored. The transcript can then show its Retry control.
Reconnects back off from 100 ms to 5 s, and the backoff resets only after a
connection has stayed up for five seconds. Closing Desktop leaves active turns under daemon ownership.
While connected, an event for an unknown session schedules a coalesced `session.list`
read. Desktop imports only new catalog entries, preserving existing selections,
transcript windows and replay cursors. Events racing the initial catalog or a later
discovery are tracked by generation/cursor and journal replay fills any gap after
the catalog snapshot. Discovery responses from an old connection are discarded.
The reconciliation lives in `CodexDaemonDiscovery.cpp`; the existing large
`CodexAppServer.cpp` retains only transport lifecycle and event-dispatch hooks.
Accepted local IPC sockets cap Qt's unread receive buffer at one maximum frame
plus the four-byte header (ADR 0077), separately from frame assembly and outbound
queues. Pausing request dispatch applies transport backpressure without dropping
valid pipelined requests. This does not bound all per-request or process memory.

Local turn acceptance commits the starting session/configuration, pinned context,
`user.message`, `turn.queued` and optional `session.configuration_changed` in one
transaction. Its bounded receipt is read before commit and published afterward;
failed acceptance cannot retain a rejected prompt (ADR 0076). Existing stream
recovery is drained first; command-result persistence and provider-side effects
remain separate transaction boundaries.

Streamed text reaches the journal coalesced: consecutive `assistant.delta` or
`command.output_delta` notifications for one item are held for at most 150 ms
(or 16 KiB) and journaled as one event. Any other event, a delta of another
item, and SessionHost teardown journal the held text first, so provider order
is kept. One event per provider chunk (a word or less) had every reader, above
all a phone paging the hosted service, read tens of thousands of events per conversation.
A delta for an item whose `item.completed` is already journaled is dropped, so a
retried notification or a previous turn's tail cannot extend final text; an
`item.started` with the same id reopens the item. The daemon remembers SHA-256
digests of the last 512 completed items per session (about 32 bytes each, whatever
the id's length), only for completions it journaled or queued for retry, and forgets
them when the provider process stops or reloads, because the next process may reuse
item ids.
If append fails, SessionHost retains the prefix and later provider events in a
bounded FIFO, retries after one second, and yields between deferred entries.
The queue caps are 128 events / 40 MiB per session and 512 / 80 MiB per host
(encoded payload plus bookkeeping); rejected commands are not deferred. Deletion
releases the queue. This is volatile recovery, not a durable crash spool, and
excess/unsupported events are rejected; see ADR 0062 for the coalescer exception
and exact limits.
The journal transactionally maintains a durable compact replay projection. It
omits command-output deltas that the transcript does not consume and removes
assistant deltas once a completed item supersedes them; deltas for an incomplete
live item remain replayable. Existing journals are backfilled once when a daemon
with projection support first opens them. Subsequent attaches query the
projection directly instead of rescanning and parsing the raw event history on
every page. The raw journal remains available for non-compacted reconnects and
cursor acknowledgement; pruning raw events does not remove the compact
projection.

While idle, a maintenance pass also removes intermediate `usage.context`,
`usage.limits` and `usage.session` replay samples from completed turns older than
the configured full-detail period (default 30 days), retaining the final sample
of each type in each turn. It preserves the
latest 20 actual turns per conversation/generation, any turn with raw events
still awaiting acknowledgment, any turn containing questions or approvals, and
sessions outside an explicitly idle state. The same pass trims eligible inline completed
command output to its first 4 KiB and last 16 KiB on UTF-8 boundaries, with an explicit
notice and `item.compacted` metadata. Messages remain unchanged. A generated image
journaled inline by an older Codex build loses only its base64 `result` (policy
`image-pixels-v1`, one large payload of at most 16 MiB per pass); its prompt and saved
path stay ([ADR 0098](decisions/0098-generated-image-pixel-retention.md)). The host
stores a 512 px JPEG preview of those pixels in the media store, and `result` becomes its
media reference (policy `image-preview-v1`, [ADR 0101](decisions/0101-compacted-image-previews.md)).
Without a preview the item keeps its caption only. Inline base64
images in older tool results become `omitted` blocks with reason `history_retention`
that keep their position (policy `tool-inline-images-v1`). With the host's preview
writer, up to four result images per call instead keep a 512 px JPEG media reference in
their place (ADR 0101). Desktop shows the others as unavailable placeholders ([ADR 0099](decisions/0099-tool-result-inline-image-retention.md)).
Redundant tool starts are removed only when the immediately following retained
event is their same-turn completion and preserves start data (except lifecycle
status and empty known progress placeholders); interleaved/partial/large cases
remain (ADR 0041). Known tool result text is also capped to a shared 4 KiB prefix, preserving
media/resource blocks, arguments, errors and structured result fields. Reasoning raw
content is removed only when a nonempty summary remains. Large file diffs retain a
UTF-8 prefix in an explicit `diff_excerpt` field plus original line statistics, with
a visible `Diff trimmed` label; partial patches never occupy the full `diff` field. See
[ADR 0038](decisions/0038-command-output-retention.md) and
[ADR 0039](decisions/0039-tool-text-and-reasoning-retention.md) and
[ADR 0040](decisions/0040-file-diff-retention.md). Large completed tool arguments use explicit
UTF-8 excerpts rather than partial argument objects; known text markers can be
upgraded once ([ADR 0043](decisions/0043-tool-argument-retention.md)). Successful plain
structured tool results also support sanitized display-only excerpts sharing the
text allowance; error/resource-bearing results stay intact
([ADR 0044](decisions/0044-structured-result-retention.md)). The full-detail period is configurable locally (7/30/90 days or Forever),
with a separate automatic-detail-retention switch and revisioned saves; see
[ADR 0042](decisions/0042-detail-retention-policy.md).

The 5 GB size target applies by default: over it, the idle pass finishes the expired sweep,
then trims eligible recent detail, with the same guards (ADR 0046 as changed by
[ADR 0108](decisions/0108-storage-page-controls.md)). The Storage options choose how long
archived conversations are kept and what older generated images keep (the full image, a
512 px preview or the caption), and whether the near-limit warning shows. `storage.size.read`,
`storage.options.read` and `session.list` (`journal_storage`) report the warning, over-limit
and low-disk (under 5 GB free) state. **Compact now** (`storage.compaction.start`/`read`)
runs the idle pass back to back while no session is active, until a whole sweep after the
last change finds nothing to trim or return, and records the run. `storage.breakdown.read`
measures the parts (conversation history, generated images, activity index, free pages) and
the five largest conversations on a worker thread through a read-only connection, and
`storage.export.start`/`read` writes one owner-only JSON file per conversation into a
folder the user chose. Desktop's transcript labels compacted commands and images with what
went ("Output trimmed · 1.2 MB · older than 30 days").

Each minute's idle pass examines at most 128 replay rows, resumes its scan on the
next pass, and wraps at the end (restart begins a fresh scan). Deletion and the
projection revision increment commit together, so a stale window continuation
gets `snapshot_changed`. A competing SQLite writer aborts maintenance without
waiting; the normal busy timeout is restored. Free-page reclamation follows as
before. See [ADR 0037](decisions/0037-bounded-usage-retention.md).

Each `tasks.changed` replaces the one before it. Every 5 seconds during a sweep, otherwise
once a minute, and also while turns run, a separate pass removes at most 32 of them or 1 MiB
from the replay projection: those that a newer one replaced and every client acknowledged.
It takes up no more work after 10 ms, but always gets on by a row or a conversation. Its commit uses
`synchronous=NORMAL`; the connection is back at `FULL` before anything else is written. If that cannot be
restored, the daemon replaces the connection, or keeps the journal closed until a later pass can. After a pass of
more than 50 ms, or a copy of the log of more than 250 ms, the next pass waits a minute. What a pass wrote is copied from the
write-ahead log back into the file by a second connection on a thread of its own; SQLite's automatic
checkpoints are off on the daemon's connection until that ends, for 30 seconds at most, and no other
pass runs meanwhile. The daemon waits for that thread before it closes the journal.
The newest of each conversation stays, and the projection revision does not change. See
[the decision](decisions/2026-12-27-replaced-task-lists.md).

The same projection exposes `session.transcript_page`. The journal assigns a durable
provider-neutral `turn_sequence`, returns the newest three turns by default, and pages backward by
turn boundary without parsing the full journal. Pages are filled newest-first under the replay
event/byte budget; when a turn is cut the page reports `truncated: true`, `has_more_before: true`
and `first_event_cursor` (oldest event kept). Continue with `before_cursor = first_event_cursor`
(exclusive event cursor, mutually exclusive with `before_turn_sequence`) to receive the rest of
that turn and then earlier turns; `before_turn_sequence` keeps its exclusive turn semantics. Session summaries also expose a derived title and
opaque repository/worktree hierarchy metadata for native clients. See ADR 0004.

For bounded Desktop restore, the additive local-only `session.transcript_window`
returns a newest-three-turn **upper bound**, further limited to 128 events and
512 KiB. It has intra-turn cursor continuation, explicit partial assistant
prefixes, and a durable compaction revision fence. A stale continuation returns
`snapshot_changed`, never a silently incomplete historical snapshot. Current
lifecycle and pending approvals are delivered separately from historical events.
A turn's pending approvals and questions expire when the turn ends (`turn.completed`
from any provider, or a Codex `error` with `willRetry: false` for the running turn,
which may not be followed by `turn/completed`), without an answer to the provider,
which no longer waits for them. After such an error, a request for that turn (or
without a turn id while it is still current) is declined as `stale_turn` until the
provider process stops or reloads.

A Codex error that the provider will retry is journaled as `runtime.error` with
`will_retry: true`. The turn keeps its running status, activity groups, pending
approvals and staged attachments. Desktop shows the reconnect notice and keeps
the turn active until it receives a terminal outcome. Reconnect notices do not
trigger failure push signals or appear as errors in provider handoffs.

An approval question has two copies. Clients of the local socket (this machine and SSH) get the
exact one, which is never written to disk; the journal, the relay and phones get the outgoing one,
which says what it leaves out. See
[the decision](decisions/2026-12-24-approval-question-copies.md).

Approvals become unanswerable before the completion is published: a client that answers as
soon as it sees `turn.completed`, or any time later, is refused. A Claude or Cursor
session whose background task is still running keeps its requests, since that task may
still be waiting. A Codex request that names a turn other than the running one (an ended
turn's, arriving after its sweep) is declined with `provider.request_declined` reason
`stale_turn`; a request without a turn id belongs to the current turn. A provider stop or
interrupt already ended them. Requests abandoned this way also release their response
routes.

`session.transcript_window` also pages **forward** inside the same fenced snapshot:
`after_cursor` (exclusive event cursor, mutually exclusive with `before_cursor`, rejected for
restore requests) plus the previous `snapshot_cursor` and `projection_revision` returns the oldest
bounded prefix of the next `turn_limit` turns after that cursor. Every page reports
`after_cursor` (last event cursor, or the request cursor when empty) and `has_more_after`
(a newer projected event exists at or below the snapshot). Events after the snapshot are never
returned; live delivery owns them. `turn_limit` accepts 1-20 (was 1-3); the event and byte caps
are unchanged. `session.list` advertises `transcript_window_max_turns: 20` and
`transcript_window_after_cursor: true`; clients that do not see these keep `turn_limit <= 3`
and fall back to an explicit newest-window reload instead of forward paging.
Forward paging is **local only**: `after_cursor` is not available over the hosted service. Service-carried
(mobile) transcript windows are served as restore requests with `turn_limit` capped at 3, and a
service-carried `after_cursor` is rejected with `invalid_page` ("Restore requests cannot page forward with
after_cursor."), so a mobile client that needs newer rows reloads the newest window instead.
A restore page starts at turn 1: turn 0 holds only the events before the first prompt
(`session.created` and the like), so it is neither served nor counted in `has_more_before`.
Existing cloud/mobile `session.transcript_page` behavior is unchanged. See
[ADR 0005](decisions/0005-bounded-local-transcript-windows.md) for the exact local
contract, access bounds, and remaining renderer responsibilities.

Replay responses are bounded by both count and an encoded-byte allowance below
the one-MiB local frame limit. A supporting daemon advertises this bound in
`session.list`, allowing Desktop to request larger pages; Desktop retains the
legacy 16-event page size when an older protocol-compatible daemon does not
advertise the capability. Desktop serializes replay, prioritizes the selected
conversation and worktree, and yields to the UI event loop between pages.
On macOS the product bundle contains the matching daemon helper. The handshake
reports the daemon product version: a newer Desktop asks an older idle daemon to
exit and then launches its bundled helper, but it continues using an older
protocol-compatible daemon while any turn or approval is active. Launching an
older Desktop never downgrades a newer daemon.
Terminal ownership remains in FaifoCode. The daemon now enrolls its locally
generated X25519/Ed25519 identity through native Ketsuite credentials, obtains
short-lived challenge credentials, publishes generation-fenced session state,
uploads stable AES-256-GCM event envelopes from a durable retry cache (key epoch
1 only, until rotation exists; decryption requires a 12-byte nonce and a 16-byte
tag, because AES-GCM itself accepts others), and polls
serialized encrypted commands. The machine signs a challenge only when it is
exactly 32 canonical base64url bytes: the same Ed25519 key signs event
envelopes, wrapped session keys and peer transport answers, all longer, so a hosted service
cannot obtain a host signature over one of them by calling it a challenge. A
domain-separated challenge signature needs a matching hosted service change and is
tracked in #85. A failed command poll or credential request waits before the
next poll like a failed upload (one second doubling, up to five minutes after
a refusal and one minute otherwise, with jitter); a hosted service wake-up or a
successful poll ends the wait. The daemon approves a ticket it created as soon as
it is claimed, after recomputing the claim digest from the claimed keys (ADR
"Pairing without a second approval"). An approval carries at most 500 wrapped session keys,
the most the hosted service accepts, with archived conversations last; the next heartbeats
deliver the rest. A failed approval is logged, retried until the ticket expires and returned as
`approval_error` by `remote.pairing.status`, which Connections shows.
Only devices pinned on this Mac receive session keys, have their
commands accepted or open peer links; the devices active when pins were
introduced were adopted once; a
closed pairing dialog revokes its outstanding ticket and paired devices can be
revoked from Connections. Pins belong to the workspace, as session keys do: signing in again
to the same workspace (the hosted service enrolls the same machine again) keeps them, since
the relay still lists those devices and they still trust this Mac; signing in to another
workspace sets them aside with that workspace's keys and takes back its own, and sign-out
removes them. The daemon
logs once, with the reason, each device it refuses that the relay lists active or that sent a
command. A sealed command refused with `sender_key_unavailable` has no key to seal the refusal
to; it is sealed to a throwaway key so the hosted service records the outcome instead of
leasing the command again. Device distribution, sender-key fallback, pairing and peer-admission
callbacks are fenced by account epoch, enrollment revision and machine/workspace identity.
Enrollment advances the trust revision before its storage transaction, so operations started
before the commit cannot survive a same-identity enrollment. The same fence protects credential
challenge/redemption replies, heartbeat batches, event receipts and asynchronous command
completions. Enrollment stops existing Atlas runtimes/tunnels and invalidates scans; old
credential waiters finish with an error before a fresh request can serve the new enrollment.
The sign-in epoch remains unchanged so the initiating sign-in callback can finish. Replies received after
sign-out or another enrollment cannot adopt pins, wrap or upload session keys, or refresh the
new enrollment's peers. Legacy adoption is an explicit, one-time permission established while
restoring an existing enrollment without a pin record; an initialized empty set or a pin record
removed later is not migration authority. See "Trust boundaries" and the native trust-lifecycle tests.

A peer link takes a command that names a conversation only for a conversation this host has.
The commands on a worktree before its conversation exists (`session.create`,
`worktree.branches.read`, `worktree.configuration.read`, `session.prepare`) name none: they
carry the `session.create` capability, as through the relay, and are sealed to the host. The
daemon logs each offer it receives, refuses or ignores (when the relay did not negotiate peer
transport) and each link it closes, by the attempt's random connection id and the reason only.
A link over the relay socket is logged without an id, which would name the device. The reason of
a link that ended by itself is its own: `ice_failed`, `connection_failed`, `connection_closed`,
`channel_closed`, `message_too_large`, and a few for a refused offer or answer. The hosted
service is still told `link_closed` for all of them.

The sender-key cache is an optimization, not pairing authority: every hit checks the
current local pin and the account epoch, enrollment revision and machine/workspace scope.
Sign-in start/cancellation, sign-out and enrollment commit clear the cache. Successful
pairing approval, device revocation and machine authorization revocation also clear it and
advance a lookup revision, so an outstanding reply cannot refill the cache across those
transitions (even if the same device is paired again). A same-workspace enrollment retains
content keys but requires fresh pairing before an old sender can execute a command. Cache
invalidation on hosted service revocation does not itself change the persisted pin policy.

Heartbeat metadata and device-key preparation use one operation-scoped credential
view, with staged writes committed before publishing envelopes or refreshing
trusted devices. Each operation obtains a fresh record under the existing process
lock; distribution checks current pins within that view. No credential snapshot
survives the callback. This reduces repeated OS fetch/parse work while preserving
enrollment fences, retryable storage errors and the OS-store record format. It is
still synchronous work on the daemon thread, not an asynchronous storage API.

Distribution runs after each heartbeat but sends only the wrapped keys the relay has not
accepted in this process within the last hour: new sessions, new devices and new key
versions go out at once, and an accepted key is sent again an hour later in case the
relay lost it. Keys it skips are not read from the credential store. Signing out forgets
what was accepted.

A wrapped session key is stored per conversation, generation, recipient device and recipient
key version, and names the machine that wrapped it. Signing out and enrolling again in the
same workspace keeps these entries, so a stored wrap is reused only while its sender id and
sender key version are still this machine's. Otherwise (a new machine id, or a higher key
version) the same content key is wrapped again, for distribution and pairing approval alike,
and the new wrap replaces the entry. Recipients refuse a wrap that names another sender.

The names in the machine's worktree list are sealed with a key of their own, one per machine
(`WorktreeCatalogKey`; [sealed worktree names](decisions/2026-12-24-sealed-worktree-names.md)).
It is distributed in the same pass, from the same device list and the current pins. Every
heartbeat that lists worktrees gets its rows from `publishedWorktrees()` and leaves through
`postHeartbeat()` (`CloudControlWorktreeCatalog.cpp`): a row sent without its sealed names
loses them, and a heartbeat refused because of them is repeated without them. The list is
sealed once per heartbeat and repeated in each batch, and batches are split again when
sessions and list together would exceed 768 KiB. The heartbeat that announces a prepared
conversation carries the whole list too, because worktrees left out count as gone. If the
conversation's own worktree is not in the list, it comes first, within the limit of 100.

Cloud identity keys, session keys, wrapped device keys and account identifiers are
stored as one transactional record per service in the OS credential store: macOS
Keychain or Linux Secret Service. Locked, denied or unavailable storage is an error;
there is no plaintext fallback. The former owner-only JSON file is migrated only
after a verified OS-store commit, then removed. Recovered legacy backups never
silently overwrite the OS record or restore removed enrollment. See
[ADR 0130](decisions/0130-os-credential-storage.md) for migration/recovery, platform
access, headless prerequisites, prompt behavior and backup limitations.

Enrollment commits hosted service, machine/workspace identifiers, account labels, key version, an empty
pin set and workspace content-key migration in a single credential transaction. A failed write
retains the complete previous enrollment and content keys on restart. Restore validates every
required read before granting an identity or migrating legacy state; an unreadable control URL
or pin record is an explicit error, never a default hosted service or legacy adoption permission. A
record changed by another process during restore is rejected and retried by recreating the
client. The remote Control v2 client likewise refuses a partial session/pin restore and preserves
stored values; after OS access is recovered, recreate the client to reload the complete state.

Deterministic tests use a fake provider and consume
no model quota. Heartbeat snapshots are split into lossless, sequential batches
of at most 100 sessions, matching the Control API request bound; a later batch
is not sent after an earlier failure and event/key synchronization starts only
after the complete snapshot succeeds.

Most heartbeats report the same sessions and worktrees as the one before. The
hosted service answers a heartbeat it applied in full with a `snapshot` digest.
While a heartbeat with no pending deletions carries the same sessions and
worktrees as that one, it sends the digest as `unchanged` instead of them, and
the hosted service records only that the machine is present
(`UnchangedHeartbeat`). An answer without the digest ends it. A heartbeat of
more than 100 sessions goes in batches, each naming `batchIndex` and
`batchCount`; the hosted service answers only the last with a digest, and
`snapshotBatches` says how many batches it stands for. The daemon keeps it only
when that is every batch it sent, and then one unchanged request replaces all
of them. A heartbeat the hosted service refuses in part gets no digest, so a
session it refuses as another machine's (`session_owned_by_other_machine`: an
earlier enrollment or another account holds it, for example after enrolling
again with the same journal) stays out of the next heartbeats, and is offered
again an hour after it was last refused (`OwnedElsewhereSessions`). It stays
refused meanwhile, so its events and keys are not uploaded. When the hosted
service refuses an unchanged heartbeat (409 `snapshot_required`: it holds
another snapshot, the machine key rotated or its daily grant renewal is due; or
422 from a service that predates the field), the daemon sends the full snapshot
in the same heartbeat. Any other failure forgets the digest, so the next
heartbeat is a full one.

Gathering a heartbeat covers every stored conversation, so its cost must not
grow with conversations times jobs: the job registry is read once and counted by
owner (`ManagedTaskBridge::liveJobs`). Worktree revisions are computed by git on
a thread pool. Code that starts a process on such a thread takes the
environment from `tool_locations::processEnvironment()`, not from
`QProcessEnvironment::systemEnvironment()`: on macOS the latter leaves a copy of
every variable behind on a thread that has no autorelease pool.

The hosted service accepts the rest of a snapshot when it refuses some sessions (owned by
another enrollment of the Mac, or behind the stored generation) and names them in
`rejectedSessions`. Until a later heartbeat accepts them, the daemon keeps those
sessions local: it uploads none of their events and wraps none of their keys,
neither for known devices nor in a pairing approval, which the hosted service would refuse
as a whole for one envelope it cannot hold.

Control requests use HTTP/1.1, never HTTP/2. Over HTTP/2 every request shared
one connection, and through a Cloudflare tunnel one event upload stalled it:
heartbeats, command polls and acks timed out behind it for 30 s, so phones saw
the Mac offline and commands were claimed again and again.

A control request that times out with no reply answered since it was sent
drops the daemon's pooled connections, so the next request opens a new one.
A connection whose TLS handshake never finishes, as when the Mac changes
network just after sending its hello, otherwise kept Qt's slot for the host:
every later request queued behind it and timed out, and the engine stayed
offline until it restarted. Requests in flight when the pool is dropped end as
canceled and retry like any other transport failure. A timeout while other
requests are being answered leaves the connections alone. Desktop's Control v2 client
recovers the same way.

### Staying reachable

The hosted service shows a machine offline 45 s after its last heartbeat, and one goes out
every 15 s. What the daemon does about each way of losing the relay
(`RelayWakeups`, `CloudControlReachability.cpp`):

| What happens | What the daemon does |
| --- | --- |
| The socket's path dies without closing TCP | A ping every 20 s has a 10 s reply deadline, so detection normally takes up to 30 s |
| A socket handshake is never answered | Dropped after 14 s |
| The relay ends the socket soon after opening it | The wait before the next attempt doubles up to 8 s, not to the 60 s maximum: the relay is there |
| The relay cannot be reached, refuses the handshake or closes with 4003 (revoked) | The wait doubles from 1 s up to 60 s. Every wait is 50 to 150% of these values, at random |
| A heartbeat or its credential request gets no answer | Given up after 10 s and sent again at once, without ending a heartbeat request that a command waits for; 20 s and then 30 s for the next ones, for a slow link. If nothing else answered either, the pooled connections are dropped first, with every request still on them |
| Git takes long to read a worktree | After the same 10 s the last published snapshot is sent, without conversations deleted since and with the worktrees as they are now, normally as its digest; the new one follows when it is ready. Before the first snapshot after a start the heartbeat lists the worktrees and no conversation, which leaves the conversations the service has as they are; events and keys wait for the snapshot |
| The machine wakes, or macOS reports another primary network (`NetworkWatch`) | After 300 ms the remaining wait is dropped, an open socket must answer a ping within 5 s, a pending handshake is replaced, and a heartbeat and a command poll go out now. That heartbeat gets 4 s, and up to three quick repeats |

When a ping deadline expires, the daemon gives Qt a chance to read a buffered pong before
closing the socket. On systems other than macOS only the ping notices another network.
A socket counts as healthy after 30 s, which resets its waits.

### TLS after an update

Qt loads its TLS backend, a plugin, for the first connection. On macOS an update that replaced
the app before then gave a running engine the plugin of another build, which brought a second
copy of Qt with it: no backend was usable, and every connection failed until the engine
restarted. The engine therefore loads the backend at startup (`secure_transport::load`), and a
bundle replaced later changes nothing for it. When it has no TLS at startup and a new process
of the program on disk does, it replaces itself with that program before it starts serving, so
no turn can be cut off. Without TLS after that it logs one error, contacts no relay, keeps
serving local clients and answers `remote.status` with `tls_unavailable: true`, which
Connections shows.

### Engine log

Every line starts with the time in UTC to the millisecond (`engine_log`); lines a system
library writes to standard error by itself have none. About the relay the log holds:

- `relay socket open: handshake N ms, attempt N`, `relay socket closed: REASON, open N ms;
  next attempt in N ms` and `relay socket not opened: REASON after N ms; ...`. The reason is
  `close code N`, an HTTP status, Qt's name of the socket error or the daemon's own
  (`ping unanswered`, `handshake timed out`).
- After three failed attempts in a row one line every five minutes, with the number left out.
  `relay socket stays open` ends such a series.
- `relay heartbeat failed: CODE ...` for the first failure and then every five minutes, and
  `relay heartbeat accepted again after N failed`. A code outside the fixed list in
  `CloudControlReachability.cpp` is logged as `unnamed_failure`: a token or an id can look
  like a code.
- `checking the relay connection now: ...` after a wake or a network change.

None of them holds a token, key, SDP, address, URL, device id or anything a conversation says.
Text from the other end, such as a close reason, is not logged either.

A control reply that fails in transport (connection loss, transfer timeout,
protocol error) is a failure even when its status line had already arrived.
Treated as success, a `200` command poll whose body was lost dropped the
commands the hosted service had just leased; they came back only after the 30 s lease
lapsed, and each session's queue waited behind them. The daemon logs a poll
that lost its leased commands and every failed command acknowledgement.

Event uploads to `/v2/events:append` hold at most 100 events and at most
768 KiB of encrypted envelopes, below the hosted service's 1 MiB request limit; a single
event is always sent alone. When the hosted service, or a proxy in front of it, still
answers 413 (with or without a JSON body), the daemon halves that session's
batch and retries from the same cursor, down to one event, and doubles it again
after each accepted batch. Any other failed upload makes that session generation
wait before its events are sent again, one second doubling on each consecutive
failure: up to five minutes after a refusal (a 4xx other than 401, 408 and 429,
such as `stale_generation` for a session the hosted service has deleted), up to one hour
after `409 event_cursor_gap` (the hosted service waits for a cursor this journal has
already pruned, so retrying cannot fill the gap), and up to one minute when the
hosted service cannot be reached or fails, a wait that the next successful heartbeat
ends. New journal events do not shorten the wait; without it, every
event of every session retried each refused upload. A 401 waits only for the next
credential, and an accepted batch clears the wait. The daemon remembers the
cursor the hosted service accepted through for each session generation, so an upload
pass (on every heartbeat and journaled event) skips sessions that are in
flight, waiting, or have nothing newer without reading the journal. Streamed deltas and `item.completed` envelopes also
carry a plaintext `itemKey` (a truncated SHA-256 of session, generation and
item id, never the id itself), and a completion whose cloud payload holds the
item's whole text carries `supersedesDeltas`, so the hosted service can drop the
streamed copy the way the local journal does. Neither field is inside the
signed content. `itemKey` is a public linkage value: it hides the item id
from casual reading, but the hosted service knows session and generation and can
confirm a guessed provider item id. Each session's cloud cursor is registered with the
journal once per sign-in, not on every upload, and an acknowledgement at or
behind the stored cursor writes nothing. Advancing ACKs commit a monotonic cursor
and durable cleanup queue together. Physical raw deletion is eventual: each pass
visits at most eight queued generations and 128 raw candidates, deletes at most
1 MiB, and rechecks the slowest client's fence. It only removes a contiguous raw
prefix; unsupported rows hold the rest of their generation's tail so raw replay
expiry remains explicit. Reopen/idle maintenance resumes queued work; see [ADR 0049](decisions/0049-bounded-acknowledged-delivery-cleanup.md).
Global orphan GC runs after advancing ACK cleanup, at open, after a session delete,
every 256 command results and on idle maintenance. Each transactional pass scans up
to 32 metadata and 128 chunk candidates, deletes at most 1 MiB, and persists cursors
for restart/wrap. A generation with pending raw delivery is deferred without a JSON
backlog scan; retained replay references protect shared payloads. Unreachable chunks
may wait for later passes. Oversized legacy blobs and malformed rows remain retained;
see [ADR 0048](decisions/0048-bounded-global-payload-gc.md).

Command results, remote audit, deletion tombstones, orphan client cursors and
orphan background tasks each have a transactional metadata-retention lane. Per
table, one pass visits at most 256 age/orphan plus 256 cap candidates and deletes
at most 256 rows/1 MiB across both scans. Durable rowid cursors resume at reopen or
idle maintenance. Command/audit caps retain the latest 10,000 accepted writes by
rowid rather than timestamp, so clock rollback cannot immediately evict a new
result. Fixed 10,001-entry cutoff discovery avoids backlog sorting. Busy work
defers; failed deletions/state writes roll back the lane. These are eventual
physical caps, not a hard storage quota; see [ADR 0050](decisions/0050-bounded-journal-metadata-retention.md).

Cloud envelope cache cleanup has its own 256-candidate/1-MiB maintenance lane.
Only rows with receipts for their exact sent ciphertext are eligible. An additive
receipt flag defaults to pending for legacy/new cache; pre-dispatch verification
resets it for retries. Receipt and a versioned hosted service/workspace/machine/key-scoped
recovery cursor commit together before credential mirroring and raw ACK; restart
repairs these later steps without re-encrypting already accepted events.
Old account callbacks and old raw cloud cursors cannot authorize a replacement
cache row's deletion. Invalid envelope recovery removes one exact identity before
retry, with a 1-MiB stored-column bound and checked transaction. Unsupported or
legacy unmarked entries remain for separate recovery; see
[ADR 0053](decisions/0053-bounded-cloud-event-cache-cleanup.md).

The journal records its format in `PRAGMA user_version`. A daemon refuses a
journal newer than its `journal_format::current` before writing anything, and
startup compaction leaves such a journal untouched
([ADR 0095](decisions/0095-journal-format-version.md)).

Deleted rows return their space to the disk (#128). A new journal is created
with `auto_vacuum = INCREMENTAL`. An older one moves to it once at daemon start,
before the endpoint listens:
- the daemon holds `<journal>.lock`, so there is one daemon per journal (it waits
  up to 5 s for a daemon that is being replaced);
- its connection uses `locking_mode=EXCLUSIVE`. SQLite refuses that while any other
  connection has the journal open, including a daemon from before the lock, so
  the move waits for the next start and the file is not touched. The lock is
  held until after the rename;
- it creates an owner-only `<journal>.compact-private` directory and runs
  `VACUUM INTO` its `journal.sqlite` child (ADR 0087);
- it checks the copy (`quick_check`, the same schema, incremental vacuum);
- it requires owner-only permissions on the completed copy on POSIX, syncs it
  and renames it over the original, then syncs the directory.

The move runs only when the free disk exceeds the kept data plus the larger of
256 MB and 10%. Otherwise it waits for the next start. If a move is interrupted,
the original stays whole and recognized staging files are removed at the next
start. Unsupported entries or permissions are preserved for repair and reported
as migration failure; cleanup never recursively removes a staging directory. The move
takes as long as one read of the kept data.

After that, once a minute while no session is active, up to 4,096 free pages
(16 MB at 4 KiB) go back to the disk in one transaction. A passive checkpoint
then copies the smaller size into the file. It never waits for a reader: if a
reader holds frames back, the next run finishes it. Emptying the log runs
without the busy timeout. It is skipped while someone still reads the log: the
file has already shrunk, and the next write reuses the log. Compact now uses the same
reclaim with batches of 32,768 pages (128 MB) (ADR 0108).

Before an event enters the cloud encryption and retry path, the daemon projects
command lifecycle payloads to the full command text plus identity, status and
exit code. It removes aggregated output, output deltas and command actions. The
local SQLite journal remains unchanged and authoritative, while neither hosted service
ciphertext nor mobile replay carries command output. A phone reads one command's
output tail (`session.output.read`) or a bounded JPEG of an image the journal
references (`session.media.read`) on demand; neither result is stored on the
hosted service. The same `session.media.read` with a worktree-relative `path` instead of
`media_ref` previews an image from the session's worktree as it is on disk now
(no revision fence; symlinks, paths escaping the worktree and files over 16 MB
are refused). Previews are decoded off the daemon's main thread, on a pool of
two threads with at most 16 reads waiting or running; a read beyond that answers
`busy` at once. They are scaled to at most 1280 px and flattened onto white.
A provider's viewed or generated image is opened without blocking and kept only if
the opened file is regular, so a path replaced by a FIFO cannot stall the daemon.

At startup the daemon also deletes every canonically named media file that no
remaining reference names, so a daemon stopped between removing a deleted
conversation's references and its media, or between writing media and referencing
it, leaves nothing behind once it starts again. Media cleanup first validates a
complete reference catalog: canonical digest
files, regular nonsymlink entries, at most 4 MiB per file, 16 MiB total and 4,096
directory entries. Unknown, unreadable or over-budget ownership defers deletion;
capacity can remain above its limit pending recovery. Valid ownership retains the
existing eviction order. This guard does not establish reference-write durability
or a cross-file transaction; see ADR 0065.

Reference-based previews share the bounded ownership parser and require canonical
references and nonsymlink roots (ADR 0069). The daemon verifies the bounded image
bytes against their SHA-256 and decodes that snapshot through QBuffer; unknown
ownership or mismatched bytes returns media_unavailable without modifying files.

SessionHost prepares fork media ownership inside the journal before-commit
phase (ADR 0068). Unknown source metadata or conflicting destination ownership
fails the final fork transaction; the staged history becomes purge work
(ADR 0094). Matching ownership supports retry after commit failure;
extra prepared references can be reclaimed after reopen using the live catalog.
This is ordering across two stores, not a filesystem/SQLite atomic transaction.

Image attachment and externalization publish new references only after a checked
ownership-file commit (ADR 0067). The store preserves unsupported metadata and
writes unique canonical hashes atomically with owner-only permissions; failure
uses the existing omission path. Blob/ownership/database coordination remains
separate, and a failed ownership update can leave unreferenced blob bytes.

Media deduplication checks the existing file type, size, bounded contents and
owner-only permissions before publishing a blob reference (ADR 0066). Unsupported
entries are preserved for repair. The store rejects symlinks at its requested
directory and blob paths; ancestor races and reference durability remain separate.

Codex `fileChange` items are journaled with a worktree-relative `worktreePath`
on each change, or `outsideWorktree: true` when the file is not beneath the
worktree, so a phone can open the changed file. Codex account rate limits
(`account/rateLimits/updated`) are journaled as a `usage.limits` event, with
`provider: "codex"`, on every Codex conversation that is starting or running a
turn, as the Claude sidecar already does for its plan limits.

Cloud commands, whether from mobile or the web console, run only an explicit set
of session operations: create, start turn, rename, steer, interrupt, delete,
approval and question answers, pending approvals, configuration, execution
policy and mode, attachment staging, projected transcript restore, the output
and image reads above and read-only workspace files. Journal reads (`session.list`, `attach`, `events_after`,
`transcript_page`, `transcript_window`, `transcript_large_event`) return
unprojected payloads and `client.ack_cursor` moves local retention, so those
remain local-only and are rejected remotely.

Read-only workspace files open each path component relative to the worktree
root without following symlinks and require a regular file, so a component
swapped for a link after validation cannot escape the worktree and FIFOs cannot
block the daemon. `.git` is rejected case-insensitively. On Windows, junctions and
other reparse points that name another path count as symlinks (`core/PathLinks.h`),
and what the system opens must also resolve inside the root, which covers Win32
spellings of the same folder. Checking and opening are separate steps there, so
Windows does not have the Unix guarantee against a component swapped in between.

A file system can accept several spellings for one stored name: APFS does not tell names apart
by case or Unicode normalisation. On macOS the secret, `.git` and ignore rules are therefore
applied twice: to the requested path, and to the stored name the system reports for the handle
that was opened (tree entries the same way). Git is asked about both the stored and the composed
(NFC) form, and either being ignored withholds the file. A file the system cannot name is not
read. The paths returned to the device are unchanged.
A diff is made against a private copy of the bytes read from that checked handle, so Git does
not open the worktree path again; files over 32 MiB are reported as oversized. Search asks the
ignore rules before a file's matches count toward the limit.

Windows applies the same two passes. A request segment that holds `:` or ends in a dot or a space
is refused, because Win32 would open something else than it says. The stored name then comes
from the handle that reads (`GetFinalPathNameByHandle`, on-disk names only, never the spelling
used to open it), which expands 8.3 names and restores the on-disk case even when Git is set to
compare case. Tree entries are judged the same way and a junction names itself.

Paired devices see only what the repository shares. Git-ignored paths (build
output, `node_modules`, local config) and paths that usually hold credentials
(`.env` and `.env.*` except `.example`/`.sample`/`.template`, `*.pem`, `*.key`,
`*.p12`, `*.pfx`, SSH private keys, `.npmrc`, `.netrc`, `.git-credentials` and
similar) are left out of tree listings and search. File, diff and image reads of
them fail as `permission_denied`. In a repository, search goes through
`git ls-files --cached --others --exclude-standard`, so ignored folders don't use
up its 5,000-file, 350 ms budget. `truncated` is set only when files remained.
The policy fails closed. When the root or a parent holds `.git` and Git cannot
evaluate it (corrupt index, bad config, timeout), tree, file, diff, image and
search requests fail as `unavailable`. Only a folder outside any repository is
walked without the ignore check. A diff covers exactly the requested file: the
pathspec is literal, and the request fails as `invalid_path` when the path is a
directory on disk, in the index or in `HEAD`.

A workspace may be a folder below the top of its repository. A device then reads
that folder alone and every path is relative to it: the modified list asks Git
for that folder only, so a rename across its edge reads as an addition or a
deletion, and patch headers omit the folders above it. The revision still follows
the status of the whole repository, and hashes content below the folder only.

Every git command on the read path runs with the hardened arguments and
environment: no optional locks, fsmonitor and the untracked cache off, no pager,
external diff, ssh command or credential helper, and inherited
`GIT_DIR`/`GIT_WORK_TREE`/`GIT_INDEX_FILE` cleared. Each configured
`filter.<driver>` (from `git config --get-regexp`) also gets empty `clean`,
`smudge` and `process` overrides through `GIT_CONFIG_COUNT`/`GIT_CONFIG_KEY_n`,
which keep a driver name containing `=` intact, so a repository's filter never
runs during status or diff. If the drivers cannot be listed, the read fails.
Diffs use `git diff-index`, because porcelain `git diff` rewrites the index
after rehashing stat-dirty files even with optional locks off. As a result, Git LFS files can appear modified to a phone.
Remote worktree creation uses the same environment with fsmonitor off. Its
checkout still runs the repository's hooks and filters, just as
`git worktree add` does on this machine.
The daemon adds one worktree to a repository at a time (`WorktreeAddition`), whether for a
phone, a team's task or leader, or an agent job: an add reads every registered worktree, and
git fails on an entry another add has half written. A git started outside the daemon can still
meet one.
A redelivered `session.create` (its acknowledgement was lost) answers with the
result the first attempt journaled instead of running git again, so the phone
never sees `branch_exists` for a conversation that started. Paired devices can
create at most 10 worktrees per repository per hour (counted by the Git common
directory, so every checkout of a repository, bare or not, shares it), and none while the
repository's volume has less than 2 GiB free; both refuse with
`worktree_quota_exceeded` before git runs (`RemoteWorktreeQuota`, in memory,
#86).

Every remote command that can change something is recorded in the journal's
`remote_command_audit` table when it is acknowledged: command id, kind, the
sending device id and key version its content names, session id, result code
and time (#86). Kinds known to read (`remoteCommandMayChange` in
`RemoteAudit.cpp`) and the `attachment.stage.*` steps of an upload (the message
that sends the attachment is recorded) are left out, so a kind this build does
not know is recorded. A `session.create` row names the conversation it created. A redelivered command keeps the row of its first outcome. A command
whose signature did not verify against a pinned device is recorded with that
refusal's result code, so the device id is the one it claimed. Rows are kept
for 90 days and at most 10,000, applied by the journal retention pass and by
every 256th audit row (a command refused before it ran stores no command result
to trigger that pass). The local `remote.audit` request returns them
newest first (`limit`, 1–500, default 100; `device_id` to show one device's).

Workspace file reads are fenced by the worktree revision the daemon publishes in
each heartbeat (a hash of HEAD, the status and dirty content). The hosted service only
accepts a read naming the revision it lists, which trails the worktree by up to a
heartbeat while an agent edits it. A read naming a revision the daemon published
for that session in the last 10 minutes is served from the worktree as it is
now and answers with the requested revision, without running git again. Any
other revision is recomputed with git before and after the read and fails as
`stale_revision` when it differs. Heartbeats compute revisions on their own
thread, so they never queue a phone's read. Otherwise a heartbeat publishes the
cached revision (`WorktreeRevisionCache`) and runs git for a worktree again only
when its revision is due:

| What happened | Next computation |
| --- | --- |
| `HEAD`, its ref or `logs/HEAD` changed, or a conversation changed state (the end of a turn does) | Next heartbeat |
| A conversation recorded an event, or `index` changed | Next heartbeat, then at most once a minute for each of the two |
| Nothing; only an edit made outside any conversation could have changed it | After 2 minutes, doubled each time the revision comes out the same, up to 10 minutes, or 60 when every conversation on the worktree is archived |
| A device read files of the worktree in the last 10 minutes | At most 2 minutes after the last one |
| git failed or timed out | Next heartbeat, then after 30 seconds, doubled up to 10 minutes; no revision is published meanwhile |
| The worktree is gone | Never; no revision is published |

The git files are found by walking up from the workspace, as for subfolders of a
repository. The cache is in memory, so the first heartbeat after a restart
computes every worktree. An older revision never changes what a read returns; a
device only learns later that something changed.

The daemon process
runs with umask 077; its state and token directories are owner-only, and the
token, journal and SQLite WAL/SHM files are 0600. Both daemon and local client
limit raw token files to 4096 bytes before trimming, with at least 32 trimmed
bytes. On Unix, descriptor-based admission rejects symlinks, nonregular files,
another UID or group/other permissions. Refusal preserves the file for repair;
ancestor-directory and non-Unix ACL guarantees are not implied (ADR 0078).

The local Qt client's unread socket buffer is capped at one maximum IPC frame
plus its four-byte header, including the hello phase. Paused dispatch applies
backpressure; valid pipelined frames resume without loss (ADR 0079). This is not
a process-wide memory or request-work limit.

Advanced model, effort and execution controls are revision-fenced daemon
commands backed by the active adapter's advertised capabilities. Encrypted
attachments use bounded, individually durable command chunks and a locally
validated staging journal; see
[ADR 0007](decisions/0007-capability-configuration-and-attachment-staging.md).
A staged text file reaches the provider as its own text block, quoted by
`remote::quotedAttachment` exactly as the Agent Workspace quotes a local file: random
tags the file cannot contain, its name on one line and its contents unchanged. This marks
the file as quoted material; it is not a guarantee about what a model does with it.

The 24-hour local staging expiry runs bounded passes at reopen, valid upload begin
and idle maintenance: at most 32 manifests and 128 chunks share a 1-MiB mutation
budget. An `expiring` manifest reserves its session/generation/attachment identity
until every old chunk is removed; reads/commit/new begin cannot adopt that retired
upload. Begin/read/commit/chunk operations check the 24-hour eligibility directly,
so an expired ID beyond the sweep window cannot remain usable. Draft quotas count
only usable manifests, while expired identities remain reserved until cleanup.
Current and unknown-format parents protect their chunks. Cancellation retains a
retiring identity and cannot touch a newer manifest revision; remaining mixed
revisions keep the retirement marker until bounded cleanup finishes. Deletions,
retirement markers and durable rowid cursors commit together; busy work defers.
Explicit cancellation reads at most 128 chunk candidates, including other
revisions, and shares a 1-MiB mutation budget with the manifest. It releases an
empty identity immediately; otherwise it commits the retirement marker and the
bounded chunk deletion together. Unsupported/oversized manifests fail unchanged;
oversized chunks remain reserved for recovery. See
[ADR 0051](decisions/0051-bounded-staged-attachment-expiry.md) and
[ADR 0054](decisions/0054-bounded-attachment-cancellation.md) for limits and retries.

Assistant/tool lifecycle payloads larger than 256 KiB use the bounded, versioned
chunk and terminal-manifest representation in
[ADR 0006](decisions/0006-bounded-large-transcript-events.md). Local Desktop
reassembles them losslessly through bounded fragment requests. A transfer may arrive in at
most 4,096 in-order fragments, so its bookkeeping stays bounded however the sender splits it
(the daemon sends whole 96 KiB chunks); every opaque cloud
event remains below the existing cap. Mobile must implement the ADR handoff and
an authenticated cold-fragment fetch before claiming cold large-item coverage.

### Owner file operations (ADR 0144 phase 3)

A machine's workbench's Explorer and editor read and write the machine's files with
`fs.list`, `fs.stat`, `fs.read`, `fs.write`, `fs.rename`, `fs.remove` and
`fs.mkdir`, advertised as the hello feature `fs/1` (`OwnerWorkspaceFiles`,
apps/daemon/src/workspace). They are accepted only on the local socket, the one
the owner forwards over SSH included; Control v2 gets `forbidden`. They give the
account's own access, not the paired-device view above: ignored and credential
paths are listed and writes are allowed.

- **Scope.** A path must be absolute and, once its nearest existing ancestor is
  resolved through every link (symlinks and, on Windows, junctions), lie inside a
  registered worktree (`outside_workspace`), so `..` and links cannot leave it. A
  link that leads nowhere is refused too, since a write would land at its target.
  `fs.remove` and `fs.rename` also require the folder holding the named entry to
  resolve inside, since an entry outside may itself be a link leading back in.
  A worktree's root cannot be renamed or removed (`forbidden`).
- **Opening and saving.** A file is read through descriptors opened folder by folder
  from the checkout's root without following a link, so a link swapped in after the
  check is refused; Windows checks each folder just before opening the file. A save
  goes to the resolved path. `QSaveFile` opens it by name, so a folder swapped for a
  link in that last moment is still followed.
- **Replaced roots.** Worktrees are registered by their resolved path. One that no
  longer resolves to itself, or is a link itself, is left out of the scope: files,
  watches and new terminals there answer `outside_workspace`, as search already did.
  A checkout that moved and left a link behind looks the same on disk, so it has to
  be added again where it is now; its conversations keep working meanwhile. On
  Windows a root that is a junction is refused too, but a folder *above* the root
  that is replaced by a junction after registration is not detected.
- **Git paths.** Git commands take no path that goes through a junction or ends at
  one, since Git walks into it. On Windows `git add` and a working-tree `git diff`
  of a folder are refused (`outside_workspace`) when a file Git would reach there
  lies behind a junction. A Windows `.lnk` shortcut cannot be saved (`unwritable`):
  saving would replace the file the shortcut names.
- **Size.** `fs.read` and `fs.write` take files up to 512 KiB, base64 in the
  frame (`too_large`). With the hello feature `fs.parts/1`, `fs.read_part` and
  `fs.write_begin`, `fs.write_part`, `fs.write_commit` and `fs.write_abort`
  (`OwnerFileParts`) move files up to 16 MiB in parts of that size, with the
  same scope, revision check and atomic replacement. A path that leads to another
  file by the commit is a `conflict`. `fs.list` returns at most 5,000 entries with
  `truncated`.
- **Revisions.** `fs.read` and `fs.stat` return the file's SHA-256. `fs.write`
  replaces the file atomically (`QSaveFile`) only while it still has
  `expected_sha256` (`conflict`), and `create_only` refuses an existing name
  (`exists`).
- **Late changes.** With `fs.sent_clock/1`, requests that change files carry
  `timeout_ms` and `sent_clock_ms`, as Git commands do. One that would be answered
  after the client stopped listening gets `fs_expired` and changes nothing; a late
  step of a large save drops that upload
  (`docs/decisions/2026-12-26-file-change-sent-clock.md`).
- **Regular files only.** A file is opened without waiting and checked on the open
  descriptor, so a pipe or a device that takes its place, even before
  `fs.write_commit`, is refused (`not_a_file` for a save) and never stops the daemon.
- **Removal.** `fs.remove` moves the item to the account's trash (the XDG trash
  on Linux). When the item is on another disk whose top folder the account
  cannot write, the daemon copies it to the trash in the account's home and then
  removes only what it copied. That copy is limited to 5,000 entries and 64 MiB,
  and is refused when the item changes meanwhile or holds something that cannot
  be copied. The original is first renamed to `.faifocode-trash-<id>` in its own
  folder, so a program that writes to the old path cannot lose text in what is
  being removed. Each entry is compared again right before it is removed. If one
  changed, it and the rest get their name back, and the trash keeps the complete
  copy. If something new has that name by then, the message gives the temporary
  one. A program that already had a file open and writes between that comparison
  and the removal is not detected.

### Owner file watch (ADR 0144)

`fs.watch` `{path, directories, files, git, reread}` reports changes made on the machine
to the connection that asked, under the hello feature `fs.watch/1`
(`OwnerWorkspaceWatch`). It is accepted on the local socket only; Control v2 gets
`forbidden`. Paths follow the scope rule above, and those outside it are left out. They
are checked again each time a folder is about to be watched, since a folder may have been
replaced by a link meanwhile: one that leads out of the checkouts is not followed.

- **Set.** Each request replaces the connection's whole set. `fs.unwatch` or the
  end of the connection clears it.
- **Added entries.** The window reads an entry before it asks to watch it. The daemon
  remembers where each entry led and its file number, size and times when this
  connection read it with `fs.read`, `fs.list` or `fs.read_part` without a `length` (a
  part with one is a sample of the file's type). An entry the request adds is reported
  once when they differ, however late the request arrives and also when its folder was
  watched already. So is one that was not read on this connection, or was written within
  two seconds of being read, since file times can be that coarse. `reread` leaves that
  out: the window reads everything after the reply, as it does on a new connection.
- **No answer.** The window sends a request again five seconds after it went unanswered
  on a live connection. One that does not fit a frame is not sent, since that would end
  the connection: the window sends `fs.unwatch` and falls back to Refresh.
- **`fs.changed`** `{path, directories, files, git}` names what to read again. It
  carries no content. Changes are gathered until they pause for 200 ms, for one
  second at most. They stay gathered while the connection has more queued than the mark
  at which the daemon stops reading its requests, so a client that stopped reading gets
  one notice later instead of a full queue.
- **`fs.watch.state`** `{path, state, message}` says whether the checkout's Git
  status is covered: `watching`, `limited` or `unavailable`.
- **Git.** The Git directory and every folder Git does not ignore are watched. The
  folders are found off the main thread; links and nested repositories are left out.
- **Limits.** 2,000 shown folders, 1,000 files and 8,192 folders per checkout, and
  16,384 watches for the daemon. When the shown items do not fit, or inotify
  refuses them, the request fails with `watch_limit` and nothing stays watched.
  Otherwise the state is `limited`: the checkout's other folders give way first, then
  its Git directory.
- **The way to an entry.** Every folder inside the checkouts that holds a step of an
  entry's path is watched too, a link's target included. When a step is replaced, the
  entry is resolved and watched again, and reported when it leads elsewhere. These
  folders count as shown ones for the limits. An added entry that leads nowhere inside
  is reported once, since it may have been inside when it was read.
- **Replaced checkout.** On Linux a checkout whose root is moved away or replaced by a
  link is let go at once and its state becomes `unavailable`. Without inotify (a daemon
  on macOS) nothing reports that, so the state stays `watching` until the next request;
  changes made where the link leads are not reported on either.
- **Overflow.** When inotify drops events, every watched path is registered again, since
  its folder may have been replaced, and everything in the set is reported.
- **Elsewhere.** Off Linux the daemon uses `QFileSystemWatcher`, which does not
  see writes to files that are not open in the window.

### Owner search operations (ADR 0144 phase 3)

A machine's workbench's Search and Quick Open use `search.start`, `search.next` and
`search.cancel`, advertised as `search/1` (`OwnerWorkspaceSearch`,
apps/daemon/src/workspace). Like `fs.*` they are for the local socket only.

- **Start.** `search_id` is chosen by the client, so a request replayed after a
  reconnect finds the search it began. `path` must be a registered worktree
  (`outside_workspace`), and `kind` is `files` or `text`. A text search takes
  `query`, `match_case`, `whole_word`, `regex`, `include` (globs, `!` excludes)
  and `open_files`, the relative paths the client searches itself.
- **Pages.** `search.next` takes a `cursor` and returns `items`, the next
  `cursor` and `done`, with `truncated` and `timed_out` at the end. It waits up to
  1 second when nothing is ready. The last page can be asked for again. On a slow link a
  page waits its turn with the answers of Git and Atlas ("Large answers" in docs/git.md).
- **Items.** Relative paths for `files`. For `text`, `{path, matches}` with each
  match as `[line, column, length, preview]` and `more` when the file goes on in
  the next item, or `{path, open}` for a file named in `open_files`.
- **Scope.** The listing and matching are core's, on worker threads: what Git
  ignores and anything behind a symlink is left out, and so are files over 5 MiB.
- **Limits.** 50,000 files unless the client asks for more, up to 200,000;
  10,000 matches; 32 MiB of results; 64 MiB of Git listing; 8 searches
  (`search_busy`); 60 seconds. A search nobody asks about for 30 seconds is
  dropped (`search_expired`).

### Atlas bundles of a machine

A machine's workbench lists and copies `*.ketatlas` bundles with three requests, advertised as
`fs.bundles/1` (`OwnerAtlasBundles`, apps/daemon/src/workspace; see the
[decision](decisions/2026-12-22-linux-machine-atlas.md)). Like the other `fs.*` they are for
the local socket only. They read; nothing is written, installed or started on the host, and
`atlas.*` stays what a paired phone uses.

| Request | Payload | Reply |
| --- | --- | --- |
| `fs.find_bundles` | `path`, a registered worktree; optional `manifest`, the absolute path of one `atlas.json` in it, to describe only that bundle | `bundles`: `path`, `title`, `description`, `screens`, `flow_count`, `flows`, `size`, `modified`; `truncated` |
| `fs.list_bundle` | `path`, the bundle's folder | `files`: `name`, `size`, `sha256`; `empty_folders`, those without a listed file; `size`; `left_out`: `links`, `hidden`, `other` |
| `fs.read_bundle` | `path`, `files`: `name`, `size`, `sha256` as listed | `contents`, base64, in the order asked for |

- **Scope.** The folder must lie in a registered worktree (`outside_workspace`) and not be a
  link itself (`linked`). Files are opened folder by folder without following a link, as in
  "Opening and saving" above. Links, dotfiles, pipes and names that are not UTF-8 are left
  out of the listing and counted.
- **One state.** `fs.read_bundle` answers only when every file still has its listed digest
  (`conflict` otherwise). A larger file comes through `fs.read_part`; the window compares the
  whole of it with the listing.
- **Limits.** 4,000 files, 64 MiB for a bundle and 16 MiB for a file, checked before anything
  is hashed (`too_large`); 20,000 entries and 32 folders deep; 448 KiB of names in a listing
  and 768 KiB of found bundles, so that a reply fits its frame; 64 files and 512 KiB for one
  `fs.read_bundle`.

### Terminals of a Linux machine

The daemon of a Linux host runs shells for a machine's workbench
([decision](decisions/2026-12-22-linux-machine-terminal.md)). `TerminalHost`
(apps/daemon/src/terminal) owns the sessions, `HostShell` the PTY and the
processes in it, and `TerminalHistory` the output that is kept. Hello offers
`pty/1` and `pty.close_checked/1` on Linux only; the desktop needs both. The
desktop's side is `DaemonPtyBackend` (modules/remote/src/terminal).
`DaemonClient` sends `pty.*` outside its limit of 16 calls in flight and never
sends one again after a lost connection. The operations are accepted
only on the local socket, like `fs.*`: Control v2 gets `forbidden`, and a daemon
on another system answers `unsupported`.

| Request | Payload | Reply |
| --- | --- | --- |
| `pty.open` | `path`, `rows`, `columns`; optional `shell_integration` (off when absent) | The attach reply and `shell_integration`: `bash`, `zsh`, `fish` or `none`, what was loaded |
| `pty.attach` | `terminal_id`; optional `offset`, `rows` with `columns`, `previous_attachment_id`, `client_id` with `attempt`, `take_over` | `attachment_id`, `reset`, `offset`, `live_offset`, `input_offset`, `paste_open`, `rows`, `columns`, `path`, `shell`, `no_new_privileges` |
| `pty.write` | `terminal_id`, `attachment_id`, `offset`, `data` (base64) | `input_offset`, also when refused |
| `pty.ack` | `terminal_id`, `attachment_id`, `offset` | |
| `pty.resize` | `terminal_id`, `attachment_id`, `rows`, `columns` | |
| `pty.detach` | `terminal_id`, `attachment_id` | |
| `pty.close` | `terminal_id`; optional `attachment_id`, `client_id` | Sent when the shell and its processes have ended |
| `pty.list` | | `terminals`: `terminal_id`, `path`, `shell`, `started_at`, `attached`, `rows`, `columns`, `state`, `program` or `exit_code` and `signal` |

| Event, to the attached client only | Payload besides `terminal_id` and `attachment_id` |
| --- | --- |
| `pty.output` | `offset`, `rows`, `columns`, `data` (base64); a full replay starts with `reset`, `prologue` and `live_offset` |
| `pty.exited` | `offset` where the output ends, `exit_code`, `signal` |
| `pty.detached` | `reason`: `taken_over` or `closed` |

- **Scope.** `path` must resolve inside a registered worktree. It is where the
  shell starts, not a sandbox.
- **Errors.** `not_found`, `not_attached`, `attached_elsewhere`, `session_limit`,
  `start_failed`, `terminal_exited`, `input_gap`, `input_full`, `input_too_large`,
  `invalid_grid`, `invalid_request`, and those of `fs.*` for `path`.
- **Shell integration.** When asked, the daemon starts bash, zsh or fish with the
  scripts of `faifocode_shell_integration`, the same as the app uses for its own
  terminals. They print OSC 133 and OSC 7 marks as ordinary output. The user's
  files are read as usual and never edited.
- **Reconnecting.** A client sends the `offset` it has consumed and its previous
  attachment id. It gets the missing bytes, or a full replay when they are no
  longer kept. When the answer to an attach was lost, the client does not know its
  attachment: it is known again by its `client_id` and a higher `attempt`. Only the
  user's choice sends `take_over`.
- **Closing.** With an `attachment_id`, which may be empty, `pty.close` answers
  `attached_elsewhere` while another client is attached. A daemon with this check
  advertises `pty.close_checked/1`; the first ones with `pty/1` lack it. The desktop
  always sends the id, and waits for the answer to an attach on its way before it
  closes.
- **Limits.** 16 sessions, 1 MiB of output kept for each. Unacknowledged output
  stops at 256 KiB for a session and 512 KiB for a connection. The sessions of a
  connection send in turn, one event of at most 48 KiB at a time, and the one
  that sent longest ago goes first.
- **Ending.** Closing sends SIGHUP to the terminal's processes and SIGKILL two
  seconds later, except to those that ignore SIGHUP (`nohup`) or left the
  session (`setsid`, tmux). A detached terminal with no program running closes
  after 24 hours.
- **Updates.** `daemon.prepare_upgrade` and `daemon.stop_if_idle` answer
  `daemon_busy` with `open_terminals` while a shell runs.
- **Privacy.** The shell's environment is built from an allowlist. Input, output
  and environment are never logged or written to disk.

## The agent's browser tab

`browser_tab.view/1` carries the state and pictures of the agent's pages from the browser worker to
the owner's app ([decision](decisions/2026-12-28-agent-browser-tab.md); messages and limits in the
[contract](../specs/002-agent-browser-tab-watch/contracts/browser-tab-view.md)). The daemon side is
`browser_tab::Host`, owned by `SessionHost`; `LocalIpcServer` is its only route in and out.

- **A credential of its own.** Each Claude, ACP and Codex browser worker gets the socket and a
  random token of its conversation and generation in `FAIFOCODE_BROWSER_TAB_SOCKET` and
  `FAIFOCODE_BROWSER_TAB_TOKEN`. A `browser_token` connection may send only `browser_tab.worker.*`
  reports. It is not an agent or owner connection, neither credential is accepted for the other, and
  it ends with its conversation or generation. Codex receives one dotted config key per variable, so
  the launch environment with the origin policy stays.
- **Owner only.** Watching and bringing a browser window to the front need the local owner token.
  Agent, browser, Control v2 and peer routes
  answer `forbidden`. `daemon.hello` lists `browser_tab.view/1` in `features` only, never in
  `capabilities`, under the same conditions as `pty/1` (protocol minor 1 or later).
- **Answers.** `browser_tab.subscribe` answers `{conversations: [...]}` with each conversation that
  has pages or window state. Each element matches the payload of `browser_tab.pages`.
  `not_found` and `limit_reached` are error codes of a failed answer. `next` and `unwatch` of
  an unknown watch answer `not_found`, as does `show_window` when the named page has no live window.
- **Replaced worker.** The newest worker speaks for its conversation. The watches on the earlier
  one's pages end, and it is told `unwatch` while it is still connected.
- **Nothing recorded.** Titles, addresses and pictures stay in memory. They never enter the journal,
  a session event or a log, and errors do not repeat a payload.
- **Bounded.** At most 64 pages per conversation and 2 watches per page; titles are cleaned again.
  A watch has one picture outstanding and the daemon keeps only the newest one of a watched page, so
  a slow client is paced instead of filling its connection. The last watch that ends stops the
  screencast.
- **Send buffer.** On macOS and Linux, a connection that sends `browser_tab.watch` gets a 256 KiB
  socket send buffer, best effort. macOS gives a local socket 8 KiB and the desktop takes one such
  piece in each pass of its event loop, so a picture took about a third of a second. No other
  connection changes, and Windows pipes are left as they are. The daemon's limits on unsent bytes
  do not see what the kernel holds, which grows by at most that buffer (Linux doubles the number
  asked for) on a watching connection.
- **Stop.** Every accepted `session.interrupt` tells the worker `stopped`; the next turn tells it
  `running` before the provider gets it.

## Target structure

```text
apps/daemon/
  src/main.cpp
  src/service/        process lifetime and configuration
modules/remote/
  src/DaemonClient.*  authenticated Desktop IPC, startup, retry, and replay
modules/accounts/
  src/device/         device registration and credential references
tests/daemon/         lifecycle, authorization, reconnect, and isolation tests
```

Protocol code should be transport-independent. The desktop and daemon may link
`modules/remote`, but neither should include the other's executable internals.

## Trust boundaries

```text
mobile app
  -> hosted gateway
     -> FaifoCode Control API
     -> the hosted service
        -> outbound daemon connection
           -> local capability check
              -> process or workspace operation
```

- Expose no unauthenticated public listening port.
- Authenticate both the device and each remote session.
- Use short-lived session credentials; keep long-lived device keys in the OS
  credential store, never plaintext configuration.
- Authorize every operation by explicit capability and workspace scope.
- Treat hosted service messages, terminal output, filenames, and mobile input as
  untrusted data with bounded sizes.
- Make reconnect idempotent and prevent a stale client from reclaiming a newer
  session generation.
- Redact secrets and user content from routine logs. Security audit events must
  identify subjects/devices without recording command payloads by default.

**Devices are pinned, never taken from a service's word.** The daemon assumes the hosted service can be actively malicious: content, device identity and host identity must stay safe against it, while availability and metadata (sizes, timing, ids) are out of scope. `DevicePins` records each trusted device's id, key version and a fingerprint of both public keys in the daemon's credential file. A device row the service returns is only a hint. Session keys are wrapped, device-key answers accepted, peer offers verified and message-socket event links opened only for pinned devices whose keys match their pins; a removed or replaced pin closes that device's links at once. A pin comes only from an approval on this host of a claim whose keys reproduce its digest. Since ADR [Pairing without a second approval](decisions/2026-12-15-pairing-without-a-second-approval.md), the daemon approves the first such claim on a ticket it created by itself, with no confirmation code compared. Because the service issues the pairing secret, a malicious service that claims a ticket before the user's device does is paired. This is the one place the model trusts the service. `remote.pairing.approve` still carries the digest it approves, so the service cannot swap keys and digest together in between. The daemon never recomputes trust from what the service later says: it recomputes the claim digest itself and refuses a mismatch.

### Daemon challenge authentication

The daemon requests only `signatureVersion: 2` and `signatureAlgorithm: "Ed25519"` on both challenge issuance and credential redemption. Before signing, it checks the same scheme in the reply, the enrolled machine/key binding, ASCII identifiers and a canonical unpadded base64url nonce of exactly 32 bytes. Missing or legacy fields fail closed; there is no retry using a raw nonce signature.

The identity key signs UTF-8 compact JSON `["ketplus",2,"daemon-challenge",id,machineId,keyVersion]`, one NUL byte, then the decoded nonce. The fixed domain stops a verifier from obtaining signatures usable in other identity-key protocols. Existing cached credentials remain usable until refresh. See ADR 0036 for the contract and the compatibility rules. This documents the daemon's behaviour, not a deployment.

### Service address and sign-in

Production packages compile the service address into the desktop and daemon (`FAIFOCODE_PRODUCTION_RELEASE=ON`); developer builds use a configurable default. The service answers `/v2/...` at the root of its host. A base URL may still carry a path: every request and the message socket append their path to that base (`cloud/ControlEndpoint.h`); resolving an absolute path against it would drop it.

FaifoCode never asks for a password. Signing a Mac in is a browser handoff (RFC 8252 with PKCE S256, `cloud/CloudControlSignIn.cpp`):

1. `remote.sign_in` listens on a random `127.0.0.1` port (`BrowserSignIn`), starts a handoff with the installation ID, the loopback redirect, a random `state` and the code challenge, and answers with the service's authorization URL. The daemon refuses a page on another host than its service.
2. The desktop opens that page in the system browser, where the viewer signs in and approves.
3. The browser returns to the loopback port with a one-time code and the same `state`; a request with any other state is refused and does not end the wait. An `error` with the right state (the viewer declined, or the sign-in failed) ends the sign-in at once with a fixed message, "Sign-in was declined." for `access_denied`; `error_description` is never shown (#84).
4. The daemon redeems the code with the verifier and uses that user session once, to enroll the Mac. The session is not stored. Its subject's `displayName` and `username` are stored with the enrollment and removed on sign-out (ADR 0109).

`remote.status` reports `sign_in_pending` while it waits (ten minutes at most) and `sign_in_error` when it failed; `remote.sign_in.cancel` and sign-out stop it. Once enrolled, it reports `account {display_name, username}`. Settings → Account & devices and the Connections account strip show it. An enrollment made before ADR 0109 has no `account` until the next sign-in.

## Windows daemon (in progress)

The daemon and `faifoctl` build on Windows (MSVC, Qt 6) with the `daemon-dev` preset. What
differs from macOS/Linux:

- **Local IPC.** The endpoint is a named pipe, not a socket path. `DaemonPaths::socket()` returns
  `faifoengine-v0-<USERNAME>` (`faifoengine-v0-<USERNAME>` before FaifoEngine, still tried when the new one is absent) (a `QLocalServer` name; the pipe namespace is machine-wide, so
  the user is part of the name). `LocalIpcServer` keeps `QLocalServer::UserAccessOption`, which
  makes Qt create the pipe with a security descriptor that admits only the current user. The
  bearer credential in `local.token` is still required in `daemon.hello`; the pipe ACL is
  an additional boundary, not a replacement. `--socket` may still name another pipe.
  The pipe namespace is machine-wide and the name is predictable, so another account could create
  the pipe first and wait for a client to send it the credential. The ACL only protects the
  server's side. Before sending any credential, a client (`DaemonClient`, and the agent MCP
  server's connection) therefore calls `remote::serverRunsAsCurrentUser`: it asks the pipe for its
  server process (`GetNamedPipeServerProcessId`), opens that process's token and compares its user
  SID with its own; a different or unreadable user closes the connection unsent.
- **State and credential files.** Data lives under `%LOCALAPPDATA%\Ketsuite\FaifoCode`
  (`QStandardPaths::GenericDataLocation`). Mode bits and `umask` do not exist, so
  `DaemonService::start()` replaces the DACL of the state and token directories with one
  full-control entry for the current user, with inheritance blocked and object/container
  inherit set (`remote::restrictToCurrentUser`, `modules/remote/src/OwnerOnlyAccess.cpp`).
  The journal, its WAL/SHM files, the token and staged media inherit it. Unlike POSIX,
  `readLocalDaemonCredential` does not re-verify the opened file's owner/mode; it relies on that
  directory ACL and refuses symbolic links.
- **Credential store.** `DpapiCredentialBackend` seals each service record with
  `CryptProtectData` (current user scope, no UI) in `daemon\protected\<service>.dpapi`,
  written atomically. The cross-process store lock is a `CreateFile` handle opened with share mode
  0. Migration from the legacy plain file is not offered on Windows.
- **Shutdown.** `WindowsShutdown` handles console Ctrl+C/Break/close/logoff/shutdown by quitting
  the event loop, so the journal and endpoint close cleanly (the counterpart of `UnixSignals`).
- **Process trees.** The daemon places itself in a kill-on-close Job Object at startup, so every
  child it started ends with it. Each Codex, Claude and ACP provider process also gets a private
  nested job (`platform/ProcessTree`): `killProcessTree` terminates the whole job and the job is
  terminated again when the root exits, so shell wrappers and helper processes are not
  orphaned. A grandchild spawned between `CreateProcess` and the job assignment escapes the
  private job, but not the daemon-wide one.
- **Stop of a Claude turn.** The provider job above lives as long as the sidecar, and ending the
  Claude CLI alone leaves its commands running. On Windows the engine therefore sends
  `cliProcessTree` with `turn/start`; the sidecar then asks it (`cli/attach`, `cli/terminate`,
  `cli/release`) to hold the CLI in a job of its own (`platform/ChildProcessJobs`, without
  kill-on-close) before the prompt is sent. Stop terminates that job and the turn reports
  stopped only after the job holds no process. It ends everything the CLI started, including what
  a command detached on purpose: a development server, or a build service such as `mspdbsrv`,
  an sccache server, an MSBuild node or a Gradle daemon that this CLI started. FaifoCode's own
  background jobs run outside the CLI and are not affected. A turn that keeps a live Claude
  background task is only interrupted, so its CLI and commands stay; a CLI that hangs in that
  state is not ended. Each engine answer is awaited for 2 seconds and the fallback
  `taskkill /T /F` for 3; the turn ends at most 15 seconds after Stop even if nothing answers,
  and when the sidecar could not confirm that the commands ended, the conversation says that one
  may still be running. A Stop while the CLI is still starting keeps the prompt from being sent:
  the engine sends the sidecar `turn/stop_starting` and still keeps the Stop until the turn
  answers. Processes the CLI starts before it is in the job (in its first
  milliseconds) are not covered. macOS and Linux are unchanged. Not tried with real Claude Code.
- **Provider launch.** `.cmd`/`.bat` wrappers must apply `nativeArguments` (see
  [development](development.md)); the Copilot and Cursor adapters do. Codex and Cursor go through
  `providers/WindowsScriptLaunch`: npm's `codex.cmd` is never run by cmd.exe; it is replaced by
  `node.exe` on the package script (`tool_locations::npmCliCommand`, `modules/tools`), and is
  refused when either is missing. Any other `.cmd`/`.bat` runs as `cmd.exe /d /v:off /s /c` with
  `nativeArguments`, and a path or argument containing quotes, percent signs or newlines is
  refused, not run. Cursor model ids, which reach that command line, must also match
  `[A-Za-z0-9][A-Za-z0-9._:/@+-]*`; the launch check reports a refusal as the provider error.
- **Managed background process jobs.** `faifocode_job_executor` runs beside the daemon, outside
  its job: the daemon permits breakaway only around the `CreateProcess` call that starts it
  (`launchOutsideDaemonProcessTree`). The supervisor holds a kill-on-close job of its own and one
  per workload, creates the workload suspended and resumes it once its identity is journaled, and
  talks to the daemon over `\\.\pipe\faifocode-job-<hash>`. The client, supervisor, receipt and
  protocol are those of macOS and Linux; the `*Windows.cpp` files under `runtime/executor` supply
  identity, the launch gate, tracking and command resolution. Contract and limits:
  [Windows process jobs](decisions/2026-12-22-windows-managed-process-jobs.md).

## Background commands on Linux

A managed `process` task needs capabilities the Linux machine's administrator supplies
(ADR 0127). FaifoEngine checks them before it accepts each task and never lowers host policy
or falls back to a weaker boundary:

- FaifoEngine runs as an ordinary account, not root.
- That account has a running systemd user manager. On a machine nobody stays signed in to,
  `loginctl enable-linger <account>` keeps one running.
- cgroup v2 is mounted with `nsdelegate`, offers `cgroup.kill`, and is delegated to the
  account's user services.
- The kernel lets FaifoEngine create user, mount, PID and cgroup namespaces. Ubuntu 23.10 and
  later can restrict this through AppArmor while
  `kernel.apparmor_restrict_unprivileged_userns` is 1. An AppArmor profile that grants
  `userns` to `faifocode_job_executor` alone is narrower than turning the restriction off for
  every program; the runner package installs one for its own copy
  (`packaging/linux/runner/faifocode-job-executor.apparmor`).

Otherwise the start is refused with `containment_unavailable`, no task is created, and `error`
says which of these is missing, followed by the probe's diagnostic if the probe ran
(`linuxAccountRefusal`, `linuxContainmentReason`). Agent and GitHub tasks do not need any of this, and a `process`
task with `runs_on` needs it on the runner instead.

## Background job cleanup

The daemon owns the cleanup of every managed background job and never hands it to the user
([ADR 0127 §4a](decisions/0127-daemon-background-tasks.md#4a-daemon-owned-cleanup)). When
an executor result leaves processes unconfirmed, `ManagedTaskRuntime` moves the job to
`stopping` and, for a bounded window (30 seconds, per daemon start), lets the executor
client probe the job's process group and signal the identities it re-verified (SIGTERM,
then SIGKILL). A job always ends at its real state: `verified` with
`process_group_empty` when the group is confirmed empty, otherwise `best_effort_complete`
with the gap in `managed_job_diagnostics` and the daemon log. The slot is released on the
terminal transition; a process the daemon cannot identify is never signalled. A record
an earlier daemon left in `needs_attention` ends as `interrupted` when the registry opens.
The protocol has no cleanup command and no `needs_attention` state.

## Lifecycle

ACP v1 `loadSession` and `promptCapabilities.image` are opt-in booleans (ADR 0090).
An omitted, null or wrong-type field removes that baseline capability; only true
preserves support. Each process initializes a fresh narrowing state.

Malformed normal-sized stdout frames quarantine the provider generation before it
is killed (ADR 0089). Buffered suffixes are discarded; the finished path settles
pending calls with a static diagnostic and uses existing restart backoff. JSON
control bytes must be escaped inside strings; outside JSON whitespace remains
allowed. Valid-object RPC schemas and absent-response deadlines remain separate.

Outgoing provider calls use positive integer JSON ids. Response lookup preserves
that type and numeric value across all three adapters, including Codex oversized
responses (ADR 0074). Invalid/unrelated ids leave pending calls untouched; incoming
provider request ids and pending-call timeout policy remain separate.

Matched replies must contain exactly one result (object or explicit null) or error
(object). Invalid envelopes fail that callback with a static protocol diagnostic;
initialize uses its existing failure path, while other pending calls survive.
Provider-specific result schemas remain separate (ADR 0075).

Cursor model discovery reads both channels incrementally with a shared 1-MiB
budget (ADR 0088). It retains stdout only, kills excess output, and parses only
successful normal exits. The existing fallback catalog settles failed/timed-out
requests and the 60-second cache/coalescing behavior remains unchanged.

Provider version probes retain at most 4 KiB of merged output, kill excess output
and accept banners only after successful normal exit (ADR 0072). Failed probes
remain Unknown under the existing launch policy and are retried. Only matching
executable fingerprints share an in-flight result; other checks are deferred and
revalidated, including a binary replaced while the first probe is running.

Claude/Cursor stdout is read in 64-KiB chunks and checks each raw line, including
an unfinished suffix, against the existing 16-MiB limit before parse (ADR 0071).
An over-limit generation is closed/drained before pending callbacks fail and the
process is killed; later output from it cannot publish another request. Normal
lines and a fresh process retain their existing behavior.

Oversized Codex metadata decodes bounded JSON strings and refuses literal dotted
keys as nested paths (ADR 0073). Invalid captured metadata clears routing for that
line; subsequent lines reset normally. This does not validate the entire discarded
JSON payload or resolve missing terminal events and pending-request timeouts.

Codex oversized-line scanning keeps at most 64 routing frames and a scalar count
of deeper containers (ADR 0070). It still extracts shallow fields after the deep
value and resumes on the next line; clear/reset discards all prior scan state.
This bounds scanner nesting storage, not aggregate process I/O or event-loop time.

The intended state flow is `registered -> connecting -> online -> draining ->
stopped`, with a recoverable `offline` state. Session state is separate from
connection state so a temporary network outage does not kill a local process.
Shutdown must stop accepting commands, drain bounded output, terminate or detach
sessions according to explicit policy, and persist only resumable metadata.

## Migration from the desktop

Codex ownership migration is complete and desktop terminals stay in the app; cloud work remains incremental:

1. Define versioned private protocol types and local IPC tests. (complete)
2. Move Codex session/process ownership without changing UI. (complete)
3. Run and reattach an external daemon in local-only mode. (complete)
4. Add device registration and hosted service connection. (implemented in code; deployment pending)
5. Enable mobile control only after capability and reconnect tests pass. (implemented in code;
   real staging end-to-end validation pending)

Do not start with cloud connectivity before the local ownership and
authorization boundary is testable.

## Decisions still required

- local IPC mechanism per operating system;
- process survival policy across logout, upgrade, and daemon crash;
- login-time service registration and automatic download/update ownership;
- user-facing device-key recovery and mobile key rotation;
- protocol compatibility window between desktop, daemon, app, and cloud.

Record each resolved item as an ADR under `docs/decisions/` before its contract
is depended on by more than one component.

## Provider handoff history

Switching providers between turns writes the conversation's durable compacted
journal projection (`replay_events`) to the local handoff transcript. Raw delivery
rows (`events`) are removed when clients acknowledge their cursors, so they must
not be used as the history source. Read all projected pages using their returned
cursor: delta compaction leaves cursor gaps and byte limits can shorten a page.
Each provider still resumes its own thread; the handoff note points to the
transcript for turns handled by other providers. Client acknowledgments do not
remove that history. The note counts as delivered only once the provider accepts
that turn's `turn/start`: when the prompt after a journaled switch is rejected by the
journal or by the provider, the next attempt hands off again. A switch whose `session.provider_changed` event cannot be
journaled is rolled back, and the conversation stays with its previous provider and
thread. The pending note is kept in memory only, so a daemon restart in between
loses it.
A team's context reset (ADR 0114 §11) takes the same path with the same provider:
`startFreshContext` writes the transcript and retires the thread, `session.context_reset`
is journaled, and the next turn starts with a note that points at the transcript and a
team briefing. A member returning to a task it left resumes that task's parked thread instead
(ADR 0142): `resumeContext` retires the current thread, journals `session.context_resumed`,
and the next turn starts with a short note on the task, its last review and the changes since.
A team leader's handover (ADR 2026-12-29) is a stored state machine in the team document
(`leader_handover`), driven by `SessionHostLeaderHandover`: it opens the note turn on the
old thread, holds agent delivery, wakes and steers while that turn runs, then removes the
thread and sets the context floor in one transaction. `recoverHandovers` resumes it after a
restart.

### Conversation execution worktree (isolated implementation)

`session.worktrees` returns a searched, touched-first page (20 default, 100 max). Local IPC may pass `repository_path` to list another repository's worktrees without switching or enrolling it; every result names the listed `repository_path` and marks the `main` worktree (ADR 0105). `session.worktree.switch` validates an idle Codex session, same Git repository and expected context revision. Remote commands/results are encrypted; the switch target opaque IDs are included in AAD. New catalog targets are published before the page response; switching requests an immediate heartbeat. Stable desktop navigation uses `conversation_navigation`, separate from execution cwd. `conversation_worktree_activity` stores new provider evidence, not inferred ownership or reconstructed history; see ADR 0015 and the execution-worktree test lane.

## Atlas live runtime

`AtlasLiveRuntime` owns only the read-only static KetAtlas viewer it starts. Version 0.5.2 is required. Remote starts have no host-side per-launch renderer decision and do not opt into project commands, even when a renderer sidecar is present. Pairing and remote payload fields do not supply that decision; attachments expose only the viewer origin (ADR 0128). Discovery returns opaque project IDs. `atlas.start` fences the selected execution context; reconnect by an existing attachment channel instead retains that runtime's source even after a conversation switches. Back releases the connection with a five-minute idle lease; `atlas.detach` explicitly stops the owned runtime. A runtime and its tunnel also stop when the device that opened it is revoked (here or reported by the hosted service), when its conversation generation is deleted, when the hosted service revokes this machine, and on sign-out. A device revocation is handled even when peer transport peer transport is not negotiated. An `atlas.start` still scanning when its device or the machine is revoked creates no runtime, because it captures an access fence before the scan and checks it before creating the runtime. Existing desktop viewers are not adopted or stopped.

`AtlasLiveTunnel` multiplexes bounded byte streams to registered loopback viewer/renderer ports over a persistent authenticated WebSocket. Each attachment gets a new random key/channel; AES-GCM frames bind channel, direction and exact sequence. The phone uses matching loopback origins and an ephemeral HttpOnly cookie for its native bridge. HTTP, streaming bodies, renderer WebSockets and SSE remain ordinary protocols inside the encrypted byte streams. The hosted service forwards ciphertext and rechecks grants periodically; it cannot see resource bodies. There is no automatic write replay. Stream EOF is sent when a disconnected origin
has been fully drained, including drains triggered by WebSocket writes; the
client need not return additional credit after receiving the complete response
(ADR 0084).

Daemon readiness requires a complete stdout banner for its current loopback viewer
port. Partial/embedded/wrong-port and post-stop output cannot publish an
attachment; the diagnostic tail retains its line-boundary state. The start
callback is consumed before invocation and cannot run again when the process
exits immediately after readiness (ADR 0083). Synthetic CLI regressions cover
these boundaries without starting a real viewer or renderer.

`AtlasLiveTunnel` multiplexes bounded byte streams to registered loopback viewer/renderer ports over a persistent authenticated WebSocket. Each attachment gets a new random key/channel; AES-GCM frames bind channel, direction and exact sequence. The phone uses matching loopback origins and an ephemeral HttpOnly cookie for its native bridge. HTTP, streaming bodies, renderer WebSockets and SSE remain ordinary protocols inside the encrypted byte streams. The hosted service forwards ciphertext and rechecks grants periodically; it cannot see resource bodies. There is no automatic write replay.

`session.resource.resolve` resolves an event in the requested conversation generation.
In-worktree references, including inline Markdown destinations, remain bound to the
event's recorded execution context. Switching worktrees leaves that origin intact.
The event only names that checkout: a relative path resolves to any regular file in
it, linked or not, except Git's own files, parent traversal and symlinks that lead
out of it.

An absolute path outside that context can resolve when the same conversation has a
retained, successfully completed structured tool event recording a read or edit
of that exact path. A completed agent reply in the same conversation also grants
each file its own Markdown links name, so a phone opens what the agent points at
as the desktop does. A link never grants a path that matches the workspace secret
names (`.env`, private keys, credential files) or lies in a hidden folder of the
home directory, such as `~/.ssh` or `~/.config`. A reply still streaming, an
incomplete or failed tool call, another conversation's history, and events
inherited by a fork confer no file access. A grant covers one file read-only and
never its folder: the phone cannot list, search or write next to it.
The file can live in a plain directory. The daemon records canonical paths
when tool items complete and looks them up by conversation, generation and path,
without rereading tool output. Existing journals index retained events once on
upgrade. On macOS, the fixed system aliases under `/tmp` and `/var` resolve to
their matching paths under `/private`. The daemon rejects traversal and other
symlinks, opens the canonical regular file read-only without following links,
and applies the existing secret and Git ignore rules when reading.

This evidence gates paired (remote) clients only. The local desktop opens an
absolute transcript path itself, as any file its user can read, and asks the
daemon only to resolve a relative path against the recorded checkout.
On the paired transport, a successful
external resolution returns `read_only: true`, the file name in `path`, the
original selector in `source_path`, and the opaque IDs and current revision of
the event's recorded worktree. Use those fields and `event_cursor` to request
`workspace.files.file` with `resource_context_revision`,
`resource_event_cursor` and `resource_source_path`. The daemon rechecks the
source and scope on the read. This authorization does not permit tree, search,
diff, sibling reads or writes; it does not register another workspace.

## Activity summary transport

Minor-1 advertises `transcript.activity_groups/1`. Desktop opts in through
`daemon.hello.transcript_activity_groups`; live local events and ordinary local
transcript reads then send summary-only group payloads. `session.activity_group_page`
reads details only for an opened group, with the existing session/generation
checks, a consistent SQLite snapshot, exclusive delta cursor and projection
revision. A grouped transcript page reuses each group's current summary across
its events while preserving their original cursors. Desktop asks for at most
16 events in the first details page and uses the default limit for later pages.
An unanswered details request shows an error and Retry after 15 seconds.
`raw_activity_details` is an explicit local read option used for
conversation export. Sometimes an MCP step that joined a group completes with images. It
then leaves the group, and its completion carries the group's new summary as
`left_activity_group`. Hosted service/mobile remain on the legacy projection. See
[ADR 0022](decisions/0022-daemon-activity-group-details.md).

Opening a journal only marks sessions whose activity index is behind in
`activity_backfill`. `SessionHost` drains the markers with passes bounded by rows
and payload bytes that defer on a busy journal. A new event for a marked session
is left to the backfill, which then takes that session first. Groups of a marked
session are not published: its events read ungrouped and its group pages answer
`unknown_group`; each pass increments the projection revision
([ADR 0097](decisions/0097-activity-backfill-after-open.md)).

## Local private lesson storage

The daemon's private lesson store uses a separate SQLite database in an
owner-only state directory outside the checkout. It uses SQLite rollback
journals, in-memory temporary tables and secure deletion. The store admits
owner-only directories and regular database files on Unix. It requires the
host to verify the current principal, machine, project, worktree, conversation
and account. Owner, machine, project and conversation grants each start off
and have independent revisions.

An explicit draft needs separate confirmation to become searchable. Editing
suspends the old version and confirmation establishes a 30-day deadline.
Search uses exact indexed terms, paths and qualified symbols. The owner can
inspect up to three results and separately read one screened excerpt. The
store checks the current grant, checkout, evidence and deadline on each
operation. Search receipts are local and linked to the eligible lesson version.

Forgetting commits the deletion marker before clearing the versions, source
locators, indexes and receipts. Restart retries interrupted cleanup. The
completed deletion count carries no lesson reference or text. The daemon
records a content-free exposure marker before sending private input. The
marker blocks transfer and survives forgetting a lesson and restarting.

The local client opts in to `local_repository_scope` and `private_memory` in
`daemon.hello`. The daemon returns `private_memory/1` for an authenticated
local owner connection admitted by the shared repository scope resolver.
Private Memory uses enrolled checkouts even when repository facts are disabled.
Each command carries a `session_id` and `context_revision`. The daemon
resolves the active checkout, principal and machine and verifies the live
Codex account. A client-supplied account or root cannot grant access. Signed-in
Codex ChatGPT accounts are supported. Unverifiable accounts and Team
conversations cannot use Memory.

Queries under `private_memory.*` include `grant`, `set_grant`, `save`,
`edit`, `approve`, `revoke`, `list`, `preview`, `search`, `read`,
`receipts`, `forget` and `cleanup_status`. A grant write includes its
expected revision. A save includes an opaque retry nonce, draft text,
applicability, terms and a source path and line range. The daemon reads the
tracked file itself. A read requires a result of the current turn's search
and returns an excerpt. The daemon rechecks the account, checkout, grant and
lesson version before releasing private results. Permanent conversation
deletion clears dependent lessons and the daemon reconciles deletion on
restart.

`private_memory.start_turn` submits a chat message with an explicit
selection from the current lookup. It carries `selected` version references,
a `format` of `summary` or `evidence`, and the ordinary message in `turn`.
An evidence selection resolves one excerpt. The dispatch boundary rechecks
the live account, checkout, lesson and grants. Recall spends first within
the shared optional-context reservation. The repository prefix precedes
private recall on the wire, and the required request keeps its order.

`private_memory.delivery_receipt` reports source, match, destination, charge
and outcome to the local owner for the current turn. Derived Codex text is
available through this owner operation while the exposures are verifiable.
Unverifiable history requires a clean conversation. Live Codex remains in
local preview pending positive adapter evidence for the bounded envelope
and private history isolation.

## Permanent deletion propagation and provider cleanup

The local IPC capability `workspace.repository_remove/1` lets Desktop remove a
repository from Agent Workspace. `workspace.repository.preview {path}` names an
absolute main checkout and returns the conversation and team counts, `team_ids`,
`remove_worktrees`, `keep_worktrees` with reasons, and a `plan` fingerprint.
`workspace.repository.remove {path, plan}` rebuilds that plan on the daemon. A
changed plan requires fresh confirmation. An active team, turn, or nonterminal
managed job in scope blocks both operations. Preview and apply use the sidebar
origin as ownership, including the removed teams' conversations. Other
repositories' conversations and teams retain their worktrees. A member of a team that
stays is never deleted, also when its own conversation was created in the removed
repository: it is listed under its team.

Both operations accept `keep_worktrees: true`, which keeps every linked worktree
with its reason. A machine's workbench always sends it (ADR 0144). The option is part of
the plan, so a preview made with it cannot confirm a removal without it.

Every window stops after the preview when `team_ids` are not exactly the teams its
sidebar shows under the repository, and reads the teams again. Where a team is listed
depends on whether its placement folder exists, so one team can take another's place
without the count changing. Both sides place a team by the same key, so one placed in a
linked worktree belongs to the main checkout. A daemon with `teams/1` that sends no
`team_ids` also deletes the conversations that members of other teams have in the
repository, and can delete a worktree such a team works in. It is asked to remove a
repository only when its plan has no conversation, team or worktree to delete and the
sidebar lists no team there; otherwise the window says to update FaifoEngine. So a
repository that still has conversations cannot be removed until such a daemon is updated.
If anything is added after the preview, the `plan` changes and the daemon refuses. A daemon
without `teams/1` removes repositories as before. The ids stay on the local protocol: paired devices cannot preview or remove
a repository. A removal confirmed without a connection waits for it with the same `plan`,
so the daemon refuses it when it would take other teams, conversations or worktrees by
then. New turns in a conversation that was already in the plan do not change it. The `plan`
also covers the version of the rules that decide what is deleted, so one made by a daemon
with other rules is refused.

A repository whose folder is gone, or is on a disk that is not connected, can still
be removed: its conversations and teams are deleted as for any other, and since Git
cannot list its worktrees, none is deleted. The folder is returned in
`keep_worktrees` with that reason. If the folder comes back between the preview and
the removal, the plan changes and needs a new confirmation.

The sidebar also lists a plain folder that a team works in, such as one that holds
several checkouts. It is removed the same way: the folder is kept with its reason, no
file in it is deleted, and the repositories inside it keep their own conversations,
teams and worktrees. A folder with an unreadable or damaged `.git` is still refused.

Git scans and checkout deletion each run on their own workers, one per repository and up
to three at a time, so a repository can be previewed and removed while another is still
being removed. A scan checks up to four worktrees at once against one reading of the
processes' working directories; each deletion reads them again. Deleting and pruning
worktrees of one repository never overlap, including with a team's own cleanup.
After the scan, the host rechecks live activity and confirmed ownership before mutating metadata.
It uses the normal session and team deletion paths, deleting conversations before
teams to preserve ownership if a conversation cannot be deleted. A partial
deletion reports the completed counts and asks for a new preview. The host then
unregisters the checkout paths and records the removed repository durably. It
reserves linked worktrees marked for deletion until the Git worker reports back.
Each eligible worktree is removed without force. The reply includes actual
`removed_worktrees`, any `keep_worktrees`, and a `warning` for a prune failure.

Desktop hides what the user confirmed for removal before the daemon answers: the
repository's group, a deleted team with the conversations deleted after it, and each
deleted conversation. Nothing of this is saved, and it is not done while the daemon is
disconnected. A refusal shows the rows again in their place with the reason; the
notices below and the session catalog stay the authority.

`workspace.list` returns `removed_repositories` alongside the registered workspaces.
`workspace.repository.changed {path, removed}` informs connected Desktop windows
about removals and restores. An explicit folder open can send
`workspace.repository.restore {path}`, or an administrator can use
`workspace.register`, to enroll a checkout again. Creating a new conversation in
the repository also restores it, including through the CLI or a paired client.
A remembered workspace on startup leaves the removal in place.

An idle `session.delete` transaction removes the session and its per-generation
state and writes a generation tombstone and durable deletion work. Bulky history
gets a `session_history_purge` marker in the same transaction; `SessionHost`
drains it later in short passes, and the tombstone outlives the marker
([ADR 0093](decisions/0093-bounded-session-history-purge.md)). Live background tasks must first
stop. Attached Desktop clients receive `session.deleted`; `session.list` also
returns `deleted_sessions` so reconnecting clients remove stale persisted entries.
Newer generations are not removed by an older tombstone.
A conversation Desktop saved before FaifoEngine existed, or with another journal, is in
no catalog. Desktop then sends `session.delete` with generation -1 and removes its own
entry only when the daemon answers `session_not_found`. A session the daemon does have is
refused with `stale_generation` and stays listed. Nothing is deleted at the provider,
because the daemon has no record that it started that thread.
Tombstone catalogs support opt-in version-1 keyset pages (128 rows/64 KiB), with
bounded SQL projections and explicit errors for oversized legacy responses. The
shared transport reader covers Desktop refresh and `faifoctl sessions`,
fences catalog mutations and stale reconnect callbacks, and reads live sessions
after the walk. A changed catalog restarts at most three times; CLI output uses a
private temporary spool instead of accumulating tombstones in memory. See
[ADR 0091](decisions/0091-paged-session-tombstone-catalogs.md); this does not
bound the live catalog itself.
Incremental discovery uses `session_catalog_live_only: true` with page version 1
([ADR 0092](decisions/0092-live-only-session-discovery.md)): one live-catalog
request, no tombstone query or deletion signals, and the same wire-byte guard.
Older paged daemons return page one with live sessions; discovery ignores its
deletion fields. Initial/reconnect reconciliation still walks the full catalog.
Live sessions themselves are read in opt-in keyset pages by session id
(`live_sessions_page_version: 1`, feature `session.catalog_pages/1`, at most 512
rows and 512 KiB each; [ADR 0131](decisions/0131-paged-live-session-catalog.md)),
so a catalog of thousands of conversations no longer exceeds the frame. Both
readers return the pages as one `sessions` array; continuations are live-only.
The tombstone, cleanup-work and purge-marker inserts must each affect one row.
Each per-generation state delete must leave no matching row, and a history batch
that removes nothing while rows remain fails the deletion. A failed statement or commit
rolls back and releases the transaction before returning failure, so retries
cannot observe uncommitted deletion state. See
[ADR 0055](decisions/0055-session-delete-transaction-recovery.md). Explicit deletion
still performs synchronous work proportional to that session's history; bounded
retirement remains a separate hardening item.

The heartbeat optionally carries `deletions` (session ID, generation, lifecycle
revision and operation ID). Only an exact `acceptedDeletions` receipt clears cloud
work. Missing receipts and transport failures retry after restart; absence from a
session catalog alone never proves deletion. Hosted service consumers must deploy the
additive control-v2 contract before relying on Mac-to-phone deletion propagation.

Completion changes only the identified durable work row. Fully completed jobs are
logically excluded immediately and reclaimed by a separate metadata lane (up to
256 rows/1 MiB per pass). Pending reads use indexed state/rowid suffix and prefix
ranges sharing one page limit, so retained completed jobs do not force a backlog
scan or round-robin sort. Invalid provider-target JSON remains pending; ignored
completion updates fail. See [ADR 0052](decisions/0052-bounded-completed-deletion-work.md)
for the contract and the remaining per-record/startup limits.

The same transaction captures current and historical provider thread IDs, including
handoffs. A bounded background queue calls Codex `thread/delete` or Claude SDK
`deleteSession`, including Claude transcript copies in previous project directories
and subagent transcripts. Cleanup failures remain durable for retry. A thread still
referenced by another retained conversation is preserved. Ownership checks use a
complete, fallible catalog read: query or row-fetch errors defer queued cleanup
and reject new local deletion without removing history. A partially read catalog
cannot prove that a thread is unreferenced. Work remains durable for a later pass
or restart after repair; see [ADR 0056](decisions/0056-fail-closed-provider-ownership-reads.md).
Cleanup additionally requires supported ownership metadata: an object keyed by
nonempty provider IDs, with object entries containing only string `thread_id`
and/or string-array `retired_thread_ids`. Malformed or unknown fields defer cleanup
without normalizing or deleting their stored values. Both the local source and
retained catalog are checked; see
[ADR 0057](decisions/0057-preserve-unsupported-provider-ownership.md).
Cursor has no supported
thread-deletion API in this integration, and its ACP sessions live in Cursor's own store
outside FaifoCode-owned paths. Deleting a Cursor conversation, or one of a provider this
daemon does not know, removes its local transcript, journal entry, handoff and review
scratch directories and media, and queues no provider cleanup: that provider's history
stays with the provider, as the delete dialog says (T-60, 2026-11-12; it was rejected
with `provider_cleanup_unsupported` before). Codex and Claude cleanup is unchanged.
This change does not scan or delete already orphaned historical provider sessions.

## Agent messaging (ADR 0027)

`apps/daemon/src/agents/` owns conversation numbers and agent-to-agent messages.
`LocalJournalAgents.cpp` stores `conversation_numbers` (random four-digit
aliases, five digits once half are held, 30-day quarantine after deletion) and
`agent_messages`. `AgentBroker` mints a capability token per conversation
generation, answers `agents.whoami/list/send/inbox`, delivers queued messages
when a receiver becomes idle (or steers an `urgent` one), turns a final answer
into the reply and applies the hop, chain and hourly limits, the per-sender
backlog and the per-turn delivery budget. An `urgent` message to a turn that is being
stopped waits for its end; once the provider refused every interrupt of that stop, the
turn takes the message as a steer again. `SessionHost`
implements its narrow `AgentHostPort` in `SessionHostAgents.cpp`: an agent turn
journals `user.message` with `origin: "agent"`, and `agent_message.state`
reports a message the conversation sent (`sent`, with its delivery) or answered
with its final message (`replied`), and held, failed and expired messages. While
an automatic turn runs, the broker keeps its sender in memory: `session.list`
adds it as `agent_turn` (`number`, `title`, `kind`) and the heartbeat seals it
into the phone's session metadata as `agentTurn`, beside `number`. The sealed
`awaitingAgentReply` Boolean reports current-generation, unexpired outbound
`expect_reply` requests; the next heartbeat explicitly sends false after the
last request is answered, fails or expires. It is distinct from `awaitingReply`
(user input) and never appears in plaintext snapshots. The sealed `liveJobs`
integer is `background_task_summary.live_jobs` of the conversation, sent as 0
when none is live, so a phone shows a turn that ended with a job still running
as waiting on that job, as the desktop sidebar does, rather than done.

The work report (ADR 0106) travels the same authenticated path:
- the faifocode_agents server's `work_report` tool calls `agents.work_report`; a team's
  developer or reviewer is not offered it and is refused with `role_forbidden`;
- `WorkReport.cpp` validates, redacts and caps the items and merges them by key into
  the conversation's ledger;
- `SessionHostWorkReports.cpp` stores the ledger in `work_reports` (one row per
  generation, forked and deleted with it) and journals the merged ledger as
  `work_report.updated`, answering with an error when that event cannot be journaled;
- `turnCompletion` repeats the ledger on `turn.completed` as `work_report` when the
  turn changed it, so a history page that splits the two still shows the report;
- the cloud projection redacts that text again on both events.

With the faifocode_agents server, `responseGuidance(true)` asks for the report in place
of the markdown matrix.

`AgentBrokerReviews.cpp` adds automatic turn review (ADR 0067). A conversation's
`conversation_reviewers` row names its reviewer. After each completed turn, the
broker diffs two snapshot trees of the worktree (written through a copy of its
index) and sends the reviewer a `review` request with `expect_reply`. The
reviewer must be Claude. Its turn runs under the review guard: the sidecar stays
in plan mode, and a `PreToolUse` hook refuses every tool but reading and the agents
server, also against settings allow rules. A team's review round runs under
the guard's verify profile instead (ADR 0067, `review-guard.mjs`): commands in the
provider sandbox with writes limited to `review-scratch/<session id>` and the
temporary directories, and a `PreToolUse` hook that refuses changes to the work. The
scratch directory lives only while the team has a review in flight for that reviewer
or a turn of it runs (`SessionHostReviewScratch.cpp`): it is removed when the round
ends, when the reviewer leaves its team or its conversation is deleted, and at startup
for every entry under `review-scratch` that no review in flight uses. Links left inside
it, junctions included, are removed without touching their targets, as for every other
directory the daemon removes with its contents. Review requests never join a
user turn. The verdict line of the reply, whether it is the final answer or an
`agents_send` reply, decides whether the working agent starts a fix turn or the
reply is only recorded. `session.reviewer.get/set` are local IPC operations; Desktop
no longer calls them, since agent teams review instead.

Providers launch `faifoengine --mcp-agents` with the endpoint's absolute path
and the token. `daemon.hello` with `agent_token` authenticates an agents-only
connection that never receives session events; the MCP server opens one per
tool call so idle servers do not hold connection slots. Codex receives the
server as dotted per-thread `config` keys on start, resume and fork; Claude and
Cursor receive it beside `faifocode_browser`.

## Returning to a previous provider

A -> B -> A starts a new native thread on the return to A. The handoff transcript
is rebuilt from durable conversation history, including B's latest turns, and the
fresh provider receives a zero seen-cursor handoff. Prior native A context is never
resumed. Same-provider model changes continue the current complete conversation.
The private Claude `turn/start.freshContext` flag also closes a retained SDK query
before opening the new context, even when its cwd and launch settings match.
Superseded IDs remain in `provider_threads.<provider>.retired_thread_ids` solely
for shared-reference checks and permanent-deletion cleanup, including after restart.
Late notifications naming a retired native thread cannot replace the current one.

### Advisory Storage measurements

Local retention responses also include optional SQLite/WAL/SHM logical file lengths
and filesystem available bytes, separately from SQLite page usage. They neither
scan journal content nor checkpoint it, and failures do not invalidate committed
policy saves. Media/backups are excluded; absent filesystem data is unknown. See
[ADR 0045](decisions/0045-journal-file-measurements.md).

### Failed journal initialization

A failed base/activity/agent initialization closes the journal connection before
construction returns. Later operations on that object cannot turn a cleared
operation error into a usable journal. Repair the cause separately and open a
fresh journal; the failed object remains closed. The service's immediate startup
check and existing rollback behavior remain in place. See
[ADR 0086](decisions/0086-quarantine-failed-journal-initialization.md) for scope.

### SQLite-page size pressure

The separate owner-only size policy defaults to a soft 5 decimal GB SQLite-page
target. Recent-detail pressure is opt-in through an explicit owner size-policy save
until size controls/rollout are complete. Bounded idle work reclaims free pages, completes an expired-detail sweep,
then may compact eligible recent detail without bypassing retention guards.
Forever/off still preserve remaining detail. Unsupported/protected data may leave
the target unmet. File/WAL and total-application usage are not this page target;
see [ADR 0046](decisions/0046-journal-size-pressure.md) for scope and remaining work.
Both stored policy JSON values are admitted through a 4 KiB SQL projection before
Qt parses them. Unsupported oversized rows remain intact and disable policy saves
and configured detail trimming until repaired; see
[ADR 0085](decisions/0085-bounded-stored-policy-json.md).

Bounded large-tool retention (ADR 0047) applies the existing detail transformers
to version-1 fragmented payloads within the shared 1 MiB pass budget. It requires
a fully acknowledged session generation, verifies identity and SHA-256, and
atomically replaces the replay manifest, cleans unreferenced chunks and advances
projection revision. Images, legacy blobs and larger payloads remain retained.

## Agent teams (ADR 0114)

`apps/daemon/src/teams/` owns teams. `LocalJournalTeams.cpp` stores three tables:
`teams` (one JSON document per team under a revision; `AUTOINCREMENT` ids are never
reused), `team_members` (session id → team, the primary key enforces one team per
conversation) and `team_updates` (the append-only log with its digest mark).
A team can be created to start now, or at a `start_at` at least one minute and at
most 30 days ahead. With a start time the members exist but `leader_started` stays
false and one `team_start` schedule (`once`, `missed_policy` `run_once`) waits on the
schedule runner. The team document then carries `start_at` and `status` `scheduled`.
At the fire, or once when the Mac wakes, the runner calls the leader's first turn.
A team with no goal fails that run (`goal_required`) and starts once a goal is set.
A paused team keeps that run queued until it is resumed. `team.start` starts it now,
`team.startAt.update` moves the time, and `team.startAt.cancel` drops the schedule
and leaves the team waiting for a manual start (`status` `waiting`, no `start_at`).
Deleting the team deletes the schedule. No member receives a turn before the leader
starts, and a team created to start now is not held back while it still has no goal.
`TeamRules` checks membership and task moves without side effects and returns the
error code of ADR 0114; `TeamCoordinator` applies them, journals every change, emits
`team.changed` / `team.removed` to local clients, and decides which change starts a turn
through its narrow `TeamHostPort` (conversation lookup, member scaffold, worktree
switch, git queries, message posting through `AgentBroker`). `SessionHostTeams.cpp`
dispatches the `team.*` requests of the `teams/1` and `teams.tasks/1` features and
implements the port. Member agents reach the same coordinator through the `team_*`
tools of the faifocode_agents server, with the caller's role checked by the daemon.
What clients read is bounded by the size of the team, never by its age (ADR 0115):
- `team.list` and `team.changed` carry the directory form (members only).
- Every team document for a local client, including one that reaches this daemon over SSH,
  has an optional `sidebar_repository_shown`: the absolute path of the main checkout the
  team is listed under while the folder in `sidebar_repository` (`repository` without one)
  is gone, or is a linked worktree of that checkout. It is worked out for each answer,
  never saved, and absent when the saved placement stands. A window of
  another machine follows it, since it cannot check that folder; a window on the same
  computer checks the folder itself. Older daemons do not send it, and such a window then
  uses `sidebar_repository`, or `repository` without one. A member agent reads it in
  `team_get`, next to the paths already there. Paired devices never receive it: their
  answers are built field by field and carry only the opaque `sidebar_repository_id`.
- `team.get` carries a summary without history, with the newest page of Updates.
- History, older Updates and older decisions come page by page.
- `LocalIpcServer::send` replaces any message too large for one frame with a failure of
  that request, or a `truncated` event, and never drops the client for it.

### Consented SSH installer lifecycle

ADR 0124 adds authenticated `daemon.stop_if_idle` for explicit uninstall of a
receipt-owned SSH installation. It shares `daemon.prepare_upgrade`'s atomic
`SessionHost::hasActiveSessions()` refusal and listener shutdown fence, without
a replacement-version field. It cannot interrupt active turns or approvals.
Upgrade continues to require a strictly newer `replacement_version`. An older
daemon that lacks the stop operation refuses safely; the installer never sends
a fake future version or kills an existing daemon as an uninstall fallback.

### Holding for a Store update (ADR 2026-12-08)

Owner-local commands, used while Windows replaces the package:

- `daemon.stop_for_update` answers `daemon_busy`, with what runs in `error_message`, while an
  agent turn, a background job or task, a team check, a terminal or a paired device's session (a
  live Atlas view included, until its idle lease ends) is open or a conversation is being
  forked, and `update_in_progress` while
  another connection holds. Otherwise, unless `probe` is
  set, it holds: from then on the engine starts no work, delivers no queued agent message or job
  wake, fires no scheduled run, refuses commands of remote clients with `daemon_restarting` and
  stops polling the hosted service for commands. A command already taken from the relay waits
  unanswered and runs after the hold. Refusals are not kept as command results, so the same
  request works when sent again. Reads still answer.
- `daemon.release_update_hold` resumes; so does the holding connection closing.
- `daemon.finish_update` quits the held engine. Both answer `not_held` to any other connection.

In the Store package an engine with no client connected also does this by itself
(`service/StoreUpdateIdle`), through the same gate.

## Scheduled runs (ADR 0126)

The daemon owns schedules that send a prompt at a time or on a recurrence, including
while the desktop window is closed. `daemon.hello` minor 1 advertises `schedules/1`
now that the handlers below are registered. The same response carries `time_zone`, the
daemon host's IANA zone id, for a client on another computer (ADR 0144); a rule always
names its own zone in `time_zone` and never falls back to the host's.
The shared documents are `faifocode::schedule::Schedule` and `Run` in
`modules/remote/src/Schedule.h`, which the desktop includes through `faifocode_remote`.
Wire names are snake_case. A schedule keeps its last 50 runs.

`apps/daemon/src/protocol/ScheduleProtocol.h` validates the requests and events.
Unknown fields, an empty prompt, a missing target and unknown enum values fail
with a stable code (`unknown_field`, `empty_prompt`, `missing_target`,
`invalid_enum`, and the codes in that header). The target is one of four kinds:

- `conversation` — `{kind, session_id}`. The prompt is delivered into that conversation.
- `new` — `{kind, workspace, provider, model, effort, isolated_worktree, title_template}`.
  Each run creates a conversation. `workspace` is the repository path.
- `team` — `{kind, team_id}`. The prompt is a work order for the team's leader. Any rule.
- `team_start` — `{kind, team_id}`. No prompt, a `once` rule and `missed_policy` `run_once`.
  This is the scheduled start of a team.

`schedule.list` takes optional `target_kind`, `session_id` and `team_id` filters.
The other requests are `schedule.get`, `schedule.create`, `schedule.update`,
`schedule.delete`, `schedule.setEnabled`, `schedule.runNow` and `schedule.runs`
(`id`, `limit` 1-50, `before_id`). Events are `schedule.changed`
(`change`: `created`, `updated` or `deleted`, plus the schedule) and `schedule.run`
(the run). `busy_policy` is `queue` or `skip`. `missed_policy` is `run_once` or `skip`.
`rule` is an opaque JSON object string; the recurrence engine owns its schema, including
daylight-saving behaviour (a skipped local time fires just after the gap; a repeated
local time fires once, on the first occurrence). A team start's rule must say
`"kind": "once"`.

Success payloads carry `ok: true` and `schedules`, `schedule`, `id`, `runs` plus
`has_more`, or `run`. A missing id is `schedule_not_found`. `schedule.runNow`
calls `ScheduleRunner::runNow` through the journal store.

### Runner

`ScheduleRunner` (`apps/daemon/src/schedule/ScheduleRunner.h`) arms one timer for the
earliest enabled `nextRunAt`. It re-arms when a schedule is created, updated, deleted
or enabled, when a run completes, and when the clock jumps. It does not poll. The
production alarm is a single one-shot `QTimer` (`Qt::PreciseTimer`) capped at 60
minutes; a fire that is not yet due only re-arms the remainder. Tests inject the
clock and the alarm.

`SessionHost` starts the runner only after it has loaded conversations. A due or
missed conversation therefore sees its session. A run still `running` when the
process starts, and a `queued` run whose turn is gone (no session, or a session
this startup marked `interrupted`), is stored as `failed` with `runtime_stopped`
and `finished_at`, and emitted as `schedule.run`. That does not move `nextRunAt`.
A queued run whose session is still idle is resumed. That includes a session that was
already stored `interrupted`, as a Stop leaves it, when this startup began. When a turn ends (`turn.completed`
or `runtime.stopped`) the host calls `runFinished` for the run that started it and
`turnFinished` so a queued run can start. System wake, and a wall-clock jump larger
than the one-minute clock watch, call `noteClockChanged` so a sleep does not wait
out the rest of a monotonic timer.

A fire within 60 seconds of `nextRunAt` is on time. On daemon start or after a wake,
anything later follows `missed_policy`: `run_once` delivers one catch-up and `skip`
records one run with status `missed` and error `missed`. Intermediate slots are not
replayed. `nextRunAt` then becomes the next fire after now.

Before delivery the runner asks `ScheduleRuntime` whether the target is idle.
`busy_policy` `queue` keeps one queued run and starts it when that turn ends
(`turnFinished` or `runFinished`). A second fire while a run is already queued does
not add another; the slot is still consumed. `skip` records status `skipped` and
error `busy`.

The runtime seam delivers the prompt. A `conversation` target starts a turn in the
stored session. A `new` target creates a conversation in the stored workspace with
that provider, model and effort. The user message the host journals comes from
`scheduledUserMessage`: `text`, `schedule_id` and `run_id`, so a transcript can mark
the prompt. `team` and `team_start` start a turn in the team's leader conversation;
an empty team-start prompt is sent as "Start the team." The runner does not open
the journal or call SessionHost. `JournalScheduleStore` and
`SessionHostScheduleRuntime` plug in behind `ScheduleStore` and `ScheduleRuntime`.

Provider not ready, signed out, a deleted target and a missing workspace record a
`failed` run with `provider_not_ready`, `signed_out`, `target_deleted` or
`workspace_missing`, and emit `schedule.run`. An unreadable rule records `invalid_rule`
and disables the schedule so the timer cannot spin. A `once` schedule disables itself
after a scheduled fire is consumed, including skip, miss and failure. `runNow` is an
extra run: it ignores the rule, still honours `busy_policy`, returns the run id, and
does not move `nextRunAt` or disable a once schedule. A `runNow` that queued because
the conversation was busy still starts when that turn ends, including when the
schedule is paused. Every transition persists
`nextRunAt` and `lastRunAt`.

An enabled schedule with an empty `nextRunAt` gets the next future fire, or is
disabled when a once rule has none.

Schedules are created only from New conversation and New team. `created_by` is
set by the daemon from the connection (`user`, or the agent conversation id);
a create that sends it is `unknown_field`. An agent creates its own through
`schedule_create` (`at` or `inMinutes`), lists them with `schedule_list` and
deletes them with `schedule_cancel`. D-2 limits those to a once rule on the
calling conversation, 1 minute to 7 days ahead, and 5 active per conversation.
Archiving the conversation disables them without `target_deleted`. Timestamps
on the wire include `Z` or a numeric offset.
Phone and cloud sync are out of scope for v1. `SessionHostSchedules.cpp` handles
`schedule.list`, `schedule.get`, `schedule.create`, `schedule.update`,
`schedule.delete`, `schedule.setEnabled` and `schedule.runs` through this parser
and the journal below. A successful create, update, delete or `setEnabled` emits
`schedule.changed`. `schedule.runNow` calls the runner and returns the run. It does
not answer `not_implemented`; that code remains only for older clients.

### Storage

`LocalJournalSchedules.cpp` creates `schedules` and `schedule_runs` on open with
`CREATE TABLE IF NOT EXISTS`. A journal written before schedules gains the empty
tables, and the rows it already had stay as they were. The tables are additive, so
`journal_format::current` stays 1: an older daemon ignores them and does not rewrite
them (ADR 0095). Open creates the tables before it records the format marker. A
failure closes the journal, and the next open tries again.

A schedule row stores its id, name, enabled flag, prompt, and one target. A
`conversation` target stores the session id. A `new` target stores the protocol
`workspace` (the repository path) plus provider, model, effort, the isolated-worktree
flag and the title template. A `team` or `team_start` target stores the team id.
The recurrence rule is opaque JSON. `busy_policy` is `queue` or `skip`,
`missed_policy` is `run_once` or `skip`. The row also stores who created it, the
created and updated times, `next_run_at` and `last_run_at`. List filters by target
kind, session id and team id, together.

`status` is empty, or `target_deleted`. Deleting a conversation (`deleteSession`)
disables every `conversation` schedule that names that session and sets
`target_deleted`. The rows and their runs stay, so the disable is visible rather than
a silent drop. Each of those schedules is then sent as `schedule.changed` with
`change` `updated`. The wire document includes `status` when it is `target_deleted`
and omits it otherwise, so a schedule the user paused (`enabled: false`, no status)
is distinct from one whose conversation is gone. Enabling such a schedule is refused
with `target_deleted` until an update points it at a conversation that still exists.
`schedule.create` and `schedule.update` refuse a conversation that is not in the
journal, and a `team` or `team_start` whose `team_id` is not that team's decimal id,
with `target_not_found`. Deleting a schedule deletes its runs in the same transaction.
Deleting a team (`deleteTeam`) deletes `team` and `team_start` schedules whose team
id is that team's decimal id, and their runs, and emits `schedule.changed` with
`change` `deleted` for each. Other schedules are left alone.

`schedule_runs` records each firing (`queued`, `running`, `succeeded`, `failed`,
`skipped` or `missed`), when it was due, when it started and finished, the session
and turn it used, and any error. Runs are listed newest first, in pages. After each
append the journal keeps the last 50 runs of that schedule
(`LocalJournal::maximumScheduleRuns`) and deletes the older ones. Updating a run's
status does not change that order.
